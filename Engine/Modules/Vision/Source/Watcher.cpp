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
#include <string>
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
    Image::Image8 last;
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

    // The camera asked for, or with none named each camera of the computer in turn until one gives pictures: the first
    // one listed can give none (an infrared or a virtual camera, one another program holds, one Windows does not allow).
    void WatchCamera()
    {
        const float rate = std::chrono::duration<float>(Clock::duration(std::chrono::seconds(1))).count() /
                           std::chrono::duration<float>(every).count();
        std::vector<CameraInfo> cameras;
        if (camera.empty())
        {
            cameras = ListCameras();
            std::string names;
            for (const CameraInfo& one : cameras)
                names += (names.empty() ? "'" : ", '") + one.name + "'";
            Logger::Log::Info("Vision: {} camera(s): {}", cameras.size(), names.empty() ? std::string("none") : names);
            if (cameras.empty())
            {
                Fail("there is no camera");
                return;
            }
        }
        else
        {
            cameras.push_back({camera, camera});
        }
        std::string reasons;
        for (const CameraInfo& one : cameras)
        {
            std::string why;
            if (WatchOne(one.id, rate, why) || Stopping())
                return;
            if (cameras.size() > 1)
                Logger::Log::Warning("Vision: {}", why);
            reasons += (reasons.empty() ? "" : "; ") + why;
        }
        Fail(std::move(reasons));
    }

    // Watches one camera until the watcher stops (true), or until it is lost (false, why in `why`). A camera that gave
    // pictures and is lost fails the watcher; one that never gave a picture leaves the next camera to be tried.
    bool WatchOne(const std::string& id, float rate, std::string& why)
    {
        std::unique_ptr<CameraCapture> capture = CameraCapture::Open(id, rate, why);
        if (!capture)
            return false;
        Logger::Log::Info("Vision: opened '{}'", capture->Name());
        bool gave = false;
        Image::Image8 picture;
        Clock::time_point next = Clock::now();
        while (!Stopping())
        {
            const Clock::time_point now = Clock::now();
            // Every frame is read until the first: it is what says the camera works.
            const CameraCapture::Result result = capture->Next(!gave || (now >= next && Due(now)), picture, why);
            if (result == CameraCapture::Result::Lost)
            {
                if (gave)
                {
                    Fail(std::move(why));
                    return true;
                }
                return false;
            }
            if (result != CameraCapture::Result::Frame)
                continue;
            if (!gave)
            {
                gave = true;
                Logger::Log::Info("Vision: watching '{}'", capture->Name());
                SetWatching();
                if (!Due(now))
                    continue;
            }
            // A camera's frames never fall exactly on the asked times: half a frame of slack keeps the rate.
            next = std::max(next + every, now + every / 2);
            Look(picture);
        }
        return true;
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
        last = picture;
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

std::vector<std::uint8_t> Watcher::Part(Mathematics::Vector2 corner, Mathematics::Vector2 part, std::uint32_t side) const
{
    std::lock_guard guard(m_Implementation->lock);
    const Image::Image8& picture = m_Implementation->last;
    const double left = static_cast<double>(corner.x) * picture.Width, top = static_cast<double>(corner.y) * picture.Height;
    const double across = static_cast<double>(part.x) * picture.Width, down = static_cast<double>(part.y) * picture.Height;
    if (!picture.Valid || side == 0 || !(across >= 1.0) || !(down >= 1.0) || !(left >= -0.5) || !(top >= -0.5) ||
        !(left + across <= picture.Width + 0.5) || !(top + down <= picture.Height + 0.5))
        return {};
    // Each pixel is the mean of those it covers.
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(side) * side * 3u);
    const auto edge = [](double from, double length, std::uint32_t index, std::uint32_t count, std::uint32_t limit)
    { return std::min(static_cast<std::uint32_t>(std::max(0.0, from + length * index / count)), limit); };
    for (std::uint32_t row = 0; row < side; ++row)
    {
        const std::uint32_t y0 = edge(top, down, row, side, picture.Height - 1);
        const std::uint32_t y1 = std::max(y0 + 1, edge(top, down, row + 1, side, picture.Height));
        for (std::uint32_t column = 0; column < side; ++column)
        {
            const std::uint32_t x0 = edge(left, across, column, side, picture.Width - 1);
            const std::uint32_t x1 = std::max(x0 + 1, edge(left, across, column + 1, side, picture.Width));
            std::uint64_t red = 0, green = 0, blue = 0;
            for (std::uint32_t y = y0; y < y1; ++y)
                for (std::uint32_t x = x0; x < x1; ++x)
                {
                    const std::uint8_t* from = picture.Pixels.data() + (static_cast<std::size_t>(y) * picture.Width + x) * 3u;
                    red += from[0];
                    green += from[1];
                    blue += from[2];
                }
            const std::uint64_t count = static_cast<std::uint64_t>(y1 - y0) * (x1 - x0);
            std::uint8_t* to = pixels.data() + (static_cast<std::size_t>(row) * side + column) * 3u;
            to[0] = static_cast<std::uint8_t>(red / count);
            to[1] = static_cast<std::uint8_t>(green / count);
            to[2] = static_cast<std::uint8_t>(blue / count);
        }
    }
    return pixels;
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
