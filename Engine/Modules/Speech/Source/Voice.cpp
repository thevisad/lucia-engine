#include "Speech/Voice.h"

#include "EnglishPhonemes.h"
#include "JapanesePhonemes.h"
#include "KokoroModel.h"
#include "Logger/Logger.h"
#include "MandarinPhonemes.h"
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
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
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
// In the queue, not a speech: load the language the voice speaks now.
constexpr std::uint64_t kLoadLanguage = 0;

std::int16_t ToSample(float value)
{
    return static_cast<std::int16_t>(std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f));
}
} // namespace

struct Voice::Implementation
{
    // A language of the voice, read the first time it is wanted, by whichever thread wants it.
    struct Language
    {
        VoiceLanguage files;
        std::once_flag once;
        bool ready = false;
        std::string error;
        std::vector<float> style;
        std::variant<std::monostate, EnglishPhonemes, JapanesePhonemes, MandarinPhonemes> phonemes;

        std::u32string Read(std::string_view text) const
        {
            return std::visit(
                [&](const auto& reader)
                {
                    if constexpr (std::is_same_v<std::decay_t<decltype(reader)>, std::monostate>)
                        return std::u32string();
                    else
                        return reader.Read(text);
                },
                phonemes);
        }
    };

    struct Speech
    {
        std::string text;
        float speed = 1.0f;
        std::size_t language = 0;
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
    std::deque<std::uint64_t> queue;
    std::unordered_map<std::uint64_t, Speech> speeches;
    // The language a speech is said in when it is queued.
    std::size_t language = 0;

    // Read by any thread once the voice is ready, and not changed after.
    VoicePart part;
    std::vector<std::unique_ptr<Language>> languages;
    std::unique_ptr<KokoroModel> model;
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

    // The language at `index`, read on the first call; null, with why, when it cannot be read.
    const Language* Loaded(std::size_t index, std::string& why) const
    {
        Language& language = *languages[index];
        std::call_once(language.once, [&] { language.ready = ReadLanguage(language); });
        if (!language.ready)
            why = language.error;
        return language.ready ? &language : nullptr;
    }

    static bool ReadLanguage(Language& language)
    {
        std::string& why = language.error;
        if (!KokoroModel::ReadStyle(language.files.style, language.style, why))
            return false;
        const std::vector<std::string>& lexicons = language.files.lexicons;
        switch (language.files.reading)
        {
        case Reading::English:
        {
            EnglishPhonemes& english = language.phonemes.emplace<EnglishPhonemes>();
            for (const std::string& lexicon : lexicons)
                // misaki's gold lexicon is the sure one, and so are the voice's own names; silver comes after them.
                if (!english.AddLexicon(lexicon, lexicon.find("silver") == std::string::npos, why))
                    return false;
            return true;
        }
        case Reading::Japanese: return language.phonemes.emplace<JapanesePhonemes>().Load(lexicons, why);
        case Reading::Mandarin: return language.phonemes.emplace<MandarinPhonemes>().Load(lexicons, why);
        }
        return false;
    }

    bool Load(std::string& why)
    {
        if (!part.Read(partPath, why))
            return false;
        for (const VoiceLanguage& files : part.languages)
        {
            languages.push_back(std::make_unique<Language>());
            languages.back()->files = files;
        }
        const Language* own = Loaded(0, why);
        if (own == nullptr)
            return false;
        const OnnxRuntime* runtime = OnnxRuntime::Load(why);
        if (runtime == nullptr)
            return false;
        // After the runtime's own exit handlers, so it runs before them.
        static const int registered = std::atexit(&Implementation::StopAll);
        static_cast<void>(registered);
        const bool gpu = device == Script::SpeechDevice::Automatic && runtime->Gpu() != nullptr;
        if (gpu && !Try(*runtime, *own, true, why))
        {
            Logger::Log::Warning("Speech: not on the GPU: {}", why);
            model.reset();
        }
        if (!model && !Try(*runtime, *own, false, why))
            return false;
        onGpu = model->OnGpu();
        return true;
    }

    // The GPU's programs are made for lengths of text, so the warm-ups are English whatever the voice's own language.
    bool Try(const OnnxRuntime& runtime, const Language& own, bool gpu, std::string& why)
    {
        model = KokoroModel::Open(runtime, part, gpu, why);
        MadeSpeech made;
        for (const char* text : kWarmUps)
            if (model && !model->Make(own.Read(text), own.style, part.speed, made, why))
                model.reset();
        if (!model || !gpu)
            return model != nullptr;
        // A GPU without a driver for this is drawn in software, far slower than the processor.
        const auto began = std::chrono::steady_clock::now();
        if (!model->Make(own.Read(kWarmUps[1]), own.style, part.speed, made, why))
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
        Logger::Log::Info("Speech: the voice '{}' is ready on the {} after {:.1f} s", part.id, onGpu ? "GPU" : "processor", seconds);
        {
            std::lock_guard guard(lock);
            state = Script::VoiceState::Ready;
        }
        for (;;)
        {
            std::uint64_t id = 0;
            std::string text;
            float speed = 1.0f;
            std::size_t spoken = 0;
            {
                std::unique_lock guard(lock);
                woken.wait(guard, [&] { return ending || !queue.empty(); });
                if (ending)
                    return;
                id = queue.front();
                queue.pop_front();
                spoken = language;
                const auto at = speeches.find(id);
                if (id != kLoadLanguage && (at == speeches.end() || at->second.state != Script::SpeechState::Queued))
                    continue;
                if (id != kLoadLanguage)
                {
                    at->second.state = Script::SpeechState::Making;
                    text = at->second.text;
                    speed = at->second.speed;
                    spoken = at->second.language;
                }
            }
            if (id == kLoadLanguage)
                LoadLanguage(spoken);
            else
                Make(id, text, speed, spoken);
        }
    }

    void LoadLanguage(std::size_t index)
    {
        std::string why;
        const auto began = std::chrono::steady_clock::now();
        if (Loaded(index, why) == nullptr)
            Logger::Log::Warning("Speech: the voice '{}' cannot speak {}: {}", part.id, languages[index]->files.code, why);
        else
            Logger::Log::Info("Speech: the voice '{}' speaks {} after {:.1f} s", part.id, languages[index]->files.code,
                              std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count());
    }

    // Whether the speech is still wanted.
    bool Wanted(std::uint64_t id) const
    {
        std::lock_guard guard(lock);
        const auto at = speeches.find(id);
        return !ending && at != speeches.end() && at->second.state == Script::SpeechState::Making;
    }

    void FailSpeech(std::uint64_t id, const std::string& why)
    {
        Logger::Log::Warning("Speech: {}", why);
        std::lock_guard guard(lock);
        if (const auto at = speeches.find(id); at != speeches.end() && at->second.state == Script::SpeechState::Making)
        {
            at->second.state = Script::SpeechState::Failed;
            at->second.error = why;
        }
    }

    void Make(std::uint64_t id, const std::string& text, float speed, std::size_t spoken)
    {
        MadeSpeech made;
        std::string why;
        const Language* reader = Loaded(spoken, why);
        if (reader == nullptr)
        {
            FailSpeech(id, std::format("the voice cannot speak {}: {}", languages[spoken]->files.code, why));
            return;
        }
        for (const std::string& piece : SpeechPieces(text))
        {
            std::u32string rest = reader->Read(piece);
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
                if (!model->Make(now, reader->style, part.speed * speed, made, why))
                {
                    FailSpeech(id, why);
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
    if (m_Implementation->state != Script::VoiceState::Ready)
        return {};
    nlohmann::json languages = nlohmann::json::array();
    for (const VoiceLanguage& language : m_Implementation->part.languages)
        languages.push_back(language.code);
    return nlohmann::json({{"id", m_Implementation->part.id},
                           {"sample_rate", m_Implementation->part.sampleRate},
                           {"device", m_Implementation->onGpu ? "GPU" : "processor"},
                           {"language", m_Implementation->part.languages[m_Implementation->language].code},
                           {"languages", languages}})
        .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool Voice::SetLanguage(std::string_view language)
{
    {
        std::lock_guard guard(m_Implementation->lock);
        const std::vector<VoiceLanguage>& languages = m_Implementation->part.languages;
        const auto at = std::find_if(languages.begin(), languages.end(), [&](const VoiceLanguage& one) { return one.code == language; });
        if (m_Implementation->state != Script::VoiceState::Ready || at == languages.end())
            return false;
        m_Implementation->language = static_cast<std::size_t>(at - languages.begin());
        m_Implementation->queue.push_back(kLoadLanguage);
    }
    m_Implementation->woken.notify_all();
    return true;
}

std::string Voice::Pronounce(std::string_view text) const
{
    std::size_t language = 0;
    {
        std::lock_guard guard(m_Implementation->lock);
        if (m_Implementation->state != Script::VoiceState::Ready)
            return {};
        language = m_Implementation->language;
    }
    std::string why;
    const Implementation::Language* reader = m_Implementation->Loaded(language, why);
    if (reader == nullptr)
        return {};
    std::string sounds;
    for (const std::string& piece : SpeechPieces(text))
        sounds += (sounds.empty() ? "" : " ") + ToUtf8(reader->Read(piece));
    return sounds;
}

void Voice::Say(std::uint64_t speech, std::string_view text, float speed)
{
    {
        std::lock_guard guard(m_Implementation->lock);
        Implementation::Speech& made = m_Implementation->speeches[speech];
        made.text = std::string(text);
        made.language = m_Implementation->language;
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
