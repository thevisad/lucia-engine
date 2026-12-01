// Window.GetWindowRect, SetWindowRect and GetWorkArea through their generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/Window.g.cs): the game's own window moves and resizes as told and reads back;
// a game without a window of its own (headless, the editor) reads zeros and moves nothing.
#include "Core/Application.h"
#include "Core/Engine.h"
#include "Platform/Window.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"
#include "scripting/Window.script.gen.h"

#include <GLFW/glfw3.h>

#include <gtest/gtest.h>

namespace
{
using GameEngine::Platform::Script::WindowRect;

const GE_Window_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_Window_GetInterface(GE_Window_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_Window_Table_v1));
    return *static_cast<const GE_Window_Table_v1*>(table);
}

WindowRect ScriptWindowRect()
{
    WindowRect rect{-1, -1, -1, -1};
    EXPECT_EQ(Table().GetWindowRect(&rect), GE_Result_Ok);
    return rect;
}

WindowRect ScriptWorkArea()
{
    WindowRect rect{-1, -1, -1, -1};
    EXPECT_EQ(Table().GetWorkArea(&rect), GE_Result_Ok);
    return rect;
}

bool IsZero(const WindowRect& rect) { return rect.x == 0 && rect.y == 0 && rect.width == 0 && rect.height == 0; }

// An application that hands its scripts the window the test made, as the Player hands its own.
class WindowedApplication : public GameEngine::Application
{
public:
    using GameEngine::Application::Application;

    GameEngine::Platform::Window* Window = nullptr;
    GameEngine::Platform::Window* GetGameWindow() const override { return Window; }

protected:
    void Update(GameEngine::float64) override {}
    void Render() override {}
};

class WindowScriptApi : public ::testing::Test
{
protected:
    void SetUp() override
    {
        GameEngine::ScriptsConfig scriptsConfig{};
        scriptsConfig.disableClr = true;
        scriptsConfig.enableHotReload = false;
        scriptsConfig.enableAsyncHotReload = false;
        scriptsConfig.enableAutoProjectGeneration = false;
        GameEngine::EngineCore::GetInstance().SetScriptsConfig(scriptsConfig);
    }

    static GameEngine::ApplicationConfig Config()
    {
        GameEngine::ApplicationConfig config{};
        config.Name = "WindowScriptApiTests";
        config.Headless = true;
        return config;
    }

    // Lets the window system apply a move or resize before it is read back.
    static void Settle()
    {
        for (int i = 0; i < 20; ++i)
            glfwPollEvents();
    }
};

} // namespace

TEST_F(WindowScriptApi, WithoutAnApplicationNothingIsReadOrMoved)
{
    ASSERT_EQ(GameEngine::Application::Get(), nullptr);
    EXPECT_TRUE(IsZero(ScriptWindowRect()));
    EXPECT_TRUE(IsZero(ScriptWorkArea()));
    EXPECT_EQ(Table().SetWindowRect(10, 10, 300, 200), GE_Result_Ok);
}

TEST_F(WindowScriptApi, AGameWithoutAWindowOfItsOwnReadsZerosAndMovesNothing)
{
    WindowedApplication application(Config());
    ASSERT_EQ(GameEngine::Application::Get(), &application);
    EXPECT_TRUE(IsZero(ScriptWindowRect()));
    EXPECT_TRUE(IsZero(ScriptWorkArea()));
    EXPECT_EQ(Table().SetWindowRect(10, 10, 300, 200), GE_Result_Ok);
}

TEST_F(WindowScriptApi, TheDesktopIsNotReadWithoutAWindow)
{
    WindowedApplication application(Config());
    std::int32_t count = -1;
    EXPECT_EQ(Table().GetDisplayCount(&count), GE_Result_Ok);
    EXPECT_EQ(count, 0);
    EXPECT_EQ(Table().RefreshDesktopWindows(&count), GE_Result_Ok);
    EXPECT_EQ(count, 0);
    WindowRect rect{1, 1, 1, 1};
    EXPECT_EQ(Table().GetDesktopWindow(0, &rect), GE_Result_Ok);
    EXPECT_TRUE(IsZero(rect));
    EXPECT_EQ(Table().GetDisplayWorkArea(0, &rect), GE_Result_Ok);
    EXPECT_TRUE(IsZero(rect));
}

TEST_F(WindowScriptApi, TheDesktopsDisplaysAndWindowsAreReadByIndex)
{
    if (!GameEngine::Platform::Window::Initialize())
        GTEST_SKIP() << "no window system (run under a display or Xvfb)";
    GameEngine::Platform::Window window;
    GameEngine::Platform::WindowDesc desc;
    desc.Title = "WindowScriptApiTests";
    desc.Width = 320;
    desc.Height = 200;
    ASSERT_TRUE(window.Create(desc));
    WindowedApplication application(Config());
    application.Window = &window;
    Settle();

    std::int32_t displays = 0;
    EXPECT_EQ(Table().GetDisplayCount(&displays), GE_Result_Ok);
    ASSERT_GE(displays, 1);
    WindowRect work{};
    EXPECT_EQ(Table().GetDisplayWorkArea(0, &work), GE_Result_Ok);
    EXPECT_GT(work.width, 0);
    EXPECT_EQ(Table().GetDisplayWorkArea(displays, &work), GE_Result_Ok);
    EXPECT_TRUE(IsZero(work));
    EXPECT_EQ(Table().GetDisplayWorkArea(-1, &work), GE_Result_Ok);
    EXPECT_TRUE(IsZero(work));

    std::int32_t windows = -1;
    EXPECT_EQ(Table().RefreshDesktopWindows(&windows), GE_Result_Ok);
    ASSERT_GE(windows, 0);
    for (std::int32_t i = 0; i < windows; ++i)
    {
        WindowRect rect{};
        EXPECT_EQ(Table().GetDesktopWindow(i, &rect), GE_Result_Ok);
        EXPECT_GT(rect.width, 0);
        EXPECT_GT(rect.height, 0);
    }
    WindowRect past{};
    EXPECT_EQ(Table().GetDesktopWindow(windows, &past), GE_Result_Ok);
    EXPECT_TRUE(IsZero(past));

    window.Destroy();
}

TEST_F(WindowScriptApi, TheGamesWindowMovesAndResizesAsToldAndStaysInItsWorkArea)
{
    if (!GameEngine::Platform::Window::Initialize())
        GTEST_SKIP() << "no window system (run under a display or Xvfb)";
    GameEngine::Platform::Window window;
    GameEngine::Platform::WindowDesc desc;
    desc.Title = "WindowScriptApiTests";
    desc.Width = 320;
    desc.Height = 200;
    ASSERT_TRUE(window.Create(desc));
    WindowedApplication application(Config());
    application.Window = &window;
    Settle();

    const WindowRect start = ScriptWindowRect();
    EXPECT_EQ(start.width, 320);
    EXPECT_EQ(start.height, 200);
    const WindowRect work = ScriptWorkArea();
    ASSERT_GT(work.width, 0);
    ASSERT_GT(work.height, 0);

    // A companion growing into a table: the corner anchored, the size changed, both in one call.
    const int x = work.x + 40;
    const int y = work.y + 30;
    EXPECT_EQ(Table().SetWindowRect(x, y, 640, 360), GE_Result_Ok);
    Settle();
    const WindowRect grown = ScriptWindowRect();
    EXPECT_EQ(grown.width, 640);
    EXPECT_EQ(grown.height, 360);
    EXPECT_EQ(grown.x, x);
    EXPECT_EQ(grown.y, y);
    EXPECT_LE(grown.x + grown.width, work.x + work.width);
    EXPECT_LE(grown.y + grown.height, work.y + work.height);

    // A size that is not positive is ignored, and the window stays as it was.
    EXPECT_EQ(Table().SetWindowRect(0, 0, 0, 100), GE_Result_Ok);
    EXPECT_EQ(Table().SetWindowRect(0, 0, 100, -5), GE_Result_Ok);
    Settle();
    const WindowRect after = ScriptWindowRect();
    EXPECT_EQ(after.width, 640);
    EXPECT_EQ(after.height, 360);
    EXPECT_EQ(after.x, x);

    window.Destroy();
}
