#pragma once

#include <cstdint>
#include <vector>

namespace GameEngine::Platform
{

/// A window of another application, as the desktop shows it, in screen coordinates.
struct DesktopWindow
{
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

/// The ordinary windows of other applications that are on the desktop now, the top one first: not minimized, not the
/// desktop itself, docks, menus or tooltips, and none of this process's own. Their frames are included, their shadows
/// not. Read from the system at each call. Empty where the system does not tell: a Wayland session shows only the
/// windows of X11 applications; web and phones show none. Main thread.
std::vector<DesktopWindow> EnumerateDesktopWindows();

} // namespace GameEngine::Platform
