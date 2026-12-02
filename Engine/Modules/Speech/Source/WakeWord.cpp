#include "Speech/WakeWord.h"

#include "Logger/Logger.h"
#include "OnnxRuntime.h"
#include "WakeWordModel.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace GameEngine::Speech
{

namespace
{
constexpr std::uint32_t kSampleRate = 16000;
// Audio this far behind is dropped unheard, rather than kept.
constexpr std::size_t kMostWaiting = 4 * kSampleRate;
// After the word is heard, it is not heard again within this much audio: a score that wavers as the word passes is one word.
constexpr std::uint64_t kOnceWithin = kSampleRate;
} // namespace

struct WakeWord::Implementation
{
    // The wake words whose workers run. A process that ends with one open stops it before the runtime's own globals go;
    // the list itself is never destroyed.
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

    mutable std::mutex lock;
    std::condition_variable woken;
    bool ending = false;
    Script::WakeWordState state = Script::WakeWordState::Loading;
    std::string error;
    // Audio waiting to be listened to, and how many samples given before it were listened to or dropped.
    std::vector<std::int16_t> waiting;
    std::uint64_t passed = 0;
    bool reset = false;
    std::vector<Script::WakeWordHeard> heard;
    double workSeconds = 0.0;

    // Read by any thread once the wake word is ready, and not changed after.
    WakeWordPart part;
    std::unique_ptr<WakeWordModel> model;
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
        state = Script::WakeWordState::Failed;
        error = std::move(why);
        passed += waiting.size();
        waiting.clear();
    }

    bool Load(std::string& why)
    {
        if (!part.Read(partPath, why))
            return false;
        const OnnxRuntime* runtime = OnnxRuntime::Load(why);
        if (runtime == nullptr)
            return false;
        // After the runtime's own exit handlers, so it runs before them.
        static const int registered = std::atexit(&Implementation::StopAll);
        static_cast<void>(registered);
        model = WakeWordModel::Open(*runtime, part, why);
        return model != nullptr;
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
        Logger::Log::Info("Speech: the wake word '{}' listens after {:.1f} s", part.id, seconds);
        {
            std::lock_guard guard(lock);
            state = Script::WakeWordState::Ready;
        }
        std::vector<std::int16_t> steps;
        bool armed = true;
        std::uint64_t quietUntil = 0;
        for (;;)
        {
            {
                std::unique_lock guard(lock);
                woken.wait(guard, [&] { return ending || reset || waiting.size() >= WakeWordModel::kStepSamples; });
                if (ending)
                    return;
                if (reset)
                {
                    reset = false;
                    model->Reset();
                    armed = true;
                    quietUntil = 0;
                }
                const std::size_t whole = waiting.size() - waiting.size() % WakeWordModel::kStepSamples;
                steps.assign(waiting.begin(), waiting.begin() + static_cast<std::ptrdiff_t>(whole));
                waiting.erase(waiting.begin(), waiting.begin() + static_cast<std::ptrdiff_t>(whole));
            }
            if (!Listen(steps, armed, quietUntil))
                return;
        }
    }

    // Listens to whole steps, outside the lock. The word is heard once each time the score rises to the threshold, and not
    // again within kOnceWithin.
    bool Listen(const std::vector<std::int16_t>& steps, bool& armed, std::uint64_t& quietUntil)
    {
        for (std::size_t at = 0; at < steps.size(); at += WakeWordModel::kStepSamples)
        {
            const auto began = std::chrono::steady_clock::now();
            float score = -1.0f;
            std::string why;
            if (!model->Step(std::span(steps).subspan(at, WakeWordModel::kStepSamples), score, why))
            {
                Fail(std::move(why));
                return false;
            }
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
            std::lock_guard guard(lock);
            workSeconds += seconds;
            passed += WakeWordModel::kStepSamples;
            if (reset)
            {
                // What follows the gap is listened to after the reset; the rest of these steps is dropped.
                passed += steps.size() - at - WakeWordModel::kStepSamples;
                return true;
            }
            if (score >= part.threshold && armed && passed >= quietUntil)
            {
                heard.push_back({passed, score});
                armed = false;
                quietUntil = passed + kOnceWithin;
            }
            else if (score < part.threshold)
                armed = true;
        }
        return true;
    }
};

WakeWord::WakeWord() : m_Implementation(std::make_unique<Implementation>())
{
}

WakeWord::~WakeWord()
{
    Implementation::Running& running = Implementation::AllRunning();
    std::lock_guard guard(running.lock);
    std::erase(running.workers, m_Implementation.get());
    m_Implementation->End();
}

std::shared_ptr<WakeWord> WakeWord::Open(std::string partPath)
{
    std::shared_ptr<WakeWord> wakeWord(new WakeWord());
    wakeWord->m_Implementation->partPath = std::move(partPath);
    wakeWord->m_Implementation->Start();
    return wakeWord;
}

Script::WakeWordState WakeWord::State() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->state;
}

std::string WakeWord::Error() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->error;
}

std::string WakeWord::Info() const
{
    const Implementation& implementation = *m_Implementation;
    std::lock_guard guard(implementation.lock);
    if (implementation.state != Script::WakeWordState::Ready)
        return {};
    return nlohmann::json({{"id", implementation.part.id},
                           {"words", implementation.part.words},
                           {"threshold", implementation.part.threshold},
                           {"listened_seconds", static_cast<double>(implementation.passed) / kSampleRate},
                           {"work_seconds", implementation.workSeconds}})
        .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

void WakeWord::Listen(std::span<const std::int16_t> samples)
{
    Implementation& implementation = *m_Implementation;
    {
        std::lock_guard guard(implementation.lock);
        if (implementation.state != Script::WakeWordState::Ready)
        {
            implementation.passed += samples.size();
            return;
        }
        implementation.waiting.insert(implementation.waiting.end(), samples.begin(), samples.end());
        if (implementation.waiting.size() > kMostWaiting)
        {
            const std::size_t dropped = implementation.waiting.size() - kMostWaiting;
            implementation.waiting.erase(implementation.waiting.begin(), implementation.waiting.begin() + static_cast<std::ptrdiff_t>(dropped));
            implementation.passed += dropped;
            implementation.reset = true;
        }
        if (implementation.waiting.size() < WakeWordModel::kStepSamples && !implementation.reset)
            return;
    }
    implementation.woken.notify_one();
}

void WakeWord::Reset()
{
    Implementation& implementation = *m_Implementation;
    {
        std::lock_guard guard(implementation.lock);
        implementation.passed += implementation.waiting.size();
        implementation.waiting.clear();
        implementation.reset = true;
    }
    implementation.woken.notify_one();
}

std::int32_t WakeWord::ReadHeard(std::int32_t from, std::span<Script::WakeWordHeard> heard) const
{
    const Implementation& implementation = *m_Implementation;
    std::lock_guard guard(implementation.lock);
    const std::size_t start = static_cast<std::size_t>(std::max(from, 0));
    if (start >= implementation.heard.size())
        return 0;
    const std::size_t count = implementation.heard.size() - start;
    std::copy_n(implementation.heard.begin() + static_cast<std::ptrdiff_t>(start), std::min(count, heard.size()), heard.begin());
    return static_cast<std::int32_t>(count);
}

} // namespace GameEngine::Speech
