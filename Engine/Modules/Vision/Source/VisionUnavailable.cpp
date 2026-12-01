// The Vision script API where MediaPipe is not built: it opens no watcher, and says why.
#include "Vision/VisionScriptApi.h"

namespace GameEngine::Vision::Script
{

std::string ListCameras()
{
    return "[]";
}

std::uint64_t OpenCamera(std::string_view, float)
{
    return 0;
}

std::uint64_t OpenPictures()
{
    return 0;
}

bool ShowPicture(std::uint64_t, std::span<const std::uint8_t>, std::int32_t, std::int32_t)
{
    return false;
}

bool LookFor(std::uint64_t, Sight, std::string_view, float)
{
    return false;
}

WatcherState GetWatcherState(std::uint64_t)
{
    return WatcherState::Failed;
}

std::string WatcherError(std::uint64_t)
{
    return "vision is not available on this platform";
}

std::uint64_t PictureCount(std::uint64_t)
{
    return 0;
}

Mathematics::Vector2 PictureSize(std::uint64_t)
{
    return Mathematics::Vector2(0.0f, 0.0f);
}

float PictureBrightness(std::uint64_t)
{
    return 0.0f;
}

std::int32_t ReadPicture(std::uint64_t, Mathematics::Vector2, Mathematics::Vector2, std::int32_t, std::span<std::uint8_t>)
{
    return 0;
}

std::int32_t ReadFaces(std::uint64_t, std::span<Face>)
{
    return 0;
}

std::int32_t ReadFacePoints(std::uint64_t, std::int32_t, std::span<float>)
{
    return 0;
}

std::int32_t ReadExpression(std::uint64_t, std::int32_t, std::span<float>)
{
    return 0;
}

std::string ExpressionNames(std::uint64_t)
{
    return {};
}

std::int32_t ReadHands(std::uint64_t, std::span<Hand>)
{
    return 0;
}

std::int32_t ReadHandPoints(std::uint64_t, std::int32_t, std::span<float>)
{
    return 0;
}

std::int32_t ReadBodyPoints(std::uint64_t, std::span<float>)
{
    return 0;
}

std::string ReadObjects(std::uint64_t)
{
    return "[]";
}

void CloseAll()
{
}

void CloseWatcher(std::uint64_t)
{
}

} // namespace GameEngine::Vision::Script
