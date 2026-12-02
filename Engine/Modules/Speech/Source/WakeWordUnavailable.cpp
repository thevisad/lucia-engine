// The WakeWord script API where its runtime is not built: it opens no wake word, and says why.
#include "Speech/WakeWordScriptApi.h"

namespace GameEngine::Speech::Script
{

std::uint64_t OpenWakeWord(std::string_view)
{
    return 0;
}

WakeWordState GetWakeWordState(std::uint64_t)
{
    return WakeWordState::Failed;
}

std::string WakeWordError(std::uint64_t)
{
    return "wake words are not available on this platform";
}

std::string WakeWordInfo(std::uint64_t)
{
    return {};
}

void ListenForWakeWord(std::uint64_t, std::span<const std::int16_t>)
{
}

void ResetWakeWord(std::uint64_t)
{
}

std::int32_t ReadWakeWordHeard(std::uint64_t, std::int32_t, std::span<WakeWordHeard>)
{
    return 0;
}

void CloseWakeWord(std::uint64_t)
{
}

void CloseWakeWords()
{
}

} // namespace GameEngine::Speech::Script
