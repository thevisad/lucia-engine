#include "Vision/Watcher.h"

#include "CameraCapture.h"
#include "Logger/Logger.h"
#include "MediaPipe.h"
#include "SightTask.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace GameEngine::Vision
{

namespace
{
using Clock = std::chrono::steady_clock;

constexpr float kPicturesPerSecond = 10.0f;
constexpr float kMostPicturesPerSecond = 60.0f;
constexpr std::size_t kSights = 4;
// The brightness is read from one pixel of this many.
constexpr std::size_t kBrightnessStep = 31;

const char* Name(std::size_t sight)
{
    constexpr std::array<const char*, kSights> kNames = {"faces", "hands", "bodies", "objects"};
    return kNames[sight];
}

float BrightnessOf(const Image::Image8& picture)
{
    std::uint64_t sum = 0, count = 0;
    for (std::size_t at = 0; at + 2 < picture.Pixels.size(); at += 3u * kBrightnessStep, ++count)
        sum += (picture.Pixels[at] * 54u + picture.Pixels[at + 1] * 183u + picture.Pixels[at + 2] * 19u) >> 8;
    return count == 0 ? 0.0f : static_cast<float>(sum) / static_cast<float>(count) / 255.0f;
}
} // namespace

struct Watcher::Implementation
{
    // The watchers whose workers run. A process that ends with one open stops it before MediaPipe's own globals go;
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
            one->Stop();
        running.workers.clear();
    }

    // What is asked of a sight, and the version the worker has taken up.
    struct Asked
    {
        std::string model;
        float everySeconds = 0.0f;
        std::uint64_t version = 0;
    };
    struct Working
    {
        std::unique_ptr<SightTask> task;
        std::string model;
        std::uint64_t version = 0;
        Clock::time_point next{};
        float everySeconds = 0.0f;
    };

    bool hasCamera = false;
    std::string camera;
    Clock::duration every{};

    mutable std::mutex lock;
    std::condition_variable woken;
    bool stopping = false;
    Image::Image8 shown;
    bool hasShown = false;
    std::array<Asked, kSights> asked;
    Script::WatcherState state = Script::WatcherState::Opening;
    std::string error;
    std::array<std::string, kSights> sightErrors;
    std::uint64_t pictures = 0;
    Mathematics::Vector2 size{0.0f, 0.0f};
    float brightness = 0.0f;
    std::shared_ptr<const Seen> latest = std::make_shared<const Seen>();

    std::array<Working, kSights> working;
    Seen seen;
    std::int64_t lastTimestamp = 0;
    Clock::time_point started = Clock::now();
    std::thread worker;

    void Start()
    {
        worker = std::thread([this] { Run(); });
        Running& running = AllRunning();
        std::lock_guard guard(running.lock);
        running.workers.push_back(this);
    }

    void Stop()
    {
        {
            std::lock_guard guard(lock);
            stopping = true;
        }
        woken.notify_all();
        if (worker.joinable())
            worker.join();
        for (Working& work : working)
            work.task.reset();
    }

    bool Stopping() const
    {
        std::lock_guard guard(lock);
        return stopping;
    }

    void Fail(std::string why)
    {
        Logger::Log::Warning("Vision: {}", why);
        std::lock_guard guard(lock);
        state = Script::WatcherState::Failed;
        error = std::move(why);
    }

    void Run()
    {
        if (hasCamera)
            WatchCamera();
        else
            WatchPictures();
    }

    void WatchCamera()
    {
        const float rate = std::chrono::duration<float>(Clock::duration(std::chrono::seconds(1))).count() /
                           std::chrono::duration<float>(every).count();
        std::string why;
        std::unique_ptr<CameraCapture> capture = CameraCapture::Open(camera, rate, why);
        if (!capture)
        {
            Fail(std::move(why));
            return;
        }
        Logger::Log::Info("Vision: watching '{}'", capture->Name());
        SetWatching();
        Image::Image8 picture;
        Clock::time_point next = Clock::now();
        while (!Stopping())
        {
            const Clock::time_point now = Clock::now();
            const CameraCapture::Result result = capture->Next(now >= next && Due(now), picture, why);
            if (result == CameraCapture::Result::Lost)
            {
                Fail(std::move(why));
                return;
            }
            if (result != CameraCapture::Result::Frame)
                continue;
            // A camera's frames never fall exactly on the asked times: half a frame of slack keeps the rate.
            next = std::max(next + every, now + every / 2);
            Look(picture);
        }
    }

    void WatchPictures()
    {
        SetWatching();
        Image::Image8 picture;
        for (;;)
        {
            {
                std::unique_lock guard(lock);
                woken.wait(guard, [&] { return stopping || hasShown; });
                if (stopping)
                    return;
                std::swap(picture, shown);
                hasShown = false;
            }
            Look(picture);
        }
    }

    void SetWatching()
    {
        std::lock_guard guard(lock);
        state = Script::WatcherState::Watching;
    }

    // Whether a sight is asked for and it is time for it, or something new is asked. A picture nobody looks at is not read.
    bool Due(Clock::time_point now) const
    {
        std::lock_guard guard(lock);
        for (std::size_t sight = 0; sight < kSights; ++sight)
            if (working[sight].version != asked[sight].version || (working[sight].task && now >= working[sight].next))
                return true;
        return false;
    }

    // Loads the models asked for since the last picture, and lets go of those no longer asked for.
    void TakeUp()
    {
        for (std::size_t sight = 0; sight < kSights; ++sight)
        {
            Asked wanted;
            {
                std::lock_guard guard(lock);
                wanted = asked[sight];
            }
            Working& work = working[sight];
            if (work.version == wanted.version)
                continue;
            work.version = wanted.version;
            work.everySeconds = wanted.everySeconds;
            work.next = {};
            if (work.task && work.model == wanted.model)
                continue;
            work.model = wanted.model;
            work.task.reset();
            std::string why;
            if (!wanted.model.empty())
            {
                if (const MediaPipe* library = MediaPipe::Load(why))
                {
                    // After the library's own exit handlers, so it runs before them.
                    static const int registered = std::atexit(&Implementation::StopAll);
                    static_cast<void>(registered);
                    work.task = SightTask::Create(*library, static_cast<Script::Sight>(sight), wanted.model, why);
                }
                if (!work.task)
                    Logger::Log::Warning("Vision: cannot look for {}: {}", Name(sight), why);
            }
            Forget(sight);
            std::lock_guard guard(lock);
            sightErrors[sight] = work.task || wanted.model.empty() ? std::string() : why;
        }
    }

    void Forget(std::size_t sight)
    {
        switch (static_cast<Script::Sight>(sight))
        {
        case Script::Sight::Faces:
            seen.faces.clear();
            break;
        case Script::Sight::Hands:
            seen.hands.clear();
            break;
        case Script::Sight::Bodies:
            seen.body.clear();
            break;
        case Script::Sight::Objects:
            seen.objects.clear();
            break;
        }
    }

    void Look(const Image::Image8& picture)
    {
        TakeUp();
        const Clock::time_point now = Clock::now();
        const Mathematics::Vector2 pixels(static_cast<float>(picture.Width), static_cast<float>(picture.Height));
        const std::int64_t elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - started).count();
        lastTimestamp = std::max(lastTimestamp + 1, elapsed);
        MpImagePtr image = nullptr;
        std::string why;
        for (std::size_t sight = 0; sight < kSights; ++sight)
        {
            Working& work = working[sight];
            if (!work.task || now < work.next)
                continue;
            const MediaPipe& library = *MediaPipe::Load(why);
            if (image == nullptr)
            {
                char* text = nullptr;
                if (library.ImageCreate(kMpImageFormatSrgb, static_cast<int>(picture.Width), static_cast<int>(picture.Height),
                                        picture.Pixels.data(), static_cast<int>(picture.Pixels.size()), &image, &text) != kMpOk)
                {
                    if (text != nullptr)
                        library.ErrorFree(text);
                    break;
                }
            }
            work.next = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(work.everySeconds));
            if (!work.task->Look(image, pixels, lastTimestamp, seen, why))
            {
                Logger::Log::Warning("Vision: no longer looking for {}: {}", Name(sight), why);
                work.task.reset();
                Forget(sight);
                std::lock_guard guard(lock);
                sightErrors[sight] = why;
            }
        }
        if (image != nullptr)
            MediaPipe::Load(why)->ImageFree(image);
        auto published = std::make_shared<const Seen>(seen);
        std::lock_guard guard(lock);
        latest = std::move(published);
        size = pixels;
        brightness = BrightnessOf(picture);
        ++pictures;
    }
};

Watcher::Watcher() : m_Implementation(std::make_unique<Implementation>())
{
}

Watcher::~Watcher()
{
    Implementation::Running& running = Implementation::AllRunning();
    std::lock_guard guard(running.lock);
    std::erase(running.workers, m_Implementation.get());
    m_Implementation->Stop();
}

std::shared_ptr<Watcher> Watcher::OpenCamera(std::string camera, float picturesPerSecond)
{
    std::shared_ptr<Watcher> watcher(new Watcher());
    Implementation& made = *watcher->m_Implementation;
    made.hasCamera = true;
    made.camera = std::move(camera);
    const float rate = picturesPerSecond > 0.0f ? std::min(picturesPerSecond, kMostPicturesPerSecond) : kPicturesPerSecond;
    made.every = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(1.0f / rate));
    made.Start();
    return watcher;
}

std::shared_ptr<Watcher> Watcher::OpenPictures()
{
    std::shared_ptr<Watcher> watcher(new Watcher());
    Implementation& made = *watcher->m_Implementation;
    made.Start();
    return watcher;
}

bool Watcher::ShowPicture(std::span<const std::uint8_t> pixels, std::int32_t width, std::int32_t height)
{
    Implementation& made = *m_Implementation;
    if (made.hasCamera || width <= 0 || height <= 0 ||
        pixels.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u)
        return false;
    {
        std::lock_guard guard(made.lock);
        made.shown.Pixels.assign(pixels.begin(), pixels.end());
        made.shown.Width = static_cast<std::uint32_t>(width);
        made.shown.Height = static_cast<std::uint32_t>(height);
        made.shown.Channels = 3;
        made.shown.Valid = true;
        made.hasShown = true;
    }
    made.woken.notify_all();
    return true;
}

void Watcher::LookFor(Script::Sight sight, std::string modelPath, float everySeconds)
{
    std::lock_guard guard(m_Implementation->lock);
    Implementation::Asked& asked = m_Implementation->asked[static_cast<std::size_t>(sight)];
    asked.model = std::move(modelPath);
    asked.everySeconds = std::max(0.0f, everySeconds);
    ++asked.version;
}

Script::WatcherState Watcher::State() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->state;
}

std::string Watcher::Error() const
{
    std::lock_guard guard(m_Implementation->lock);
    if (!m_Implementation->error.empty())
        return m_Implementation->error;
    for (const std::string& error : m_Implementation->sightErrors)
        if (!error.empty())
            return error;
    return {};
}

std::uint64_t Watcher::PictureCount() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->pictures;
}

Mathematics::Vector2 Watcher::PictureSize() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->size;
}

float Watcher::Brightness() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->brightness;
}

std::shared_ptr<const Seen> Watcher::Latest() const
{
    std::lock_guard guard(m_Implementation->lock);
    return m_Implementation->latest;
}

} // namespace GameEngine::Vision
