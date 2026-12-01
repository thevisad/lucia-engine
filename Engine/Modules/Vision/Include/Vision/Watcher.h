#pragma once

#include "Vision/VisionScriptApi.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace GameEngine::Vision
{

/// A face the latest picture shows, with its points (x, y, depth of each) and its expression.
struct SeenFace
{
    Script::Face face;
    std::vector<float> points;
    std::vector<float> expression;
};

/// A hand the latest picture shows, with its points (x, y, depth of each).
struct SeenHand
{
    Script::Hand hand;
    std::vector<float> points;
};

/// An object the latest picture shows; the box is in fractions of the picture.
struct SeenObject
{
    std::string name;
    float score = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

/// What the watcher's sights saw last.
struct Seen
{
    std::vector<SeenFace> faces;
    std::vector<SeenHand> hands;
    std::vector<float> body;
    std::vector<SeenObject> objects;
    std::vector<std::string> expressionNames;
};

/// Looks at a camera's pictures, or at pictures it is shown, on a worker thread of its own.
class Watcher
{
  public:
    /// A watcher of the camera with the id (empty: the first), looking at up to picturesPerSecond pictures a second.
    static std::shared_ptr<Watcher> OpenCamera(std::string camera, float picturesPerSecond);
    /// A watcher of pictures it is shown.
    static std::shared_ptr<Watcher> OpenPictures();

    ~Watcher();
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;

    bool ShowPicture(std::span<const std::uint8_t> pixels, std::int32_t width, std::int32_t height);
    void LookFor(Script::Sight sight, std::string modelPath, float everySeconds);

    Script::WatcherState State() const;
    std::string Error() const;
    std::uint64_t PictureCount() const;
    Mathematics::Vector2 PictureSize() const;
    float Brightness() const;
    /// A part of the latest picture, in fractions of it, as side by side pixels of red, green and blue; empty when there is none.
    std::vector<std::uint8_t> Part(Mathematics::Vector2 corner, Mathematics::Vector2 size, std::uint32_t side) const;
    /// What the latest picture shows.
    std::shared_ptr<const Seen> Latest() const;

  private:
    Watcher();
    struct Implementation;
    std::unique_ptr<Implementation> m_Implementation;
};

} // namespace GameEngine::Vision
