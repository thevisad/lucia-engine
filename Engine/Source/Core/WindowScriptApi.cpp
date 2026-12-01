// The script API's bodies (Platform/WindowScriptApi.h): the running application says which window is the game's, and
// these move, size and measure that one. A game without a window of its own (headless, play in the editor) reads zeros
// and moves nothing.

#include "Core/Application.h"
#include "Platform/DesktopWindows.h"
#include "Platform/Display.h"
#include "Platform/Window.h"
#include "Platform/WindowScriptApi.h"

#include <cstddef>
#include <vector>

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

Platform::Script::WindowPoint Platform::Script::GetPointerPosition()
{
    WindowPoint point{};
    if (GameWindow() != nullptr)
    {
        int x = 0, y = 0;
        Platform::Window::GetCursorScreenPosition(x, y);
        point = {x, y};
    }
    return point;
}

std::int32_t Platform::Script::GetDisplayCount()
{
    return GameWindow() != nullptr ? static_cast<std::int32_t>(Platform::EnumerateMonitors().size()) : 0;
}

Platform::Script::WindowRect Platform::Script::GetDisplayWorkArea(std::int32_t index)
{
    WindowRect rect{};
    if (GameWindow() == nullptr)
        return rect;
    const std::vector<Platform::MonitorInfo> monitors = Platform::EnumerateMonitors();
    if (index >= 0 && static_cast<std::size_t>(index) < monitors.size())
    {
        const Platform::MonitorInfo& monitor = monitors[static_cast<std::size_t>(index)];
        rect = {monitor.workX, monitor.workY, monitor.workWidth, monitor.workHeight};
    }
    return rect;
}

namespace
{
std::vector<Platform::DesktopWindow> s_DesktopWindows;
} // namespace

std::int32_t Platform::Script::RefreshDesktopWindows()
{
    s_DesktopWindows = GameWindow() != nullptr ? Platform::EnumerateDesktopWindows() : std::vector<Platform::DesktopWindow>{};
    return static_cast<std::int32_t>(s_DesktopWindows.size());
}

Platform::Script::WindowRect Platform::Script::GetDesktopWindow(std::int32_t index)
{
    if (index < 0 || static_cast<std::size_t>(index) >= s_DesktopWindows.size())
        return {};
    const Platform::DesktopWindow& window = s_DesktopWindows[static_cast<std::size_t>(index)];
    return {window.x, window.y, window.width, window.height};
}

} // namespace GameEngine
