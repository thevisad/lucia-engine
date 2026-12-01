#include "Speech/Voice.h"

#include "EnglishPhonemes.h"
#include "KokoroModel.h"
#include "Logger/Logger.h"
#include "OnnxRuntime.h"
#include "PhonemeText.h"
#include "SpeechPieces.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <format>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace GameEngine::Speech
{

namespace
{
constexpr float kSlowest = 0.5f;
constexpr float kFastest = 2.0f;
// Of the silence the model makes before a piece, the frames that are kept.
constexpr std::int64_t kKeptLeadFrames = 1;
// A GPU slower than this, in seconds of work for a second of speech, is not worth using.
constexpr double kSlowestGpu = 0.7;
// The first run of each length makes the GPU's programs: these make them before the first real line.
constexpr const char* kWarmUps[] = {"Hi!", "Hi there, how are you?", "Let me think about that for a little while, all right?"};

std::int16_t ToSample(float value)
{
    return static_cast<std::int16_t>(std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f));
}
} // namespace

struct Voice::Implementation
{
    struct Speech
    {
        std::string text;
        float speed = 1.0f;
        Script::SpeechState state = Script::SpeechState::Queued;
        std::string error;
        std::vector<std::int16_t> samples;
        std::vector<Script::SpeechSound> sounds;
    };

    // The voices whose workers run. A process that ends with one open stops it before the runtime's own globals go; the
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

    std::string partPath;
    Script::SpeechDevice device = Script::SpeechDevice::Automatic;

    mutable std::mutex lock;
    std::condition_variable woken;
    bool ending = false;
    Script::VoiceState state = Script::VoiceState::Loading;
    std::string error;
    std::string info;
    std::deque<std::uint64_t> queue;
    std::unordered_map<std::uint64_t, Speech> speeches;

    // Read by any thread once the voice is ready, and not changed after.
    EnglishPhonemes phonemes;
    VoicePart part;
    std::unique_ptr<KokoroModel> model;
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
        model.reset();
    }

    void Fail(std::string why)
    {
        Logger::Log::Warning("Speech: {}", why);
        std::lock_guard guard(lock);
        state = Script::VoiceState::Failed;
        error = std::move(why);
        for (auto& [id, speech] : speeches)
            if (speech.state == Script::SpeechState::Queued)
            {
                speech.state = Script::SpeechState::Failed;
                speech.error = error;
            }
        queue.clear();
    }

    bool Load(std::string& why)
    {
        if (!part.Read(partPath, why))
            return false;
        for (std::size_t index = 0; index < part.lexicons.size(); ++index)
            // misaki's gold lexicon is the sure one, and so are the voice's own names; silver comes after them.
            if (!phonemes.AddLexicon(part.lexicons[index], part.lexicons[index].find("silver") == std::string::npos, why))
                return false;
        const OnnxRuntime* runtime = OnnxRuntime::Load(why);
        if (runtime == nullptr)
            return false;
        // After the runtime's own exit handlers, so it runs before them.
        static const int registered = std::atexit(&Implementation::StopAll);
        static_cast<void>(registered);
        const bool gpu = device == Script::SpeechDevice::Automatic && runtime->Gpu() != nullptr;
        if (gpu && !Try(*runtime, true, why))
        {
            Logger::Log::Warning("Speech: not on the GPU: {}", why);
            model.reset();
        }
        return model || Try(*runtime, false, why);
    }

    bool Try(const OnnxRuntime& runtime, bool gpu, std::string& why)
    {
        model = KokoroModel::Open(runtime, part, gpu, why);
        MadeSpeech made;
        for (const char* text : kWarmUps)
            if (model && !model->Make(phonemes.Read(text), part.speed, made, why))
                model.reset();
        if (!model || !gpu)
            return model != nullptr;
        // A GPU without a driver for this is drawn in software, far slower than the processor.
        const auto began = std::chrono::steady_clock::now();
        if (!model->Make(phonemes.Read(kWarmUps[1]), part.speed, made, why))
            return false;
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        const double heard = static_cast<double>(made.samples.size()) / part.sampleRate;
        if (seconds < kSlowestGpu * heard)
            return true;
        why = std::format("it takes {:.1f} s to make {:.1f} s of speech", seconds, heard);
        return false;
    }

    void Run()
    {
        std::string why;
        const auto began = std::chrono::steady_clock::now();
        if (!Load(why))
        {
            Fail(std::move(why));
            return;
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        Logger::Log::Info("Speech: the voice '{}' is ready on the {} after {:.1f} s", part.id, model->OnGpu() ? "GPU" : "processor", seconds);
        {
            std::lock_guard guard(lock);
            state = Script::VoiceState::Ready;
            info = nlohmann::json({{"id", part.id}, {"sample_rate", part.sampleRate}, {"device", model->OnGpu() ? "GPU" : "processor"}})
                       .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        }
        for (;;)
        {
            std::uint64_t id = 0;
            std::string text;
            float speed = 1.0f;
            {
                std::unique_lock guard(lock);
                woken.wait(guard, [&] { return ending || !queue.empty(); });
                if (ending)
                    return;
                id = queue.front();
                queue.pop_front();
                const auto at = speeches.find(id);
                if (at == speeches.end() || at->second.state != Script::SpeechState::Queued)
                    continue;
                at->second.state = Script::SpeechState::Making;
                text = at->second.text;
                speed = at->second.speed;
            }
            Make(id, text, speed);
        }
    }

    // Whether the speech is still wanted.
    bool Wanted(std::uint64_t id) const
    {
        std::lock_guard guard(lock);
        const auto at = speeches.find(id);
        return !ending && at != speeches.end() && at->second.state == Script::SpeechState::Making;
    }

    void Make(std::uint64_t id, const std::string& text, float speed)
    {
        MadeSpeech made;
        std::string why;
        for (const std::string& piece : SpeechPieces(text))
        {
            std::u32string rest = phonemes.Read(piece);
            while (!rest.empty())
            {
                if (!Wanted(id))
                    return;
                // A piece too long for the model is cut at a space.
                std::u32string_view now = rest;
                if (now.size() > KokoroModel::kMostPhonemes)
                {
                    const std::size_t space = now.substr(0, KokoroModel::kMostPhonemes).rfind(U' ');
                    now = now.substr(0, space == std::u32string_view::npos ? KokoroModel::kMostPhonemes : space + 1);
                }
                if (!model->Make(now, part.speed * speed, made, why))
                {
                    Logger::Log::Warning("Speech: {}", why);
                    std::lock_guard guard(lock);
                    if (const auto at = speeches.find(id); at != speeches.end() && at->second.state == Script::SpeechState::Making)
                    {
                        at->second.state = Script::SpeechState::Failed;
                        at->second.error = why;
                    }
                    return;
                }
                Publish(id, made);
                rest.erase(0, now.size());
            }
        }
        std::lock_guard guard(lock);
        if (const auto at = speeches.find(id); at != speeches.end() && at->second.state == Script::SpeechState::Making)
            at->second.state = Script::SpeechState::Done;
    }

    void Publish(std::uint64_t id, const MadeSpeech& made)
    {
        if (made.samples.empty())
            return;
        const std::int64_t lead = std::max<std::int64_t>(0, made.frames.front() - kKeptLeadFrames);
        const std::size_t skipped = std::min(made.samples.size(), static_cast<std::size_t>(lead) * part.frameHop);
        const float rate = static_cast<float>(part.sampleRate);
        std::lock_guard guard(lock);
        const auto at = speeches.find(id);
        if (at == speeches.end() || at->second.state != Script::SpeechState::Making)
            return;
        Speech& speech = at->second;
        const std::size_t before = speech.samples.size();
        speech.samples.reserve(before + made.samples.size() - skipped);
        for (std::size_t index = skipped; index < made.samples.size(); ++index)
            speech.samples.push_back(ToSample(made.samples[index]));
        std::int64_t frame = made.frames.front() - lead;
        for (std::size_t index = 0; index < made.phonemes.size(); ++index)
        {
            const std::int64_t to = frame + made.frames[index + 1];
            speech.sounds.push_back({(static_cast<float>(before) + static_cast<float>(frame * part.frameHop)) / rate,
                                     (static_cast<float>(before) + static_cast<float>(to * part.frameHop)) / rate,
                                     static_cast<std::uint32_t>(made.phonemes[index])});
            frame = to;
        }
    }
};

Voice::Voice() : m_Implementation(std::make_unique<Implementation>())
{
}

Voice::~Voice()
{
    Implementation::Running& running = Implementation::AllRunning();
    std::lock_guard guard(running.lock);
    std::erase(running.workers, m_Implementation.get());
    m_Implementation->End();
}

std::shared_ptr<Voice> Voice::Open(std::string partPath, Script::SpeechDevice device)
{
    std::shared_ptr<Voice> voice(new Voice());
    voice->m_Implementation->partPath = std::move(partPath);
    voice->m_Implementation->device = device;
    voice->m_Implementation->Start();
    return voice;
}

Script::VoiceState Voice::State() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->state;
}

std::string Voice::Error() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->error;
}

std::string Voice::Info() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->info;
}

std::string Voice::Pronounce(std::string_view text) const
{
    if (State() != Script::VoiceState::Ready)
        return {};
    std::string sounds;
    for (const std::string& piece : SpeechPieces(text))
        sounds += (sounds.empty() ? "" : " ") + ToUtf8(m_Implementation->phonemes.Read(piece));
    return sounds;
}

void Voice::Say(std::uint64_t speech, std::string_view text, float speed)
{
    {
        std::lock_guard guard(m_Implementation->lock);
        Implementation::Speech& made = m_Implementation->speeches[speech];
        made.text = std::string(text);
        made.speed = std::isfinite(speed) && speed > 0.0f ? std::clamp(speed, kSlowest, kFastest) : 1.0f;
        if (m_Implementation->state == Script::VoiceState::Failed)
        {
            made.state = Script::SpeechState::Failed;
            made.error = m_Implementation->error;
            return;
        }
        m_Implementation->queue.push_back(speech);
    }
    m_Implementation->woken.notify_all();
}

Script::SpeechState Voice::GetSpeechState(std::uint64_t speech) const
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->speeches.find(speech);
    return at != m_Implementation->speeches.end() ? at->second.state : Script::SpeechState::Failed;
}

std::string Voice::SpeechError(std::uint64_t speech) const
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->speeches.find(speech);
    return at != m_Implementation->speeches.end() ? at->second.error : std::string("no such speech");
}

std::int32_t Voice::SampleCount(std::uint64_t speech) const
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->speeches.find(speech);
    return at != m_Implementation->speeches.end() ? static_cast<std::int32_t>(at->second.samples.size()) : 0;
}

template <typename Value>
static std::int32_t CopyFrom(const std::vector<Value>& values, std::int32_t from, std::span<Value> to)
{
    const std::size_t first = std::min(static_cast<std::size_t>(std::max(from, 0)), values.size());
    const std::size_t count = values.size() - first;
    std::copy_n(values.begin() + static_cast<std::ptrdiff_t>(first), std::min(count, to.size()), to.begin());
    return static_cast<std::int32_t>(count);
}

std::int32_t Voice::ReadSamples(std::uint64_t speech, std::int32_t from, std::span<std::int16_t> samples) const
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->speeches.find(speech);
    return at != m_Implementation->speeches.end() ? CopyFrom(at->second.samples, from, samples) : 0;
}

std::int32_t Voice::ReadSounds(std::uint64_t speech, std::int32_t from, std::span<Script::SpeechSound> sounds) const
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->speeches.find(speech);
    return at != m_Implementation->speeches.end() ? CopyFrom(at->second.sounds, from, sounds) : 0;
}

void Voice::Stop(std::uint64_t speech)
{
    std::lock_guard guard(m_Implementation->lock);
    const auto at = m_Implementation->speeches.find(speech);
    if (at != m_Implementation->speeches.end() &&
        (at->second.state == Script::SpeechState::Queued || at->second.state == Script::SpeechState::Making))
        at->second.state = Script::SpeechState::Stopped;
}

void Voice::Release(std::uint64_t speech)
{
    std::lock_guard guard(m_Implementation->lock);
    m_Implementation->speeches.erase(speech);
}

} // namespace GameEngine::Speech
