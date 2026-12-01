#pragma once

// Native gameplay requests for the application host. Script markers describe
// the entry points for binding generation. Implementations live in Engine.

#include <cstdint>

namespace GameEngine::Platform::Script
{

/// Ends the game after the current frame. A standalone game runs its normal shutdown, scripts'
/// OnDestroy included, and the process exits with exitCode; a later request replaces the code. In
/// the editor, play stops the way the Stop button stops it, change review included; the editor
/// stays open and the code is unused. With no application, or in the editor outside play, the
/// call does nothing.
// @ge-script
void RequestExit(std::int32_t exitCode = 0);

/// Holds the game to at most framesPerSecond frames a second: after each frame the main thread
/// waits out the rest of the frame's time, so a game that has little to move (a desktop companion
/// at rest) spends a fraction of the CPU and GPU, and raises the rate again when it moves. It takes
/// precedence over the GE_FRAME_CAP environment variable; 0, a negative or a non-finite value
/// removes the game's cap, and GE_FRAME_CAP applies again. A fixed frame rate (a recording)
/// ignores it. With no application the call does nothing.
// @ge-script
void SetFrameRateCap(float framesPerSecond);

/// The cap SetFrameRateCap set, or 0 when the game has none (GE_FRAME_CAP is not counted).
// @ge-script
float GetFrameRateCap();

} // namespace GameEngine::Platform::Script
