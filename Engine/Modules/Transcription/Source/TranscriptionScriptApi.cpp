#include "Transcription/TranscriptionScriptApi.h"

#include "Transcription/Recognizer.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace GameEngine::Transcription::Script
{

namespace
{

// The open recognizers by id, and which one each transcript belongs to. Calls come from any thread.
struct Registry
{
    std::mutex lock;
    std::uint64_t nextRecognizer = 1;
    std::uint64_t nextTranscript = 1;
    std::unordered_map<std::uint64_t, std::shared_ptr<Recognizer>> recognizers;
    std::unordered_map<std::uint64_t, std::uint64_t> owners;

    std::shared_ptr<Recognizer> Find(std::uint64_t id)
    {
        std::lock_guard guard(lock);
        const auto at = recognizers.find(id);
        return at != recognizers.end() ? at->second : nullptr;
    }

    std::shared_ptr<Recognizer> FindOf(std::uint64_t transcript)
    {
        std::lock_guard guard(lock);
        const auto owner = owners.find(transcript);
        if (owner == owners.end())
            return nullptr;
        const auto at = recognizers.find(owner->second);
        return at != recognizers.end() ? at->second : nullptr;
    }
};

Registry& Open()
{
    static Registry registry;
    return registry;
}

} // namespace

std::uint64_t OpenRecognizer(std::string_view modelPath, bool useGpu)
{
    std::error_code ec;
    if (modelPath.empty() || !std::filesystem::is_regular_file(std::filesystem::path(modelPath), ec))
        return 0;
    std::shared_ptr<Recognizer> recognizer = Recognizer::Open(std::string(modelPath), useGpu);
    Registry& registry = Open();
    std::lock_guard guard(registry.lock);
    const std::uint64_t id = registry.nextRecognizer++;
    registry.recognizers.emplace(id, std::move(recognizer));
    return id;
}

RecognizerState GetRecognizerState(std::uint64_t recognizer)
{
    const std::shared_ptr<Recognizer> found = Open().Find(recognizer);
    return found ? found->State() : RecognizerState::Failed;
}

std::string RecognizerError(std::uint64_t recognizer)
{
    const std::shared_ptr<Recognizer> found = Open().Find(recognizer);
    return found ? found->Error() : std::string("no such recognizer");
}

std::string RecognizerInfo(std::uint64_t recognizer)
{
    const std::shared_ptr<Recognizer> found = Open().Find(recognizer);
    return found ? found->Info() : std::string();
}

std::uint64_t Recognize(std::uint64_t recognizer, std::span<const std::int16_t> samples, std::string_view language, std::string_view prompt)
{
    const std::shared_ptr<Recognizer> found = Open().Find(recognizer);
    if (!found)
        return 0;
    std::uint64_t transcript = 0;
    {
        Registry& registry = Open();
        std::lock_guard guard(registry.lock);
        transcript = registry.nextTranscript++;
        registry.owners.emplace(transcript, recognizer);
    }
    found->Recognize(transcript, samples, language, prompt);
    return transcript;
}

TranscriptState GetTranscriptState(std::uint64_t transcript)
{
    const std::shared_ptr<Recognizer> found = Open().FindOf(transcript);
    return found ? found->GetTranscriptState(transcript) : TranscriptState::Failed;
}

std::string TranscriptText(std::uint64_t transcript)
{
    const std::shared_ptr<Recognizer> found = Open().FindOf(transcript);
    return found ? found->Text(transcript) : std::string();
}

std::string TranscriptError(std::uint64_t transcript)
{
    const std::shared_ptr<Recognizer> found = Open().FindOf(transcript);
    return found ? found->TranscriptError(transcript) : std::string("no such transcript");
}

std::string TranscriptInfo(std::uint64_t transcript)
{
    const std::shared_ptr<Recognizer> found = Open().FindOf(transcript);
    return found ? found->TranscriptInfo(transcript) : std::string();
}

void CancelTranscript(std::uint64_t transcript)
{
    if (const std::shared_ptr<Recognizer> found = Open().FindOf(transcript))
        found->Cancel(transcript);
}

void ReleaseTranscript(std::uint64_t transcript)
{
    if (const std::shared_ptr<Recognizer> found = Open().FindOf(transcript))
        found->Release(transcript);
    Registry& registry = Open();
    std::lock_guard guard(registry.lock);
    registry.owners.erase(transcript);
}

void CloseAll()
{
    Registry& registry = Open();
    decltype(registry.recognizers) closing;
    {
        std::lock_guard guard(registry.lock);
        closing.swap(registry.recognizers);
        registry.owners.clear();
    }
}

void CloseRecognizer(std::uint64_t recognizer)
{
    std::shared_ptr<Recognizer> closing;
    {
        Registry& registry = Open();
        std::lock_guard guard(registry.lock);
        const auto at = registry.recognizers.find(recognizer);
        if (at == registry.recognizers.end())
            return;
        closing = std::move(at->second);
        registry.recognizers.erase(at);
        std::erase_if(registry.owners, [&](const auto& entry) { return entry.second == recognizer; });
    }
    // The destructor waits for the worker, which may be at a transcript: outside the lock, so other calls go on.
    closing.reset();
}

} // namespace GameEngine::Transcription::Script
