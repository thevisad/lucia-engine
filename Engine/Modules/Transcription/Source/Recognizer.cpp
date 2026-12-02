#include "Transcription/Recognizer.h"

#include "Logger/Logger.h"

#include <ggml-backend.h>
#include <whisper.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace GameEngine::Transcription
{

namespace
{
// Whisper reads no less than a second, and 30 seconds at once.
constexpr std::size_t kFewestSamples = WHISPER_SAMPLE_RATE + WHISPER_SAMPLE_RATE / 10;
// Of the encoder's 1500 steps for 30 seconds, those a short piece needs, and some more.
constexpr int kStepsPerSecond = 50;
constexpr int kMoreSteps = 128;
constexpr int kMostSteps = 1500;

void InitializeLogOnce()
{
    static std::once_flag once;
    std::call_once(once,
                   []
                   {
                       // whisper.cpp logs every buffer it makes: keep its warnings and errors only.
                       whisper_log_set(
                           [](ggml_log_level level, const char* text, void*)
                           {
                               if (level == GGML_LOG_LEVEL_ERROR)
                                   Logger::Log::Error("Transcription: {}", std::string_view(text));
                           },
                           nullptr);
                   });
}

// The dedicated GPU with the most free memory, as whisper.cpp numbers them (integrated ones count); -1 for none.
int ChooseGpu()
{
    if (const char* setting = std::getenv("GE_TRANSCRIPTION_GPU"); setting != nullptr && std::string_view(setting) == "0")
        return -1;
    int number = 0, chosen = -1;
    std::size_t most = 0;
    for (std::size_t index = 0; index < ggml_backend_dev_count(); ++index)
    {
        ggml_backend_dev_t device = ggml_backend_dev_get(index);
        const enum ggml_backend_dev_type type = ggml_backend_dev_type(device);
        if (type != GGML_BACKEND_DEVICE_TYPE_GPU && type != GGML_BACKEND_DEVICE_TYPE_IGPU)
            continue;
        std::size_t free = 0, total = 0;
        ggml_backend_dev_memory(device, &free, &total);
        if (type == GGML_BACKEND_DEVICE_TYPE_GPU && free > most)
        {
            most = free;
            chosen = number;
        }
        ++number;
    }
    return chosen;
}

std::string Trimmed(std::string text)
{
    const std::size_t from = text.find_first_not_of(" \t\r\n");
    const std::size_t to = text.find_last_not_of(" \t\r\n");
    return from == std::string::npos ? std::string() : text.substr(from, to - from + 1);
}

// The codes of a language asked for: one, "auto" for any, or several apart by commas to choose among.
std::vector<std::string> Languages(std::string_view asked)
{
    std::vector<std::string> codes;
    for (std::size_t at = 0; at <= asked.size();)
    {
        const std::size_t end = std::min(asked.find(',', at), asked.size());
        if (std::string code = Trimmed(std::string(asked.substr(at, end - at))); !code.empty())
            codes.push_back(std::move(code));
        at = end + 1;
    }
    return codes;
}
} // namespace

struct Recognizer::Implementation
{
    struct Transcript
    {
        std::vector<float> samples;
        std::string language;
        std::string prompt;
        Script::TranscriptState state = Script::TranscriptState::Queued;
        std::string text;
        std::string error;
        std::string info;
    };

    // The recognizers whose workers run. A process that ends with one open stops it before the GPU's own globals go; the
    // list itself is never destroyed.
    struct Running
    {
        std::mutex lock;
        std::vector<Implementation*> workers;
    };

    static Running& AllRunning()
    {
        static Running* running = new Running();
        return *running;
    }

    static void StopAll()
    {
        Running& running = AllRunning();
        std::lock_guard guard(running.lock);
        for (Implementation* one : running.workers)
            one->End();
        running.workers.clear();
    }

    std::string modelPath;
    bool useGpu = false;

    mutable std::mutex lock;
    std::condition_variable woken;
    bool ending = false;
    Script::RecognizerState state = Script::RecognizerState::Loading;
    std::string error;
    std::string info;
    std::deque<std::uint64_t> queue;
    std::unordered_map<std::uint64_t, Transcript> transcripts;

    whisper_context* context = nullptr;
    bool onGpu = false;
    std::thread worker;

    void Start()
    {
        worker = std::thread([this] { Run(); });
        Running& running = AllRunning();
        std::lock_guard guard(running.lock);
        running.workers.push_back(this);
    }

    void End()
    {
        {
            std::lock_guard guard(lock);
            ending = true;
        }
        woken.notify_all();
        if (worker.joinable())
            worker.join();
        if (context != nullptr)
            whisper_free(std::exchange(context, nullptr));
    }

    void Fail(std::string why)
    {
        Logger::Log::Warning("Transcription: {}", why);
        std::lock_guard guard(lock);
        state = Script::RecognizerState::Failed;
        error = std::move(why);
        for (auto& [id, transcript] : transcripts)
            if (transcript.state == Script::TranscriptState::Queued)
            {
                transcript.state = Script::TranscriptState::Failed;
                transcript.error = error;
            }
        queue.clear();
    }

    void Load(int gpu)
    {
        whisper_context_params parameters = whisper_context_default_params();
        parameters.use_gpu = gpu >= 0;
        parameters.gpu_device = std::max(gpu, 0);
        parameters.flash_attn = gpu >= 0;
        context = whisper_init_from_file_with_params(modelPath.c_str(), parameters);
        onGpu = context != nullptr && gpu >= 0;
    }

    void Run()
    {
        InitializeLogOnce();
        const auto began = std::chrono::steady_clock::now();
        const int gpu = useGpu ? ChooseGpu() : -1;
        // After the GPU backend's own exit handlers, so it runs before them.
        static const int registered = std::atexit(&Implementation::StopAll);
        static_cast<void>(registered);
        Load(gpu);
        if (context == nullptr && gpu >= 0)
            Load(-1);
        if (context == nullptr)
        {
            Fail(modelPath + " is not a model whisper.cpp can load");
            return;
        }
        // The first run on a GPU makes its programs.
        Transcript warm;
        warm.samples.assign(kFewestSamples, 0.0f);
        warm.language = "en";
        std::string text, details;
        Make(warm, text, details, nullptr);
        Logger::Log::Info("Transcription: the recognizer is ready on the {} after {:.1f} s", onGpu ? "GPU" : "processor",
                          std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count());
        {
            std::lock_guard guard(lock);
            state = Script::RecognizerState::Ready;
            info = nlohmann::json({{"device", onGpu ? "GPU" : "processor"}, {"multilingual", whisper_is_multilingual(context) != 0}}).dump();
        }
        for (;;)
        {
            std::uint64_t id = 0;
            Transcript work;
            {
                std::unique_lock guard(lock);
                woken.wait(guard, [&] { return ending || !queue.empty(); });
                if (ending)
                    return;
                id = queue.front();
                queue.pop_front();
                const auto at = transcripts.find(id);
                if (at == transcripts.end() || at->second.state != Script::TranscriptState::Queued)
                    continue;
                at->second.state = Script::TranscriptState::Running;
                work.samples = std::move(at->second.samples);
                work.language = at->second.language;
                work.prompt = at->second.prompt;
            }
            Wanted wanted{this, id};
            const bool made = Make(work, text, details, &wanted);
            std::lock_guard guard(lock);
            const auto at = transcripts.find(id);
            if (at == transcripts.end() || at->second.state != Script::TranscriptState::Running)
                continue;
            at->second.state = made ? Script::TranscriptState::Done : Script::TranscriptState::Failed;
            at->second.text = made ? text : std::string();
            at->second.info = details;
            at->second.error = made ? "" : "whisper.cpp could not read the audio";
        }
    }

    // Whether a transcript is still wanted, asked while it is made.
    struct Wanted
    {
        Implementation* owner;
        std::uint64_t id;

        static bool Abort(void* data)
        {
            const auto* wanted = static_cast<const Wanted*>(data);
            std::lock_guard guard(wanted->owner->lock);
            const auto at = wanted->owner->transcripts.find(wanted->id);
            return wanted->owner->ending || at == wanted->owner->transcripts.end() || at->second.state != Script::TranscriptState::Running;
        }
    };

    bool Make(const Transcript& work, std::string& text, std::string& details, Wanted* wanted)
    {
        const auto began = std::chrono::steady_clock::now();
        whisper_full_params parameters = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        parameters.n_threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u));
        parameters.no_context = true;
        parameters.no_timestamps = true;
        parameters.print_progress = false;
        parameters.print_realtime = false;
        parameters.print_timestamps = false;
        parameters.print_special = false;
        parameters.suppress_blank = true;
        parameters.suppress_nst = true;
        // A model of English alone writes English. Of several languages, whisper finds which; one it was not to choose is
        // written again in the first.
        const bool multilingual = whisper_is_multilingual(context) != 0;
        std::vector<std::string> languages = multilingual ? Languages(work.language) : std::vector<std::string>();
        if (languages.empty())
            languages.emplace_back("en");
        parameters.language = languages.size() > 1 ? "auto" : languages.front().c_str();
        parameters.initial_prompt = work.prompt.empty() ? nullptr : work.prompt.c_str();
        if (!onGpu)
            parameters.audio_ctx =
                std::min(kMostSteps, static_cast<int>(work.samples.size()) / WHISPER_SAMPLE_RATE * kStepsPerSecond + kMoreSteps);
        if (wanted != nullptr)
        {
            parameters.abort_callback = &Wanted::Abort;
            parameters.abort_callback_user_data = wanted;
        }
        std::vector<float> padded;
        const std::vector<float>* samples = &work.samples;
        if (samples->size() < kFewestSamples)
        {
            padded = work.samples;
            padded.resize(kFewestSamples, 0.0f);
            samples = &padded;
        }
        if (whisper_full(context, parameters, samples->data(), static_cast<int>(samples->size())) != 0)
            return false;
        const auto heard = [&] { return std::string(multilingual ? whisper_lang_str(whisper_full_lang_id(context)) : "en"); };
        if (languages.size() > 1 && std::find(languages.begin(), languages.end(), heard()) == languages.end())
        {
            parameters.language = languages.front().c_str();
            if (whisper_full(context, parameters, samples->data(), static_cast<int>(samples->size())) != 0)
                return false;
        }
        text.clear();
        double sure = 0.0, silence = 0.0;
        int words = 0;
        const int segments = whisper_full_n_segments(context);
        for (int segment = 0; segment < segments; ++segment)
        {
            text += whisper_full_get_segment_text(context, segment);
            silence = std::max(silence, static_cast<double>(whisper_full_get_segment_no_speech_prob(context, segment)));
            for (int token = 0; token < whisper_full_n_tokens(context, segment); ++token)
            {
                if (whisper_full_get_token_id(context, segment, token) >= whisper_token_eot(context))
                    continue;
                sure += static_cast<double>(whisper_full_get_token_p(context, segment, token));
                ++words;
            }
        }
        text = Trimmed(std::move(text));
        details = nlohmann::json({{"no_speech", silence},
                                  {"confidence", words > 0 ? sure / words : 0.0},
                                  {"language", heard()},
                                  {"milliseconds", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count()}})
                      .dump();
        return true;
    }
};

Recognizer::Recognizer() : m_Implementation(std::make_unique<Implementation>())
{
}

Recognizer::~Recognizer()
{
    Implementation::Running& running = Implementation::AllRunning();
    std::lock_guard guard(running.lock);
    std::erase(running.workers, m_Implementation.get());
    m_Implementation->End();
}

std::shared_ptr<Recognizer> Recognizer::Open(std::string modelPath, bool useGpu)
{
    std::shared_ptr<Recognizer> recognizer(new Recognizer());
    recognizer->m_Implementation->modelPath = std::move(modelPath);
    recognizer->m_Implementation->useGpu = useGpu;
    recognizer->m_Implementation->Start();
    return recognizer;
}

Script::RecognizerState Recognizer::State() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->state;
}

std::string Recognizer::Error() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->error;
}

std::string Recognizer::Info() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->info;
}

void Recognizer::Recognize(std::uint64_t transcript, std::span<const std::int16_t> samples, std::string_view language, std::string_view prompt)
{
    std::vector<float> heard;
    heard.reserve(samples.size());
    for (const std::int16_t sample : samples)
        heard.push_back(static_cast<float>(sample) / 32768.0f);
    {
        std::lock_guard guard(m_Implementation->lock);
        Implementation::Transcript& made = m_Implementation->transcripts[transcript];
        if (m_Implementation->state == Script::RecognizerState::Failed)
        {
            made.state = Script::TranscriptState::Failed;
            made.error = m_Implementation->error;
            return;
        }
        made.samples = std::move(heard);
        made.language = std::string(language);
        made.prompt = std::string(prompt);
        m_Implementation->queue.push_back(transcript);
    }
    m_Implementation->woken.notify_all();
}

Script::TranscriptState Recognizer::GetTranscriptState(std::uint64_t transcript) const
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->transcripts.find(transcript);
    return at != m_Implementation->transcripts.end() ? at->second.state : Script::TranscriptState::Failed;
}

std::string Recognizer::Text(std::uint64_t transcript) const
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->transcripts.find(transcript);
    return at != m_Implementation->transcripts.end() ? at->second.text : std::string();
}

std::string Recognizer::TranscriptError(std::uint64_t transcript) const
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->transcripts.find(transcript);
    return at != m_Implementation->transcripts.end() ? at->second.error : std::string("no such transcript");
}

std::string Recognizer::TranscriptInfo(std::uint64_t transcript) const
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->transcripts.find(transcript);
    return at != m_Implementation->transcripts.end() ? at->second.info : std::string();
}

void Recognizer::Cancel(std::uint64_t transcript)
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->transcripts.find(transcript);
    if (at != m_Implementation->transcripts.end() &&
        (at->second.state == Script::TranscriptState::Queued || at->second.state == Script::TranscriptState::Running))
        at->second.state = Script::TranscriptState::Cancelled;
}

void Recognizer::Release(std::uint64_t transcript)
{
    std::lock_guard guard(m_Implementation->lock);
    m_Implementation->transcripts.erase(transcript);
}

} // namespace GameEngine::Transcription
