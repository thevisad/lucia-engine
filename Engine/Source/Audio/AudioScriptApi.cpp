#include "Audio/AudioScriptApi.h"

#include "Audio/AudioSystem.h"
#include "Core/Engine.h"

#include <algorithm>
#include <limits>

namespace GameEngine::Audio::Script
{

namespace
{

// The engine's audio system, or null when audio is off. The first call joins its start-up.
AudioSystem* System()
{
    AudioSystem* audio = EngineCore::GetInstance().GetAudioSystem();
    return audio != nullptr && audio->IsInitialized() ? audio : nullptr;
}

AudioStreamHandle Handle(std::uint64_t stream)
{
    return AudioStreamHandle(static_cast<Detail::HandleType>(stream));
}

} // namespace

std::uint64_t OpenStream(std::uint32_t sampleRate, std::uint32_t channels)
{
    AudioSystem* audio = System();
    if (audio == nullptr)
        return 0;
    StreamOptions options{};
    options.sampleRate = sampleRate;
    options.channels = channels;
    return audio->CreateStream(options).id;
}

std::int32_t PushStream(std::uint64_t stream, std::span<const std::int16_t> samples)
{
    AudioSystem* audio = System();
    if (audio == nullptr)
        return 0;
    const std::uint32_t channels = audio->GetStreamChannels(Handle(stream));
    if (channels == 0)
        return 0;
    const auto frames = static_cast<std::uint32_t>(std::min<std::size_t>(samples.size() / channels, std::numeric_limits<std::int32_t>::max()));
    return static_cast<std::int32_t>(audio->PushStream(Handle(stream), samples.data(), frames));
}

std::uint64_t StreamPlayedFrames(std::uint64_t stream)
{
    AudioSystem* audio = System();
    return audio ? audio->GetStreamPlayedFrames(Handle(stream)) : 0;
}

std::uint32_t StreamQueuedFrames(std::uint64_t stream)
{
    AudioSystem* audio = System();
    return audio ? audio->GetStreamQueuedFrames(Handle(stream)) : 0;
}

void ClearStream(std::uint64_t stream)
{
    if (AudioSystem* audio = System())
        audio->ClearStream(Handle(stream));
}

void SetStreamVolume(std::uint64_t stream, float volume)
{
    if (AudioSystem* audio = System())
        audio->SetStreamVolume(Handle(stream), volume);
}

void CloseStream(std::uint64_t stream)
{
    if (AudioSystem* audio = System())
        audio->DestroyStream(Handle(stream));
}

float OutputLatencySeconds()
{
    AudioSystem* audio = System();
    return audio ? audio->GetOutputLatencyMs() / 1000.0f : 0.0f;
}

bool OpenMicrophone(std::uint32_t sampleRate, std::uint32_t channels, std::string_view device)
{
    AudioSystem* audio = System();
    if (audio == nullptr)
        return false;
    CaptureOptions options{};
    options.sampleRate = sampleRate;
    options.channels = channels;
    options.device = std::string(device);
    return audio->OpenCapture(options);
}

std::int32_t ReadMicrophone(std::span<std::int16_t> samples)
{
    AudioSystem* audio = System();
    if (audio == nullptr)
        return 0;
    const std::uint32_t channels = audio->GetCaptureChannels();
    if (channels == 0)
        return 0;
    const auto frames = static_cast<std::uint32_t>(std::min<std::size_t>(samples.size() / channels, std::numeric_limits<std::int32_t>::max()));
    return static_cast<std::int32_t>(audio->ReadCapture(samples.data(), frames) * channels);
}

std::uint32_t MicrophoneAvailableFrames()
{
    AudioSystem* audio = System();
    return audio ? audio->GetCaptureAvailableFrames() : 0;
}

std::uint64_t MicrophoneDroppedFrames()
{
    AudioSystem* audio = System();
    return audio ? audio->GetCaptureDroppedFrames() : 0;
}

bool IsMicrophoneOpen()
{
    AudioSystem* audio = System();
    return audio != nullptr && audio->IsCaptureOpen();
}

std::uint64_t OpenCapture(std::uint32_t sampleRate, std::uint32_t channels, std::string_view device)
{
    AudioSystem* audio = System();
    if (audio == nullptr)
        return 0;
    CaptureOptions options{};
    options.sampleRate = sampleRate;
    options.channels = channels;
    options.device = std::string(device);
    return audio->OpenCaptureStream(options);
}

std::uint64_t OpenPlaybackCapture(std::uint32_t sampleRate, std::uint32_t channels)
{
    AudioSystem* audio = System();
    if (audio == nullptr)
        return 0;
    CaptureOptions options{};
    options.sampleRate = sampleRate;
    options.channels = channels;
    options.source = CaptureSource::Playback;
    return audio->OpenCaptureStream(options);
}

std::int32_t ReadCapture(std::uint64_t capture, std::span<std::int16_t> samples)
{
    AudioSystem* audio = System();
    if (audio == nullptr)
        return 0;
    const std::uint32_t channels = audio->GetCaptureStreamChannels(capture);
    if (channels == 0)
        return 0;
    const auto frames = static_cast<std::uint32_t>(std::min<std::size_t>(samples.size() / channels, std::numeric_limits<std::int32_t>::max()));
    return static_cast<std::int32_t>(audio->ReadCaptureStream(capture, samples.data(), frames) * channels);
}

std::uint32_t CaptureAvailableFrames(std::uint64_t capture)
{
    AudioSystem* audio = System();
    return audio ? audio->GetCaptureStreamAvailableFrames(capture) : 0;
}

std::uint64_t CaptureDroppedFrames(std::uint64_t capture)
{
    AudioSystem* audio = System();
    return audio ? audio->GetCaptureStreamDroppedFrames(capture) : 0;
}

void CloseCapture(std::uint64_t capture)
{
    if (AudioSystem* audio = System())
        audio->CloseCaptureStream(capture);
}

void CloseMicrophone()
{
    if (AudioSystem* audio = System())
        audio->CloseCapture();
}

std::string MicrophoneNames()
{
    AudioSystem* audio = System();
    if (audio == nullptr)
        return {};
    std::string names;
    for (const std::string& name : audio->ListCaptureDevices())
    {
        if (!names.empty())
            names += '\n';
        names += name;
    }
    return names;
}

} // namespace GameEngine::Audio::Script
