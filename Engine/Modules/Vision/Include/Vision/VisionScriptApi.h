#pragma once

// The Vision script API: what a camera, or pictures a game has, show (docs/scripting/vision.mdx). Every marked
// declaration is generated into the C# binding (Vision); a native script calls the same functions. A watcher captures and
// looks on its own worker thread: every call here returns at once, and may be made from any thread. Pictures stay in
// memory and on this computer: nothing is written or sent. The bodies are in this module (Source/VisionScriptApi.cpp),
// over the Watcher class (Vision/Watcher.h).

#include "Mathematics/Vector2.h"
#include "Mathematics/Vector3.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace GameEngine::Vision::Script
{

/// What a watcher can look for in its pictures.
// @ge-script
enum class Sight : std::int32_t
{
    Faces = 0,
    Hands = 1,
    Bodies = 2,
    Objects = 3,
};

/// Where a watcher is: opening its camera, watching, or failed (WatcherError says why).
// @ge-script
enum class WatcherState : std::int32_t
{
    Opening = 0,
    Watching = 1,
    Failed = -1,
};

/// The shape a hand makes.
// @ge-script
enum class Gesture : std::int32_t
{
    None = 0,
    ClosedFist = 1,
    OpenPalm = 2,
    PointingUp = 3,
    ThumbDown = 4,
    ThumbUp = 5,
    Victory = 6,
    ILoveYou = 7,
};

/// A face in a picture. The box (its top-left corner and size) is in fractions of the picture: 0, 0 is the top left,
/// 1, 1 the bottom right. The position is the head's, from the camera, in centimeters: x to the picture's right, y up,
/// z away from the camera. Yaw is positive toward the picture's right, pitch up, roll to the picture's left, in radians;
/// all zero for a face that looks into the camera.
// @ge-script
struct Face
{
    Mathematics::Vector2 corner{0.0f, 0.0f};
    Mathematics::Vector2 size{0.0f, 0.0f};
    Mathematics::Vector3 position{0.0f, 0.0f, 0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
};

/// A hand in a picture: the middle of its palm, in fractions of the picture as in Face, and how long the palm is, in
/// fractions of the picture's height. `right` is the person's own right hand. The score is how sure the gesture is, 0 to 1.
// @ge-script
struct Hand
{
    Mathematics::Vector2 palm{0.0f, 0.0f};
    float length = 0.0f;
    float score = 0.0f;
    Gesture gesture = Gesture::None;
    bool right = false;
};

/// The cameras of this computer, as a JSON array of {"id", "name"}.
// @ge-script @ge-any-thread
std::string ListCameras();

/// Opens a camera and returns its watcher's id at once. `camera` is an id from ListCameras, or empty for the first camera.
/// The watcher looks at up to `picturesPerSecond` pictures a second (0: 10). The camera is open, and its light on, until
/// CloseWatcher.
// @ge-script @ge-any-thread
std::uint64_t OpenCamera(std::string_view camera, float picturesPerSecond);

/// Opens a watcher of pictures the game shows it with ShowPicture.
// @ge-script @ge-any-thread
std::uint64_t OpenPictures();

/// Shows a watcher from OpenPictures a picture: rows of 8-bit red, green and blue from the top left. Copies it, and the
/// watcher looks at the latest. Returns false for another watcher, or for a size that does not fit the bytes.
// @ge-script @ge-any-thread
bool ShowPicture(std::uint64_t watcher, std::span<const std::uint8_t> pixels, std::int32_t width, std::int32_t height);

/// Has the watcher look for `sight` with the MediaPipe task model at `modelPath`, at most every `everySeconds` (0: in
/// every picture). Asked again with the same model it changes only how often; an empty path stops looking for it. A
/// camera's picture that nothing is due for is not read. Returns false for an unknown watcher or a file that is not there.
// @ge-script @ge-any-thread
bool LookFor(std::uint64_t watcher, Sight sight, std::string_view modelPath, float everySeconds);

/// Where the watcher is; Failed for an id that is not open.
// @ge-script @ge-any-thread
WatcherState GetWatcherState(std::uint64_t watcher);

/// Why the watcher failed, or a sight's model could not be used; empty when all is well.
// @ge-script @ge-any-thread
std::string WatcherError(std::uint64_t watcher);

/// How many pictures the watcher has looked at. The answers below are of the latest, and change when this does.
// @ge-script @ge-any-thread
std::uint64_t PictureCount(std::uint64_t watcher);

/// The size of the latest picture in pixels; zero before the first.
// @ge-script @ge-any-thread
Mathematics::Vector2 PictureSize(std::uint64_t watcher);

/// How bright the latest picture is, 0 (black) to 1. A camera that is covered or in the dark sees nothing.
// @ge-script @ge-any-thread
float PictureBrightness(std::uint64_t watcher);

/// A part of the latest picture, for a model that sees: the square from `corner` with the side `size.x` of the picture's
/// width and `size.y` of its height (fractions of the picture, as in Face), as `side` by `side` pixels of 8-bit red, green
/// and blue. Returns how many bytes that is, or 0 before the first picture or for a part outside it.
// @ge-script @ge-any-thread
std::int32_t ReadPicture(std::uint64_t watcher, Mathematics::Vector2 corner, Mathematics::Vector2 size, std::int32_t side,
                         std::span<std::uint8_t> pixels);

/// The faces in the latest picture. Returns how many there are.
// @ge-script @ge-any-thread
std::int32_t ReadFaces(std::uint64_t watcher, std::span<Face> faces);

/// The points of a face (by its index in ReadFaces): x, y and depth of each of MediaPipe's 478. Returns how many floats.
// @ge-script @ge-any-thread
std::int32_t ReadFacePoints(std::uint64_t watcher, std::int32_t face, std::span<float> points);

/// The expression of a face (by its index in ReadFaces): the weights, 0 to 1, of the 52 face shapes ExpressionNames
/// lists, in that order. Returns how many there are.
// @ge-script @ge-any-thread
std::int32_t ReadExpression(std::uint64_t watcher, std::int32_t face, std::span<float> weights);

/// The names of the face shapes ReadExpression weighs, as a JSON array; empty until a face has been seen.
// @ge-script @ge-any-thread
std::string ExpressionNames(std::uint64_t watcher);

/// The hands in the latest picture. Returns how many there are.
// @ge-script @ge-any-thread
std::int32_t ReadHands(std::uint64_t watcher, std::span<Hand> hands);

/// The points of a hand (by its index in ReadHands): x, y and depth of each of MediaPipe's 21. Returns how many floats.
// @ge-script @ge-any-thread
std::int32_t ReadHandPoints(std::uint64_t watcher, std::int32_t hand, std::span<float> points);

/// The points of the body in the latest picture: x, y, depth and visibility (0 to 1) of each of MediaPipe's 33. Returns
/// how many floats; 0 when there is no body.
// @ge-script @ge-any-thread
std::int32_t ReadBodyPoints(std::uint64_t watcher, std::span<float> points);

/// The objects in the latest picture, as a JSON array of {"name", "score", "x", "y", "width", "height"}, boxes in
/// fractions of the picture, the surest first.
// @ge-script @ge-any-thread
std::string ReadObjects(std::uint64_t watcher);

/// Closes the watcher: its camera goes off and what it saw is forgotten.
// @ge-script @ge-any-thread
void CloseWatcher(std::uint64_t watcher);

/// Closes every watcher there is, with its thread: the engine's own, as it shuts down (no library is torn down under them).
void CloseAll();

} // namespace GameEngine::Vision::Script
