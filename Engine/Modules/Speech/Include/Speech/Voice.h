#pragma once

#include "Speech/SpeechScriptApi.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace GameEngine::Speech
{

/// A voice on this computer, which says one text after another on a worker thread of its own.
class Voice
{
  public:
    static std::shared_ptr<Voice> Open(std::string partPath, Script::SpeechDevice device);
    ~Voice();
    Voice(const Voice&) = delete;
    Voice& operator=(const Voice&) = delete;

    Script::VoiceState State() const;
    std::string Error() const;
    std::string Info() const;
    /// Says what comes next in another language the part names; false for one it does not, or before the voice is ready.
    bool SetLanguage(std::string_view language);
    std::string Pronounce(std::string_view text) const;

    /// Queues a text under an id of the caller's.
    void Say(std::uint64_t speech, std::string_view text, float speed);
    Script::SpeechState GetSpeechState(std::uint64_t speech) const;
    std::string SpeechError(std::uint64_t speech) const;
    std::int32_t SampleCount(std::uint64_t speech) const;
    std::int32_t ReadSamples(std::uint64_t speech, std::int32_t from, std::span<std::int16_t> samples) const;
    std::int32_t ReadSounds(std::uint64_t speech, std::int32_t from, std::span<Script::SpeechSound> sounds) const;
    void Stop(std::uint64_t speech);
    void Release(std::uint64_t speech);

  private:
    Voice();
    struct Implementation;
    std::unique_ptr<Implementation> m_Implementation;
};

} // namespace GameEngine::Speech
