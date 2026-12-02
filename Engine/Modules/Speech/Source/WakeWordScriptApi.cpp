#include "Speech/WakeWordScriptApi.h"

#include "Speech/WakeWord.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace GameEngine::Speech::Script
{

namespace
{

// The open wake words by id. Calls come from any thread.
struct Registry
{
    std::mutex lock;
    std::uint64_t next = 1;
    std::unordered_map<std::uint64_t, std::shared_ptr<WakeWord>> wakeWords;

    std::shared_ptr<WakeWord> Find(std::uint64_t id)
    {
        std::lock_guard guard(lock);
        const auto at = wakeWords.find(id);
        return at != wakeWords.end() ? at->second : nullptr;
    }
};

Registry& Open()
{
    static Registry registry;
    return registry;
}

} // namespace

std::uint64_t OpenWakeWord(std::string_view partPath)
{
    std::error_code ec;
    if (partPath.empty() || !std::filesystem::is_regular_file(std::filesystem::path(partPath), ec))
        return 0;
    std::shared_ptr<WakeWord> wakeWord = WakeWord::Open(std::string(partPath));
    Registry& registry = Open();
    std::lock_guard guard(registry.lock);
    const std::uint64_t id = registry.next++;
    registry.wakeWords.emplace(id, std::move(wakeWord));
    return id;
}

WakeWordState GetWakeWordState(std::uint64_t wakeWord)
{
    const std::shared_ptr<WakeWord> found = Open().Find(wakeWord);
    return found ? found->State() : WakeWordState::Failed;
}

std::string WakeWordError(std::uint64_t wakeWord)
{
    const std::shared_ptr<WakeWord> found = Open().Find(wakeWord);
    return found ? found->Error() : std::string("no such wake word");
}

std::string WakeWordInfo(std::uint64_t wakeWord)
{
    const std::shared_ptr<WakeWord> found = Open().Find(wakeWord);
    return found ? found->Info() : std::string();
}

void ListenForWakeWord(std::uint64_t wakeWord, std::span<const std::int16_t> samples)
{
    if (const std::shared_ptr<WakeWord> found = Open().Find(wakeWord))
        found->Listen(samples);
}

void ResetWakeWord(std::uint64_t wakeWord)
{
    if (const std::shared_ptr<WakeWord> found = Open().Find(wakeWord))
        found->Reset();
}

std::int32_t ReadWakeWordHeard(std::uint64_t wakeWord, std::int32_t from, std::span<WakeWordHeard> heard)
{
    const std::shared_ptr<WakeWord> found = Open().Find(wakeWord);
    return found ? found->ReadHeard(from, heard) : 0;
}

void CloseWakeWord(std::uint64_t wakeWord)
{
    std::shared_ptr<WakeWord> closing;
    {
        Registry& registry = Open();
        std::lock_guard guard(registry.lock);
        const auto at = registry.wakeWords.find(wakeWord);
        if (at == registry.wakeWords.end())
            return;
        closing = std::move(at->second);
        registry.wakeWords.erase(at);
    }
    // The destructor waits for the worker, which may be at a step: outside the lock, so other calls go on.
    closing.reset();
}

void CloseWakeWords()
{
    Registry& registry = Open();
    decltype(registry.wakeWords) closing;
    {
        std::lock_guard guard(registry.lock);
        closing.swap(registry.wakeWords);
    }
}

} // namespace GameEngine::Speech::Script
