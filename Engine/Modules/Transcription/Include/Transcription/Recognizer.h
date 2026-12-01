#pragma once

#include "Transcription/TranscriptionScriptApi.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace GameEngine::Transcription
{

/// A whisper.cpp model that writes down one piece of audio after another on a worker thread of its own.
class Recognizer
{
  public:
    static std::shared_ptr<Recognizer> Open(std::string modelPath, bool useGpu);
    ~Recognizer();
    Recognizer(const Recognizer&) = delete;
    Recognizer& operator=(const Recognizer&) = delete;

    Script::RecognizerState State() const;
    std::string Error() const;
    std::string Info() const;

    /// Queues audio under an id of the caller's.
    void Recognize(std::uint64_t transcript, std::span<const std::int16_t> samples, std::string_view language, std::string_view prompt);
    Script::TranscriptState GetTranscriptState(std::uint64_t transcript) const;
    std::string Text(std::uint64_t transcript) const;
    std::string TranscriptError(std::uint64_t transcript) const;
    std::string TranscriptInfo(std::uint64_t transcript) const;
    void Cancel(std::uint64_t transcript);
    void Release(std::uint64_t transcript);

  private:
    Recognizer();
    struct Implementation;
    std::unique_ptr<Implementation> m_Implementation;
};

} // namespace GameEngine::Transcription
