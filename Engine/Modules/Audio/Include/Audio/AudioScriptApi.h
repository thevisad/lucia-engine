#pragma once

// The Audio script API: streamed voices a script feeds with sound as it arrives (speech from a network stream, a
// synthesizer), and the microphone (docs/scripting/streamed-audio-and-microphone.mdx). Every marked declaration is
// generated into the C# binding (Audio); a native script calls the same functions. The bodies are in Engine
// (Engine/Source/Audio/AudioScriptApi.cpp), beside the engine's audio system, which they use (AudioSystem's
// CreateStream and OpenCapture families).

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace GameEngine::Audio::Script
{

/// Opens a streamed voice for 16-bit samples at `sampleRate` (8000..192000 Hz) with `channels` (1 or 2), on the
/// voice-over bus, and returns its id, or 0 when it cannot (no audio, values out of range, all 32 streams in use).
/// It plays what is pushed and plays silence when nothing is queued, so pushing late never ends it. Up to 30 seconds
/// can be queued ahead of playback.
// @ge-script
std::uint64_t OpenStream(std::uint32_t sampleRate, std::uint32_t channels);

/// Queues interleaved 16-bit samples on the stream and returns how many frames (samples per channel) it took: fewer
/// than given when the queue is full, 0 for a closed or unknown stream. Leftover samples that do not make a whole
/// frame are ignored.
// @ge-script
std::int32_t PushStream(std::uint64_t stream, std::span<const std::int16_t> samples);

/// How many frames of the stream have gone into the mix since it opened: the clock to time anything to what is
/// heard by, such as a mouth moving with speech. Add OutputLatencySeconds for the device's own delay. Cleared
/// frames and the silence played while nothing is queued never count.
// @ge-script
std::uint64_t StreamPlayedFrames(std::uint64_t stream);

/// How many frames are queued on the stream and not yet played.
// @ge-script
std::uint32_t StreamQueuedFrames(std::uint64_t stream);

/// Drops everything queued on the stream, for when the listener interrupts. Playback goes on with what comes next.
// @ge-script
void ClearStream(std::uint64_t stream);

/// Sets the stream's volume, linear (1 is as pushed); a negative volume plays silence, and one that is not a number is
/// ignored.
// @ge-script
void SetStreamVolume(std::uint64_t stream, float volume);

/// Closes the stream; what is still queued is not played.
// @ge-script
void CloseStream(std::uint64_t stream);

/// The output device's own buffering delay in seconds: sound goes into the mix this long before it is heard.
// @ge-script
float OutputLatencySeconds();

/// Opens the microphone for 16-bit samples at `sampleRate` (8000..192000 Hz) with `channels` (1 or 2): the input
/// device whose name contains `device`, or the system's default when `device` is empty or matches none. Opening again
/// closes the previous device first. Returns false, with the reason in the log, when no input device opens (none,
/// or the app may not use it) or the values are out of range. Five seconds are kept for ReadMicrophone; what is not
/// read in time is dropped and counted (MicrophoneDroppedFrames).
// @ge-script
bool OpenMicrophone(std::uint32_t sampleRate, std::uint32_t channels, std::string_view device);

/// Copies captured samples into `samples`, interleaved, whole frames only, and returns how many samples it wrote:
/// at most its length, 0 when nothing is waiting or the microphone is closed.
// @ge-script
std::int32_t ReadMicrophone(std::span<std::int16_t> samples);

/// How many frames are waiting to be read.
// @ge-script
std::uint32_t MicrophoneAvailableFrames();

/// How many frames were dropped because they were not read in time, since the microphone opened.
// @ge-script
std::uint64_t MicrophoneDroppedFrames();

/// Whether the microphone is open.
// @ge-script
bool IsMicrophoneOpen();

/// Closes the microphone.
// @ge-script
void CloseMicrophone();

/// The names of the input devices, one per line, the default first; empty when there are none.
// @ge-script
std::string MicrophoneNames();

} // namespace GameEngine::Audio::Script
