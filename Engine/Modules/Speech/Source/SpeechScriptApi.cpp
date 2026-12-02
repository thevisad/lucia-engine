#include "Speech/SpeechScriptApi.h"

#include "Speech/Voice.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace GameEngine::Speech::Script
{

namespace
{

// The open voices by id, and which voice each speech belongs to. Calls come from any thread.
struct Registry
{
    std::mutex lock;
    std::uint64_t nextVoice = 1;
    std::uint64_t nextSpeech = 1;
    std::unordered_map<std::uint64_t, std::shared_ptr<Voice>> voices;
    std::unordered_map<std::uint64_t, std::uint64_t> speechVoice;

    std::shared_ptr<Voice> Find(std::uint64_t id)
    {
        std::lock_guard guard(lock);
        const auto at = voices.find(id);
        return at != voices.end() ? at->second : nullptr;
    }

    std::shared_ptr<Voice> FindOf(std::uint64_t speech)
    {
        std::lock_guard guard(lock);
        const auto owner = speechVoice.find(speech);
        if (owner == speechVoice.end())
            return nullptr;
        const auto at = voices.find(owner->second);
        return at != voices.end() ? at->second : nullptr;
    }
};

Registry& Open()
{
    static Registry registry;
    return registry;
}

} // namespace

std::uint64_t OpenVoice(std::string_view partPath, SpeechDevice device)
{
    std::error_code ec;
    if (partPath.empty() || !std::filesystem::is_regular_file(std::filesystem::path(partPath), ec))
        return 0;
    std::shared_ptr<Voice> voice = Voice::Open(std::string(partPath), device);
    Registry& registry = Open();
    std::lock_guard guard(registry.lock);
    const std::uint64_t id = registry.nextVoice++;
    registry.voices.emplace(id, std::move(voice));
    return id;
}

VoiceState GetVoiceState(std::uint64_t voice)
{
    const std::shared_ptr<Voice> found = Open().Find(voice);
    return found ? found->State() : VoiceState::Failed;
}

std::string VoiceError(std::uint64_t voice)
{
    const std::shared_ptr<Voice> found = Open().Find(voice);
    return found ? found->Error() : std::string("no such voice");
}

std::string VoiceInfo(std::uint64_t voice)
{
    const std::shared_ptr<Voice> found = Open().Find(voice);
    return found ? found->Info() : std::string();
}

bool SetVoiceLanguage(std::uint64_t voice, std::string_view language)
{
    const std::shared_ptr<Voice> found = Open().Find(voice);
    return found && found->SetLanguage(language);
}

std::string Pronounce(std::uint64_t voice, std::string_view text)
{
    const std::shared_ptr<Voice> found = Open().Find(voice);
    return found ? found->Pronounce(text) : std::string();
}

std::uint64_t Say(std::uint64_t voice, std::string_view text, float speed)
{
    const std::shared_ptr<Voice> found = Open().Find(voice);
    if (!found)
        return 0;
    std::uint64_t speech = 0;
    {
        Registry& registry = Open();
        std::lock_guard guard(registry.lock);
        speech = registry.nextSpeech++;
        registry.speechVoice.emplace(speech, voice);
    }
    found->Say(speech, text, speed);
    return speech;
}

SpeechState GetSpeechState(std::uint64_t speech)
{
    const std::shared_ptr<Voice> voice = Open().FindOf(speech);
    return voice ? voice->GetSpeechState(speech) : SpeechState::Failed;
}

std::string SpeechError(std::uint64_t speech)
{
    const std::shared_ptr<Voice> voice = Open().FindOf(speech);
    return voice ? voice->SpeechError(speech) : std::string("no such speech");
}

std::int32_t SpeechSamples(std::uint64_t speech)
{
    const std::shared_ptr<Voice> voice = Open().FindOf(speech);
    return voice ? voice->SampleCount(speech) : 0;
}

std::int32_t ReadSpeech(std::uint64_t speech, std::int32_t from, std::span<std::int16_t> samples)
{
    const std::shared_ptr<Voice> voice = Open().FindOf(speech);
    return voice ? voice->ReadSamples(speech, from, samples) : 0;
}

std::int32_t ReadSounds(std::uint64_t speech, std::int32_t from, std::span<SpeechSound> sounds)
{
    const std::shared_ptr<Voice> voice = Open().FindOf(speech);
    return voice ? voice->ReadSounds(speech, from, sounds) : 0;
}

void StopSpeech(std::uint64_t speech)
{
    if (const std::shared_ptr<Voice> voice = Open().FindOf(speech))
        voice->Stop(speech);
}

void ReleaseSpeech(std::uint64_t speech)
{
    if (const std::shared_ptr<Voice> voice = Open().FindOf(speech))
        voice->Release(speech);
    Registry& registry = Open();
    std::lock_guard guard(registry.lock);
    registry.speechVoice.erase(speech);
}

void CloseAll()
{
    Registry& registry = Open();
    decltype(registry.voices) closing;
    {
        std::lock_guard guard(registry.lock);
        closing.swap(registry.voices);
        registry.speechVoice.clear();
    }
}

void CloseVoice(std::uint64_t voice)
{
    std::shared_ptr<Voice> closing;
    {
        Registry& registry = Open();
        std::lock_guard guard(registry.lock);
        const auto at = registry.voices.find(voice);
        if (at == registry.voices.end())
            return;
        closing = std::move(at->second);
        registry.voices.erase(at);
        std::erase_if(registry.speechVoice, [&](const auto& entry) { return entry.second == voice; });
    }
    // The destructor waits for the worker, which may be at a piece: outside the lock, so other voices' calls go on.
    closing.reset();
}

} // namespace GameEngine::Speech::Script
