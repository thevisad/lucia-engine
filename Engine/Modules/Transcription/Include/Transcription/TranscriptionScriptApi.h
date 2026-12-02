#pragma once

// The Transcription script API: speech to text on the player's own computer (docs/scripting/transcription.mdx). Every
// marked declaration is generated into the C# binding (Transcription); a native script calls the same functions. A
// recognizer loads, and works, on its own worker thread: every call here returns at once, and may be made from any thread.
// The bodies are in this module (Source/TranscriptionScriptApi.cpp), over the Recognizer class
// (Transcription/Recognizer.h).

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace GameEngine::Transcription::Script
{

/// Where a recognizer is: loading on its worker, ready, or failed (RecognizerError says why).
// @ge-script
enum class RecognizerState : std::int32_t
{
    Loading = 0,
    Ready = 1,
    Failed = -1,
};

/// Where a transcript is: waiting behind others, being made, done, failed (TranscriptError says why), or cancelled. Done,
/// Failed and Cancelled are final.
// @ge-script
enum class TranscriptState : std::int32_t
{
    Queued = 0,
    Running = 1,
    Done = 2,
    Failed = -1,
    Cancelled = -2,
};

/// Starts loading the whisper.cpp model at `modelPath`, and returns the recognizer's id at once. With `useGpu` it runs on a
/// dedicated GPU where there is one, and on the processor elsewhere. Returns 0 when the file does not exist.
// @ge-script @ge-any-thread
std::uint64_t OpenRecognizer(std::string_view modelPath, bool useGpu);

/// Where the recognizer is; Failed for an id that is not open.
// @ge-script @ge-any-thread
RecognizerState GetRecognizerState(std::uint64_t recognizer);

/// Why the recognizer failed, or empty.
// @ge-script @ge-any-thread
std::string RecognizerError(std::uint64_t recognizer);

/// The recognizer, as JSON: {"device", "multilingual"}; the device says what it runs on, and a model that is not
/// multilingual writes English alone.
// @ge-script @ge-any-thread
std::string RecognizerInfo(std::uint64_t recognizer);

/// Queues audio (16 kHz mono, 16-bit; copied) to be written down, and returns the transcript's id (0 for a recognizer that
/// is not open). `language` is a code such as "en" or "ja"; "auto" to find which language is spoken; or codes apart by
/// commas, such as "en,ja,zh", to find which of them it is (the first when it hears another). A model of English alone
/// writes English whatever the code. `prompt` is text the recognizer leans on, such as names it may hear, or empty.
// @ge-script @ge-any-thread
std::uint64_t Recognize(std::uint64_t recognizer, std::span<const std::int16_t> samples, std::string_view language, std::string_view prompt);

/// Where the transcript is; Failed for an id that is not known.
// @ge-script @ge-any-thread
TranscriptState GetTranscriptState(std::uint64_t transcript);

/// The transcript's text; complete once it is Done.
// @ge-script @ge-any-thread
std::string TranscriptText(std::uint64_t transcript);

/// Why the transcript failed, or empty.
// @ge-script @ge-any-thread
std::string TranscriptError(std::uint64_t transcript);

/// How sure the recognizer is, as JSON: {"no_speech" (0 to 1, how likely that nobody spoke), "confidence" (0 to 1, the mean
/// of its words'), "language" (the code of the language it wrote), "milliseconds"}.
// @ge-script @ge-any-thread
std::string TranscriptInfo(std::uint64_t transcript);

/// Drops a transcript that waits; one that runs ends without its text.
// @ge-script @ge-any-thread
void CancelTranscript(std::uint64_t transcript);

/// Forgets a transcript. Transcripts are kept until released or their recognizer closes.
// @ge-script @ge-any-thread
void ReleaseTranscript(std::uint64_t transcript);

/// Closes the recognizer: its transcripts are forgotten, and its memory is freed once its worker stops.
// @ge-script @ge-any-thread
void CloseRecognizer(std::uint64_t recognizer);

/// Closes every recognizer there is, with its thread: the engine's own, as it shuts down (no library is torn down under them).
void CloseAll();

} // namespace GameEngine::Transcription::Script
