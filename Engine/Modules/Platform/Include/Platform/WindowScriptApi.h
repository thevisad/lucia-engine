#pragma once

// The game's window, for scripts: where it is and how big, moving and resizing it, and the part of its screen that
// windows may use. Script markers describe the entry points for binding generation. Implementations live in Engine,
// where the running application knows its window.

#include <cstdint>

namespace GameEngine::Platform::Script
{

/// A rectangle on the desktop, in screen coordinates (the operating system's points: on a display scaled to 200 % a
/// point is two pixels). x and y are the top-left corner; on a desktop of several displays they may be negative.
// @ge-script
struct WindowRect
{
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
};

/// The game window's place and size: its top-left corner and its client area, without the title bar and borders.
/// All zero when the game has no window of its own: a headless run, or play in the editor.
// @ge-script
WindowRect GetWindowRect();

/// Moves and resizes the game window in one call, so the corner stays where it is told while the size changes (a
/// desktop companion grows into a game table and back, its corner anchored). Width and height are the client area's,
/// and the operating system may hold the window to its own limits. Does nothing when the game has no window of its own,
/// or for a width or height that is not positive.
// @ge-script
void SetWindowRect(std::int32_t x, std::int32_t y, std::int32_t width, std::int32_t height);

/// The work area of the display the game window is on: the desktop that windows may cover, without task bars, docks
/// and panels. Keep a window that grows inside it. All zero when the game has no window of its own.
// @ge-script
WindowRect GetWorkArea();

/// A point on the desktop, in screen coordinates.
// @ge-script
struct WindowPoint
{
    std::int32_t x = 0;
    std::int32_t y = 0;
};

/// Where the pointer is on the desktop, over the game window or not. In a Wayland session it is known only while it is
/// over a window of an X11 application, the game's own included; elsewhere it stays where it was last. Zero in a
/// headless run.
// @ge-script
WindowPoint GetPointerPosition();

/// How many displays the desktop has; 0 when the game has no window of its own.
// @ge-script
std::int32_t GetDisplayCount();

/// A display's work area by its index, 0 to GetDisplayCount() - 1; all zero for another index.
// @ge-script
WindowRect GetDisplayWorkArea(std::int32_t index);

/// Reads where the windows of other applications are now, and returns how many there are; GetDesktopWindow then gives
/// each. Not minimized ones, docks or menus, and none of the game's own. In a Wayland session only those of X11
/// applications are known; 0 when the game has no window of its own. It asks the system at each call: a few times a
/// second is plenty.
// @ge-script
std::int32_t RefreshDesktopWindows();

/// A window of another application as RefreshDesktopWindows last read it, 0 the top one; all zero for an index out of
/// range.
// @ge-script
WindowRect GetDesktopWindow(std::int32_t index);

} // namespace GameEngine::Platform::Script
