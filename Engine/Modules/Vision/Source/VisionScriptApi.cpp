#include "Vision/VisionScriptApi.h"

#include "CameraCapture.h"
#include "Vision/Watcher.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace GameEngine::Vision::Script
{

namespace
{

// The open watchers by id. Calls come from any thread.
struct Registry
{
    std::mutex lock;
    std::uint64_t next = 1;
    std::unordered_map<std::uint64_t, std::shared_ptr<Watcher>> watchers;

    std::uint64_t Add(std::shared_ptr<Watcher> watcher)
    {
        std::lock_guard guard(lock);
        const std::uint64_t id = next++;
        watchers.emplace(id, std::move(watcher));
        return id;
    }

    std::shared_ptr<Watcher> Find(std::uint64_t id)
    {
        std::lock_guard guard(lock);
        const auto at = watchers.find(id);
        return at != watchers.end() ? at->second : nullptr;
    }
};

Registry& Open()
{
    static Registry registry;
    return registry;
}

std::shared_ptr<const Seen> SeenBy(std::uint64_t watcher)
{
    const std::shared_ptr<Watcher> found = Open().Find(watcher);
    return found ? found->Latest() : nullptr;
}

std::int32_t Copy(const std::vector<float>& from, std::span<float> to)
{
    std::copy_n(from.begin(), std::min(from.size(), to.size()), to.begin());
    return static_cast<std::int32_t>(from.size());
}

} // namespace

std::string ListCameras()
{
    nlohmann::json list = nlohmann::json::array();
    for (const CameraInfo& camera : Vision::ListCameras())
        list.push_back({{"id", camera.id}, {"name", camera.name}});
    return list.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::uint64_t OpenCamera(std::string_view camera, float picturesPerSecond)
{
    return Open().Add(Watcher::OpenCamera(std::string(camera), std::isfinite(picturesPerSecond) ? picturesPerSecond : 0.0f));
}

std::uint64_t OpenPictures()
{
    return Open().Add(Watcher::OpenPictures());
}

bool ShowPicture(std::uint64_t watcher, std::span<const std::uint8_t> pixels, std::int32_t width, std::int32_t height)
{
    const std::shared_ptr<Watcher> found = Open().Find(watcher);
    return found && found->ShowPicture(pixels, width, height);
}

bool LookFor(std::uint64_t watcher, Sight sight, std::string_view modelPath, float everySeconds)
{
    const std::shared_ptr<Watcher> found = Open().Find(watcher);
    std::error_code ec;
    if (!found || sight < Sight::Faces || sight > Sight::Objects ||
        (!modelPath.empty() && !std::filesystem::is_regular_file(std::filesystem::path(modelPath), ec)))
        return false;
    found->LookFor(sight, std::string(modelPath), std::isfinite(everySeconds) ? everySeconds : 0.0f);
    return true;
}

WatcherState GetWatcherState(std::uint64_t watcher)
{
    const std::shared_ptr<Watcher> found = Open().Find(watcher);
    return found ? found->State() : WatcherState::Failed;
}

std::string WatcherError(std::uint64_t watcher)
{
    const std::shared_ptr<Watcher> found = Open().Find(watcher);
    return found ? found->Error() : std::string("no such watcher");
}

std::uint64_t PictureCount(std::uint64_t watcher)
{
    const std::shared_ptr<Watcher> found = Open().Find(watcher);
    return found ? found->PictureCount() : 0;
}

Mathematics::Vector2 PictureSize(std::uint64_t watcher)
{
    const std::shared_ptr<Watcher> found = Open().Find(watcher);
    return found ? found->PictureSize() : Mathematics::Vector2(0.0f, 0.0f);
}

float PictureBrightness(std::uint64_t watcher)
{
    const std::shared_ptr<Watcher> found = Open().Find(watcher);
    return found ? found->Brightness() : 0.0f;
}

std::int32_t ReadPicture(std::uint64_t watcher, Mathematics::Vector2 corner, Mathematics::Vector2 size, std::int32_t side,
                         std::span<std::uint8_t> pixels)
{
    constexpr std::int32_t kMostSide = 2048;
    const std::shared_ptr<Watcher> found = Open().Find(watcher);
    if (!found || side <= 0 || side > kMostSide)
        return 0;
    const std::vector<std::uint8_t> part = found->Part(corner, size, static_cast<std::uint32_t>(side));
    std::copy_n(part.begin(), std::min(part.size(), pixels.size()), pixels.begin());
    return static_cast<std::int32_t>(part.size());
}

std::int32_t ReadFaces(std::uint64_t watcher, std::span<Face> faces)
{
    const std::shared_ptr<const Seen> seen = SeenBy(watcher);
    if (!seen)
        return 0;
    for (std::size_t index = 0; index < std::min(faces.size(), seen->faces.size()); ++index)
        faces[index] = seen->faces[index].face;
    return static_cast<std::int32_t>(seen->faces.size());
}

std::int32_t ReadFacePoints(std::uint64_t watcher, std::int32_t face, std::span<float> points)
{
    const std::shared_ptr<const Seen> seen = SeenBy(watcher);
    if (!seen || face < 0 || static_cast<std::size_t>(face) >= seen->faces.size())
        return 0;
    return Copy(seen->faces[static_cast<std::size_t>(face)].points, points);
}

std::int32_t ReadExpression(std::uint64_t watcher, std::int32_t face, std::span<float> weights)
{
    const std::shared_ptr<const Seen> seen = SeenBy(watcher);
    if (!seen || face < 0 || static_cast<std::size_t>(face) >= seen->faces.size())
        return 0;
    return Copy(seen->faces[static_cast<std::size_t>(face)].expression, weights);
}

std::string ExpressionNames(std::uint64_t watcher)
{
    const std::shared_ptr<const Seen> seen = SeenBy(watcher);
    if (!seen || seen->expressionNames.empty())
        return {};
    return nlohmann::json(seen->expressionNames).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::int32_t ReadHands(std::uint64_t watcher, std::span<Hand> hands)
{
    const std::shared_ptr<const Seen> seen = SeenBy(watcher);
    if (!seen)
        return 0;
    for (std::size_t index = 0; index < std::min(hands.size(), seen->hands.size()); ++index)
        hands[index] = seen->hands[index].hand;
    return static_cast<std::int32_t>(seen->hands.size());
}

std::int32_t ReadHandPoints(std::uint64_t watcher, std::int32_t hand, std::span<float> points)
{
    const std::shared_ptr<const Seen> seen = SeenBy(watcher);
    if (!seen || hand < 0 || static_cast<std::size_t>(hand) >= seen->hands.size())
        return 0;
    return Copy(seen->hands[static_cast<std::size_t>(hand)].points, points);
}

std::int32_t ReadBodyPoints(std::uint64_t watcher, std::span<float> points)
{
    const std::shared_ptr<const Seen> seen = SeenBy(watcher);
    return seen ? Copy(seen->body, points) : 0;
}

std::string ReadObjects(std::uint64_t watcher)
{
    const std::shared_ptr<const Seen> seen = SeenBy(watcher);
    nlohmann::json list = nlohmann::json::array();
    if (seen)
        for (const SeenObject& one : seen->objects)
            list.push_back({{"name", one.name}, {"score", one.score}, {"x", one.x}, {"y", one.y}, {"width", one.width}, {"height", one.height}});
    return list.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

void CloseAll()
{
    Registry& registry = Open();
    decltype(registry.watchers) closing;
    {
        std::lock_guard guard(registry.lock);
        closing.swap(registry.watchers);
    }
}

void CloseWatcher(std::uint64_t watcher)
{
    std::shared_ptr<Watcher> closing;
    {
        Registry& registry = Open();
        std::lock_guard guard(registry.lock);
        const auto at = registry.watchers.find(watcher);
        if (at == registry.watchers.end())
            return;
        closing = std::move(at->second);
        registry.watchers.erase(at);
    }
    // The destructor waits for the worker, which may be at a picture or loading a model: outside the lock, so other
    // watchers' calls are not held up.
    closing.reset();
}

} // namespace GameEngine::Vision::Script
