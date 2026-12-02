#pragma once

#include "Speech/WakeWordScriptApi.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace GameEngine::Speech
{

/// A word this computer listens for, in audio given to it, on a worker thread of its own.
class WakeWord
{
  public:
    static std::shared_ptr<WakeWord> Open(std::string partPath);
    ~WakeWord();
    WakeWord(const WakeWord&) = delete;
    WakeWord& operator=(const WakeWord&) = delete;

    Script::WakeWordState State() const;
    std::string Error() const;
    std::string Info() const;

    void Listen(std::span<const std::int16_t> samples);
    void Reset();
    std::int32_t ReadHeard(std::int32_t from, std::span<Script::WakeWordHeard> heard) const;

  private:
    WakeWord();
    struct Implementation;
    std::unique_ptr<Implementation> m_Implementation;
};

} // namespace GameEngine::Speech
