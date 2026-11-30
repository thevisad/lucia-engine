// The script API's bodies (Platform/WindowScriptApi.h): the running application says which window is the game's, and
// these move, size and measure that one. A game without a window of its own (headless, play in the editor) reads zeros
// and moves nothing.

#include "Core/Application.h"
#include "Platform/Display.h"
#include "Platform/Window.h"
#include "Platform/WindowScriptApi.h"

namespace GameEngine
{
namespace
{
Platform::Window* GameWindow()
{
    Application* application = Application::Get();
    return application ? application->GetGameWindow() : nullptr;
}
} // namespace

Platform::Script::WindowRect Platform::Script::GetWindowRect()
{
    WindowRect rect{};
    if (Platform::Window* window = GameWindow())
    {
        int x = 0, y = 0, width = 0, height = 0;
        window->GetPosition(x, y);
        window->GetWindowSize(width, height);
        rect = {x, y, width, height};
    }
    return rect;
}

void Platform::Script::SetWindowRect(std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height)
{
    if (width <= 0 || height <= 0)
        return;
    if (Platform::Window* window = GameWindow())
    {
        // Size first: a window manager that keeps a window on screen places it against its new size.
        window->SetWindowSize(width, height);
        window->SetPosition(x, y);
    }
}

Platform::Script::WindowRect Platform::Script::GetWorkArea()
{
    WindowRect rect{};
    if (Platform::Window* window = GameWindow())
    {
        const Platform::MonitorInfo monitor = Platform::GetMonitorInfoForWindow(window->GetGLFWHandle());
        rect = {monitor.workX, monitor.workY, monitor.workWidth, monitor.workHeight};
    }
    return rect;
}

} // namespace GameEngine
