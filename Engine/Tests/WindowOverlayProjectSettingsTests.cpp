// Desktop-overlay window options in game.config: the window block's transparent, decorated,
// floating, mousePassthrough, clickThroughTransparent and x/y, which the Player turns into a
// transparent, borderless, always-on-top window (a desktop companion) that clicks pass through
// wherever it drew nothing.
//
// Fixtures are authored as raw JSON text, never by calling the writer under test: a fixture produced
// by the code being tested cannot disprove it.

#include "Engine/Build/GameConfig.h"

#include "TestTempDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <nlohmann/json.hpp>

using GameEngine::GameConfig;

namespace
{

class WindowOverlayProjectSettingsTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        m_Root = GameEngine::TestUtils::MakeUniqueTempDirectory("ge_window_overlay");
        std::filesystem::create_directories(m_Root);
    }
    void TearDown() override { std::filesystem::remove_all(m_Root); }

    std::filesystem::path GameConfigPath() const { return m_Root / "game.config"; }

    void AuthorGameConfig(const std::string& windowBody) const
    {
        std::ofstream file(GameConfigPath());
        ASSERT_TRUE(file.is_open());
        file << "{\n  \"window\": {\n    \"width\": 640,\n    \"height\": 480" << windowBody << "\n  }\n}\n";
    }

    nlohmann::json ReadWindowBlock() const
    {
        std::ifstream file(GameConfigPath());
        std::stringstream text;
        text << file.rdbuf();
        return nlohmann::json::parse(text.str())["window"];
    }

    std::filesystem::path m_Root;
};

TEST_F(WindowOverlayProjectSettingsTest, AGameThatNeverChoseAnOverlayGetsAnOrdinaryWindow)
{
    AuthorGameConfig("");
    const GameConfig cfg = GameEngine::LoadGameConfig(GameConfigPath());

    EXPECT_FALSE(cfg.windowTransparent);
    EXPECT_TRUE(cfg.windowDecorated);
    EXPECT_FALSE(cfg.windowFloating);
    EXPECT_FALSE(cfg.windowMousePassthrough);
    EXPECT_FALSE(cfg.windowClickThroughTransparent);
    EXPECT_FALSE(cfg.windowX.has_value());
    EXPECT_FALSE(cfg.windowY.has_value());
}

TEST_F(WindowOverlayProjectSettingsTest, EveryOverlayOptionIsRead)
{
    AuthorGameConfig(",\n    \"transparent\": true,\n    \"decorated\": false,\n    \"floating\": true,\n"
                     "    \"mousePassthrough\": true,\n    \"clickThroughTransparent\": true,\n"
                     "    \"x\": 40,\n    \"y\": -60");
    const GameConfig cfg = GameEngine::LoadGameConfig(GameConfigPath());

    EXPECT_TRUE(cfg.windowTransparent);
    EXPECT_FALSE(cfg.windowDecorated);
    EXPECT_TRUE(cfg.windowFloating);
    EXPECT_TRUE(cfg.windowMousePassthrough);
    EXPECT_TRUE(cfg.windowClickThroughTransparent);
    ASSERT_TRUE(cfg.windowX.has_value());
    ASSERT_TRUE(cfg.windowY.has_value());
    EXPECT_EQ(*cfg.windowX, 40);
    EXPECT_EQ(*cfg.windowY, -60); // a monitor left of or above the primary has negative coordinates
}

TEST_F(WindowOverlayProjectSettingsTest, PerformanceSettingsRoundTripAndAreOtherwiseTheEnginesChoice)
{
    AuthorGameConfig("");
    EXPECT_FALSE(GameEngine::LoadGameConfig(GameConfigPath()).jobThreads.has_value());

    GameConfig small{};
    small.jobThreads = 3;
    small.jobSpinMicroseconds = 0;
    small.audioBufferFrames = 1440;
    ASSERT_TRUE(GameEngine::SaveGameConfig(GameConfigPath(), small));
    const GameConfig read = GameEngine::LoadGameConfig(GameConfigPath());
    EXPECT_EQ(read.jobThreads, std::optional<uint32_t>(3));
    EXPECT_EQ(read.jobSpinMicroseconds, std::optional<uint32_t>(0));
    EXPECT_EQ(read.audioBufferFrames, std::optional<uint32_t>(1440));

    small.jobThreads = 0; // no workers at all is not a choice a project makes
    ASSERT_TRUE(GameEngine::SaveGameConfig(GameConfigPath(), small));
    EXPECT_FALSE(GameEngine::LoadGameConfig(GameConfigPath()).jobThreads.has_value());
}

TEST_F(WindowOverlayProjectSettingsTest, APositionNeedsBothCoordinates)
{
    AuthorGameConfig(",\n    \"x\": 40");
    const GameConfig cfg = GameEngine::LoadGameConfig(GameConfigPath());

    EXPECT_FALSE(cfg.windowX.has_value());
    EXPECT_FALSE(cfg.windowY.has_value());
}

TEST_F(WindowOverlayProjectSettingsTest, AnOverlayRoundTripsAndAnOrdinaryWindowWritesNoOverlayKeys)
{
    GameConfig overlay{};
    overlay.windowTransparent = true;
    overlay.windowDecorated = false;
    overlay.windowFloating = true;
    overlay.windowMousePassthrough = true;
    overlay.windowClickThroughTransparent = true;
    overlay.windowX = 12;
    overlay.windowY = 34;
    ASSERT_TRUE(GameEngine::SaveGameConfig(GameConfigPath(), overlay));
    const GameConfig shipped = GameEngine::LoadGameConfig(GameConfigPath());
    EXPECT_TRUE(shipped.windowTransparent);
    EXPECT_FALSE(shipped.windowDecorated);
    EXPECT_TRUE(shipped.windowFloating);
    EXPECT_TRUE(shipped.windowMousePassthrough);
    EXPECT_TRUE(shipped.windowClickThroughTransparent);
    EXPECT_EQ(shipped.windowX, std::optional<int32_t>(12));
    EXPECT_EQ(shipped.windowY, std::optional<int32_t>(34));

    ASSERT_TRUE(GameEngine::SaveGameConfig(GameConfigPath(), GameConfig{}));
    const nlohmann::json window = ReadWindowBlock();
    for (const char* key : {"transparent", "decorated", "floating", "mousePassthrough", "clickThroughTransparent", "x",
                            "y"})
        EXPECT_FALSE(window.contains(key)) << key;
}

} // namespace
