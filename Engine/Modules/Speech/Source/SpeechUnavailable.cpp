// The Speech script API where its runtime is not built: it opens no voice, and says why.
#include "Speech/SpeechScriptApi.h"

namespace GameEngine::Speech::Script
{

std::uint64_t OpenVoice(std::string_view, SpeechDevice)
{
    return 0;
}

VoiceState GetVoiceState(std::uint64_t)
{
    return VoiceState::Failed;
}

std::string VoiceError(std::uint64_t)
{
    return "speech is not available on this platform";
}

std::string VoiceInfo(std::uint64_t)
{
    return {};
}

bool SetVoiceLanguage(std::uint64_t, std::string_view)
{
    return false;
}

std::string Pronounce(std::uint64_t, std::string_view)
{
    return {};
}

std::uint64_t Say(std::uint64_t, std::string_view, float)
{
    return 0;
}

SpeechState GetSpeechState(std::uint64_t)
{
    return SpeechState::Failed;
}

std::string SpeechError(std::uint64_t)
{
    return "speech is not available on this platform";
}

std::int32_t SpeechSamples(std::uint64_t)
{
    return 0;
}

std::int32_t ReadSpeech(std::uint64_t, std::int32_t, std::span<std::int16_t>)
{
    return 0;
}

std::int32_t ReadSounds(std::uint64_t, std::int32_t, std::span<SpeechSound>)
{
    return 0;
}

void StopSpeech(std::uint64_t)
{
}

void ReleaseSpeech(std::uint64_t)
{
}

void CloseAll()
{
}

void CloseVoice(std::uint64_t)
{
}

} // namespace GameEngine::Speech::Script
