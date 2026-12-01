// The Vision script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/Vision.g.cs), on a headless engine: unknown ids, files and sizes are refused, a
// camera that is not there fails and says why, and, with MediaPipe's models, sample pictures show a face with its box,
// place, turn and expression, a gesturing hand on its right side, a body and objects; a sight that is let go forgets,
// a model that is not one says why, and closing a watcher forgets it.
//
// The tests that look at pictures read LUCIA_TEST_VISION: a folder with MediaPipe's face_landmarker.task,
// gesture_recognizer.task, pose_landmarker_lite.task and efficientdet_lite0.tflite, and its test pictures portrait.jpg,
// victory.jpg, thumbs_up.jpg and pointing_up.jpg. They are skipped without it.
#include "AssetCore/GUID.h"
#include "Core/Application.h"
#include "Core/Engine.h"
#include "Image/Decode.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"
#include "scripting/Vision.script.gen.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace GameEngine;
using namespace GameEngine::Vision::Script;
namespace fs = std::filesystem;

namespace
{

const GE_Vision_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_Vision_GetInterface(GE_Vision_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_Vision_Table_v1));
    return *static_cast<const GE_Vision_Table_v1*>(table);
}

using TextCall = GE_Result(GE_CDECL*)(std::uint64_t, char*, std::int32_t, std::int32_t*);

std::string Text(TextCall call, uint64_t id)
{
    std::string text(8192, '\0');
    int32_t length = 0;
    EXPECT_EQ(call(id, text.data(), static_cast<int32_t>(text.size()), &length), GE_Result_Ok);
    EXPECT_LE(length, static_cast<int32_t>(text.size()));
    text.resize(static_cast<std::size_t>(length));
    return text;
}

uint64_t Pictures()
{
    uint64_t id = 0;
    EXPECT_EQ(Table().OpenPictures(&id), GE_Result_Ok);
    EXPECT_NE(id, 0u);
    return id;
}

uint64_t Camera(std::string_view camera)
{
    uint64_t id = 0;
    EXPECT_EQ(Table().OpenCamera(camera.data(), static_cast<int32_t>(camera.size()), 5.0f, &id), GE_Result_Ok);
    return id;
}

WatcherState State(uint64_t watcher)
{
    WatcherState state = WatcherState::Opening;
    EXPECT_EQ(Table().GetWatcherState(watcher, &state), GE_Result_Ok);
    return state;
}

bool ScriptLookFor(uint64_t watcher, Sight sight, std::string_view model)
{
    uint8_t found = 9;
    EXPECT_EQ(Table().LookFor(watcher, sight, model.data(), static_cast<int32_t>(model.size()), 0.0f, &found), GE_Result_Ok);
    return found == 1;
}

bool Show(uint64_t watcher, const std::vector<uint8_t>& pixels, int32_t width, int32_t height)
{
    uint8_t shown = 9;
    EXPECT_EQ(Table().ShowPicture(watcher, pixels.data(), static_cast<int32_t>(pixels.size()), width, height, &shown), GE_Result_Ok);
    return shown == 1;
}

uint64_t Looked(uint64_t watcher)
{
    uint64_t count = 0;
    EXPECT_EQ(Table().PictureCount(watcher, &count), GE_Result_Ok);
    return count;
}

std::vector<Face> Faces(uint64_t watcher)
{
    std::vector<Face> faces(8);
    int32_t count = 0;
    EXPECT_EQ(Table().ReadFaces(watcher, faces.data(), static_cast<int32_t>(faces.size()), &count), GE_Result_Ok);
    faces.resize(static_cast<std::size_t>(count));
    return faces;
}

std::vector<Hand> Hands(uint64_t watcher)
{
    std::vector<Hand> hands(8);
    int32_t count = 0;
    EXPECT_EQ(Table().ReadHands(watcher, hands.data(), static_cast<int32_t>(hands.size()), &count), GE_Result_Ok);
    hands.resize(static_cast<std::size_t>(count));
    return hands;
}

bool WaitUntil(const std::function<bool()>& done, std::chrono::seconds limit = std::chrono::seconds(60))
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!done())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

class VisionScriptApiTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        m_PreviousCwd = fs::current_path();
        m_Root = fs::temp_directory_path() / ("vision-script-" + GUID::Generate().ToString());
        fs::create_directories(m_Root / "Assets");
        ScriptsConfig scripts{};
        scripts.disableClr = true;
        scripts.enableHotReload = false;
        scripts.enableAsyncHotReload = false;
        scripts.enableAutoProjectGeneration = false;
        EngineCore::GetInstance().SetScriptsConfig(scripts);
        ApplicationConfig config{};
        config.Name = "VisionScriptApiTest";
        config.WorkspaceDirectory = m_Root.string();
        config.AssetDirectory = "Assets";
        config.Headless = true;
        ASSERT_TRUE(EngineCore::GetInstance().Initialize(config));
    }

    void TearDown() override
    {
        EngineCore::GetInstance().Shutdown();
        std::error_code ec;
        fs::current_path(m_PreviousCwd, ec);
        fs::remove_all(m_Root, ec);
    }

    fs::path m_PreviousCwd;
    fs::path m_Root;
};

// With the models and pictures of LUCIA_TEST_VISION.
class VisionLooksAtPictures : public VisionScriptApiTest
{
  protected:
    void SetUp() override
    {
        const char* folder = std::getenv("LUCIA_TEST_VISION");
        if (folder == nullptr)
            GTEST_SKIP() << "LUCIA_TEST_VISION is not set";
        m_Folder = folder;
        VisionScriptApiTest::SetUp();
    }

    std::string Model(std::string_view name) const { return (m_Folder / name).string(); }

    // Shows a picture, and waits until it has been looked at.
    void ShowFile(uint64_t watcher, std::string_view name)
    {
        std::ifstream file(m_Folder / name, std::ios::binary);
        const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const Image::Image8 image = Image::Decode8({reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()}, name,
                                                   Image::DecodeChannels::Rgb);
        ASSERT_TRUE(image.Valid) << name;
        const uint64_t before = Looked(watcher);
        ASSERT_TRUE(Show(watcher, image.Pixels, static_cast<int32_t>(image.Width), static_cast<int32_t>(image.Height)));
        ASSERT_TRUE(WaitUntil([&] { return Looked(watcher) > before; })) << name << ": never looked at";
        ASSERT_EQ(Text(Table().WatcherError, watcher), "");
    }

    fs::path m_Folder;
};
} // namespace

TEST_F(VisionScriptApiTest, UnknownWatchersAnswerNothing)
{
    EXPECT_EQ(State(12345), WatcherState::Failed);
    EXPECT_EQ(Text(Table().WatcherError, 12345), "no such watcher");
    EXPECT_EQ(Looked(12345), 0u);
    EXPECT_TRUE(Faces(12345).empty());
    EXPECT_TRUE(Hands(12345).empty());
    EXPECT_EQ(Text(Table().ReadObjects, 12345), "[]");
    EXPECT_FALSE(ScriptLookFor(12345, Sight::Faces, ""));
    EXPECT_FALSE(Show(12345, std::vector<uint8_t>(12), 2, 2));
    EXPECT_EQ(Table().CloseWatcher(12345), GE_Result_Ok);
}

TEST_F(VisionScriptApiTest, ACameraThatIsNotThereFailsAndSaysWhy)
{
    const uint64_t watcher = Camera((m_Root / "no-camera").string());
    ASSERT_NE(watcher, 0u);
    ASSERT_TRUE(WaitUntil([&] { return State(watcher) == WatcherState::Failed; }));
    EXPECT_NE(Text(Table().WatcherError, watcher).find("no-camera"), std::string::npos) << Text(Table().WatcherError, watcher);
    EXPECT_FALSE(Show(watcher, std::vector<uint8_t>(12), 2, 2)) << "a camera's watcher is not shown pictures";
    EXPECT_EQ(Table().CloseWatcher(watcher), GE_Result_Ok);
}

TEST_F(VisionScriptApiTest, PicturesAreCountedAndTheirSizeChecked)
{
    const uint64_t watcher = Pictures();
    ASSERT_TRUE(WaitUntil([&] { return State(watcher) == WatcherState::Watching; }));
    EXPECT_FALSE(Show(watcher, std::vector<uint8_t>(11), 2, 2));
    EXPECT_FALSE(Show(watcher, {}, 0, 0));
    EXPECT_FALSE(Show(watcher, std::vector<uint8_t>(12), -2, -2));
    ASSERT_TRUE(Show(watcher, std::vector<uint8_t>(300 * 3, 255), 20, 15));
    ASSERT_TRUE(WaitUntil([&] { return Looked(watcher) == 1; }));
    float brightness = 0.0f;
    EXPECT_EQ(Table().PictureBrightness(watcher, &brightness), GE_Result_Ok);
    EXPECT_NEAR(brightness, 1.0f, 0.01f);
    Mathematics::Vector2 size;
    EXPECT_EQ(Table().PictureSize(watcher, &size), GE_Result_Ok);
    EXPECT_EQ(size.x, 20.0f);
    EXPECT_EQ(size.y, 15.0f);
    const auto readPart = [&](Mathematics::Vector2 corner, Mathematics::Vector2 partSize, std::vector<uint8_t>& pixels) {
        int32_t bytes = 0;
        EXPECT_EQ(Table().ReadPicture(watcher, &corner, &partSize, 8, pixels.data(), static_cast<int32_t>(pixels.size()), &bytes), GE_Result_Ok);
        return bytes;
    };
    std::vector<uint8_t> part(8 * 8 * 3);
    EXPECT_EQ(readPart({0.25f, 0.0f}, {0.75f, 1.0f}, part), 8 * 8 * 3);
    EXPECT_EQ(part[0], 255);
    EXPECT_EQ(readPart({0.5f, 0.0f}, {0.75f, 1.0f}, part), 0) << "a part outside the picture";
    EXPECT_TRUE(Faces(watcher).empty()) << "nothing is looked for yet";
    EXPECT_FALSE(ScriptLookFor(watcher, Sight::Faces, (m_Root / "missing.task").string()));
    EXPECT_FALSE(ScriptLookFor(watcher, static_cast<Sight>(9), ""));
    EXPECT_EQ(Table().CloseWatcher(watcher), GE_Result_Ok);
    EXPECT_EQ(State(watcher), WatcherState::Failed);
}

TEST_F(VisionScriptApiTest, AModelThatIsNotOneSaysWhy)
{
    const uint64_t watcher = Pictures();
    const fs::path broken = m_Root / "broken.task";
    std::ofstream(broken) << "not a model";
    EXPECT_TRUE(ScriptLookFor(watcher, Sight::Faces, broken.string()));
    ASSERT_TRUE(Show(watcher, std::vector<uint8_t>(300 * 3, 90), 20, 15));
    ASSERT_TRUE(WaitUntil([&] { return Looked(watcher) == 1; }));
    EXPECT_NE(Text(Table().WatcherError, watcher), "");
    EXPECT_EQ(State(watcher), WatcherState::Watching) << "the other sights go on";
    EXPECT_TRUE(ScriptLookFor(watcher, Sight::Faces, ""));
    ASSERT_TRUE(Show(watcher, std::vector<uint8_t>(300 * 3, 90), 20, 15));
    ASSERT_TRUE(WaitUntil([&] { return Looked(watcher) == 2; }));
    EXPECT_EQ(Text(Table().WatcherError, watcher), "");
    EXPECT_EQ(Table().CloseWatcher(watcher), GE_Result_Ok);
}

TEST_F(VisionLooksAtPictures, AFaceHasItsBoxPlaceTurnAndExpression)
{
    const uint64_t watcher = Pictures();
    ASSERT_TRUE(ScriptLookFor(watcher, Sight::Faces, Model("face_landmarker.task")));
    ShowFile(watcher, "portrait.jpg");
    const std::vector<Face> faces = Faces(watcher);
    ASSERT_EQ(faces.size(), 1u);
    EXPECT_NEAR(faces[0].corner.x + faces[0].size.x * 0.5f, 0.5f, 0.1f);
    EXPECT_NEAR(faces[0].corner.y + faces[0].size.y * 0.5f, 0.2f, 0.1f);
    EXPECT_GT(faces[0].position.z, 20.0f) << "centimeters away from the camera";
    EXPECT_LT(std::abs(faces[0].yaw), 0.2f);
    EXPECT_LT(std::abs(faces[0].pitch), 0.2f);
    EXPECT_LT(std::abs(faces[0].roll), 0.2f);

    std::array<float, 478 * 3> points{};
    int32_t count = 0;
    EXPECT_EQ(Table().ReadFacePoints(watcher, 0, points.data(), static_cast<int32_t>(points.size()), &count), GE_Result_Ok);
    EXPECT_EQ(count, 478 * 3);
    std::array<float, 52> weights{};
    EXPECT_EQ(Table().ReadExpression(watcher, 0, weights.data(), static_cast<int32_t>(weights.size()), &count), GE_Result_Ok);
    EXPECT_EQ(count, 52);
    const std::string names = Text(Table().ExpressionNames, watcher);
    EXPECT_NE(names.find("\"mouthSmileLeft\""), std::string::npos) << names;
    EXPECT_GT(weights[44], 0.5f) << "mouthSmileLeft: the portrait smiles";

    // The face of this picture looks to the picture's right.
    ShowFile(watcher, "thumbs_up.jpg");
    ASSERT_EQ(Faces(watcher).size(), 1u);
    EXPECT_GT(Faces(watcher)[0].yaw, 0.2f);

    EXPECT_TRUE(ScriptLookFor(watcher, Sight::Faces, ""));
    ShowFile(watcher, "portrait.jpg");
    EXPECT_TRUE(Faces(watcher).empty()) << "a sight that is let go forgets";
    EXPECT_EQ(Table().CloseWatcher(watcher), GE_Result_Ok);
}

TEST_F(VisionLooksAtPictures, HandsHaveTheirPlaceSideAndGesture)
{
    const uint64_t watcher = Pictures();
    ASSERT_TRUE(ScriptLookFor(watcher, Sight::Hands, Model("gesture_recognizer.task")));
    ShowFile(watcher, "victory.jpg");
    std::vector<Hand> hands = Hands(watcher);
    ASSERT_EQ(hands.size(), 1u);
    EXPECT_EQ(hands[0].gesture, Gesture::Victory);
    EXPECT_TRUE(hands[0].right);
    EXPECT_LT(hands[0].palm.x, 0.45f) << "on the picture's left";
    EXPECT_GT(hands[0].length, 0.05f);
    std::array<float, 21 * 3> points{};
    int32_t count = 0;
    EXPECT_EQ(Table().ReadHandPoints(watcher, 0, points.data(), static_cast<int32_t>(points.size()), &count), GE_Result_Ok);
    EXPECT_EQ(count, 21 * 3);

    ShowFile(watcher, "pointing_up.jpg");
    hands = Hands(watcher);
    ASSERT_EQ(hands.size(), 1u);
    EXPECT_EQ(hands[0].gesture, Gesture::PointingUp);
    EXPECT_FALSE(hands[0].right);
    EXPECT_GT(hands[0].palm.x, 0.55f);

    ShowFile(watcher, "thumbs_up.jpg");
    hands = Hands(watcher);
    ASSERT_EQ(hands.size(), 1u);
    EXPECT_EQ(hands[0].gesture, Gesture::ThumbUp);
    EXPECT_EQ(Table().CloseWatcher(watcher), GE_Result_Ok);
}

TEST_F(VisionLooksAtPictures, BodiesAndObjectsAreSeen)
{
    const uint64_t watcher = Pictures();
    ASSERT_TRUE(ScriptLookFor(watcher, Sight::Bodies, Model("pose_landmarker_lite.task")));
    ASSERT_TRUE(ScriptLookFor(watcher, Sight::Objects, Model("efficientdet_lite0.tflite")));
    ShowFile(watcher, "thumbs_up.jpg");
    std::array<float, 33 * 4> points{};
    int32_t count = 0;
    EXPECT_EQ(Table().ReadBodyPoints(watcher, points.data(), static_cast<int32_t>(points.size()), &count), GE_Result_Ok);
    EXPECT_EQ(count, 33 * 4);
    EXPECT_LT(points[1], points[11 * 4 + 1]) << "the nose is above the shoulder";
    const std::string objects = Text(Table().ReadObjects, watcher);
    EXPECT_NE(objects.find("\"person\""), std::string::npos) << objects;
    EXPECT_EQ(Table().CloseWatcher(watcher), GE_Result_Ok);
}
