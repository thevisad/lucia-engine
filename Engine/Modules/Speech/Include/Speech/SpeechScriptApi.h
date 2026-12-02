#pragma once

// The Speech script API: a voice on the player's own computer (docs/scripting/speech.mdx). Every marked declaration is
// generated into the C# binding (Speech); a native script calls the same functions. A voice loads, and speaks, on its own
// worker thread: every call here returns at once, and may be made from any thread. The bodies are in this module
// (Source/SpeechScriptApi.cpp), over the Voice class (Speech/Voice.h).

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace GameEngine::Speech::Script
{

/// Where a voice is: loading on its worker, ready to speak, or failed (VoiceError says why).
// @ge-script
enum class VoiceState : std::int32_t
{
    Loading = 0,
    Ready = 1,
    Failed = -1,
};

/// Where a speech is: waiting behind others, being made, finished, failed (SpeechError says why), or stopped. Done, Failed
/// and Stopped are final.
// @ge-script
enum class SpeechState : std::int32_t
{
    Queued = 0,
    Making = 1,
    Done = 2,
    Failed = -1,
    Stopped = -2,
};

/// What the model runs on: the GPU where there is one it can use and the processor elsewhere, or the processor.
// @ge-script
enum class SpeechDevice : std::int32_t
{
    Automatic = 0,
    Processor = 1,
};

/// One sound of a speech: when it is heard, in seconds from the speech's start, and its phoneme, as a Unicode code point
/// of the International Phonetic Alphabet as Kokoro writes it. A space or a mark is a pause.
// @ge-script
struct SpeechSound
{
    float start = 0.0f;
    float end = 0.0f;
    std::uint32_t phoneme = 0;
};

/// Starts loading the voice whose description is the voice_part.json at `partPath` (its model, style, and lexicons, with
/// their sizes and sha256, beside it), and returns its id at once. Returns 0 when the file does not exist.
// @ge-script @ge-any-thread
std::uint64_t OpenVoice(std::string_view partPath, SpeechDevice device);

/// Where the voice is; Failed for an id that is not open.
// @ge-script @ge-any-thread
VoiceState GetVoiceState(std::uint64_t voice);

/// Why the voice failed, or empty.
// @ge-script @ge-any-thread
std::string VoiceError(std::uint64_t voice);

/// The voice, as JSON: {"id", "sample_rate", "device", "language", "languages"}; the device says what it runs on, and the
/// languages are the codes of those it speaks, such as "en-us", "ja" and "zh", with the one it speaks now. Empty until it
/// is ready.
// @ge-script @ge-any-thread
std::string VoiceInfo(std::uint64_t voice);

/// Makes the voice say the texts queued from now on in another of its languages (a code of VoiceInfo's "languages"), and
/// reads that language's files on its worker. Returns false, and keeps the language it had, for a code the voice does
/// not speak or a voice that is not ready.
// @ge-script @ge-any-thread
bool SetVoiceLanguage(std::uint64_t voice, std::string_view language);

/// How the voice would say a text in its language now, in phonemes; empty until it is ready. The first call in a language
/// waits while the voice reads that language's files.
// @ge-script @ge-any-thread
std::string Pronounce(std::uint64_t voice, std::string_view text);

/// Queues a text to be said and returns the speech's id (0 for a voice that is not open). Its samples come as they are
/// made, the first of them soon: a long text is made in pieces. `speed` is 1 for the voice's own.
// @ge-script @ge-any-thread
std::uint64_t Say(std::uint64_t voice, std::string_view text, float speed);

/// Where the speech is; Failed for an id that is not known.
// @ge-script @ge-any-thread
SpeechState GetSpeechState(std::uint64_t speech);

/// Why the speech failed, or empty.
// @ge-script @ge-any-thread
std::string SpeechError(std::uint64_t speech);

/// How many samples the speech has so far (mono, at the voice's rate).
// @ge-script @ge-any-thread
std::int32_t SpeechSamples(std::uint64_t speech);

/// The speech's samples from the one at `from` on, 16-bit. Returns how many there are from there so far.
// @ge-script @ge-any-thread
std::int32_t ReadSpeech(std::uint64_t speech, std::int32_t from, std::span<std::int16_t> samples);

/// The speech's sounds from the one at `from` on, in order: for a mouth that moves with it. Returns how many there are
/// from there so far. A sound is there before its samples are read.
// @ge-script @ge-any-thread
std::int32_t ReadSounds(std::uint64_t speech, std::int32_t from, std::span<SpeechSound> sounds);

/// Stops a queued or running speech; its samples so far are kept.
// @ge-script @ge-any-thread
void StopSpeech(std::uint64_t speech);

/// Forgets a speech (a running one is stopped first). Speeches are kept until released or their voice closes.
// @ge-script @ge-any-thread
void ReleaseSpeech(std::uint64_t speech);

/// Closes the voice: its speeches are stopped and forgotten, and its memory is freed once its worker stops.
// @ge-script @ge-any-thread
void CloseVoice(std::uint64_t voice);

/// Closes every voice there is, with its thread: the engine's own, as it shuts down (no library is torn down under them).
void CloseAll();

} // namespace GameEngine::Speech::Script
