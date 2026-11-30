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

} // namespace GameEngine::Platform::Script
