// The Transcription script API where whisper.cpp is not built: it opens no recognizer, and says why.
#include "Transcription/TranscriptionScriptApi.h"

namespace GameEngine::Transcription::Script
{

std::uint64_t OpenRecognizer(std::string_view, bool)
{
    return 0;
}

RecognizerState GetRecognizerState(std::uint64_t)
{
    return RecognizerState::Failed;
}

std::string RecognizerError(std::uint64_t)
{
    return "transcription is not available on this platform";
}

std::string RecognizerInfo(std::uint64_t)
{
    return {};
}

std::uint64_t Recognize(std::uint64_t, std::span<const std::int16_t>, std::string_view, std::string_view)
{
    return 0;
}

TranscriptState GetTranscriptState(std::uint64_t)
{
    return TranscriptState::Failed;
}

std::string TranscriptText(std::uint64_t)
{
    return {};
}

std::string TranscriptError(std::uint64_t)
{
    return "transcription is not available on this platform";
}

std::string TranscriptInfo(std::uint64_t)
{
    return {};
}

void CancelTranscript(std::uint64_t)
{
}

void ReleaseTranscript(std::uint64_t)
{
}

void CloseAll()
{
}

void CloseRecognizer(std::uint64_t)
{
}

} // namespace GameEngine::Transcription::Script
