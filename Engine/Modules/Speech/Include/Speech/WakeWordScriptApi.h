#pragma once

// The WakeWord script API: a word the player's own computer listens for, such as a character's name
// (docs/scripting/wake-word.mdx). Every marked declaration is generated into the C# binding (WakeWord); a native script
// calls the same functions. A wake word loads, and listens, on its own worker thread: every call here returns at once, and
// may be made from any thread. The bodies are in this module (Source/WakeWordScriptApi.cpp), over the WakeWord class
// (Speech/WakeWord.h).

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace GameEngine::Speech::Script
{

/// Where a wake word is: loading on its worker, listening, or failed (WakeWordError says why).
// @ge-script
enum class WakeWordState : std::int32_t
{
    Loading = 0,
    Ready = 1,
    Failed = -1,
};

/// A time the word was heard: the sample at which it was heard, counted in the audio given to the wake word since it
/// opened, and how sure its model is, from its threshold to 1.
// @ge-script
struct WakeWordHeard
{
    std::uint64_t sample = 0;
    float score = 0.0f;
};

/// Starts loading the wake word whose description is the wake_word.json at `partPath` (its models, with their sizes,
/// beside it), and returns its id at once. Returns 0 when the file does not exist.
// @ge-script @ge-any-thread
std::uint64_t OpenWakeWord(std::string_view partPath);

/// Where the wake word is; Failed for an id that is not open.
// @ge-script @ge-any-thread
WakeWordState GetWakeWordState(std::uint64_t wakeWord);

/// Why the wake word failed, or empty.
// @ge-script @ge-any-thread
std::string WakeWordError(std::uint64_t wakeWord);

/// The wake word, as JSON: {"id", "words", "threshold", "listened_seconds", "work_seconds"}. Work over listened is the
/// share of one processor core that listening takes.
// @ge-script @ge-any-thread
std::string WakeWordInfo(std::uint64_t wakeWord);

/// Gives the wake word the next audio to listen to (16 kHz mono, 16-bit; copied). Audio is listened to in order and
/// dropped as it is: the models hold the last two seconds of what they make of it, and nothing else is kept. Audio given
/// while the wake word loads, and audio more than four seconds behind, is dropped unheard.
// @ge-script @ge-any-thread
void ListenForWakeWord(std::uint64_t wakeWord, std::span<const std::int16_t> samples);

/// Forgets what the wake word heard: the next audio is taken to come after silence. Call it where the audio given to it
/// has a gap.
// @ge-script @ge-any-thread
void ResetWakeWord(std::uint64_t wakeWord);

/// The times the word was heard from the one at `from` on, oldest first. Returns how many there are from there so far.
// @ge-script @ge-any-thread
std::int32_t ReadWakeWordHeard(std::uint64_t wakeWord, std::int32_t from, std::span<WakeWordHeard> heard);

/// Closes the wake word: its memory is freed once its worker stops.
// @ge-script @ge-any-thread
void CloseWakeWord(std::uint64_t wakeWord);

/// Closes every wake word there is, with its thread: the engine's own, as it shuts down (no library is torn down under
/// them).
void CloseWakeWords();

} // namespace GameEngine::Speech::Script
