#include "AudioCapture.h"

#include "Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>

namespace GameEngine::Audio
{

AudioSystem::Capture::Capture(AudioOutput output) : m_Output(output)
{
}

AudioSystem::Capture::~Capture()
{
    Close();
    if (m_ContextInit)
        ma_context_uninit(&m_Context);
}

bool AudioSystem::Capture::EnsureContext() const
{
    if (m_ContextInit)
        return true;
    const ma_backend nullBackend = ma_backend_null;
    const ma_result made = m_Output == AudioOutput::Silent ? ma_context_init(&nullBackend, 1, nullptr, &m_Context)
                                                           : ma_context_init(nullptr, 0, nullptr, &m_Context);
    if (made != MA_SUCCESS)
    {
        Logger::Log::Warning("Audio: capture: ma_context_init failed (ma_result={} '{}')", static_cast<int>(made),
                             ma_result_description(made));
        return false;
    }
    m_ContextInit = true;
    return true;
}

bool AudioSystem::Capture::Open(const CaptureOptions& options)
{
    Close();
    if (options.sampleRate < 8000 || options.sampleRate > 192000 || (options.channels != 1 && options.channels != 2) ||
        !(options.bufferSeconds >= 0.5f && options.bufferSeconds <= 60.0f))
    {
        Logger::Log::Warning("Audio: OpenCapture refused: {} Hz, {} channels, {} s (8000..192000 Hz, 1 or 2 channels, 0.5..60 s)",
                             options.sampleRate, options.channels, options.bufferSeconds);
        return false;
    }
    if (!EnsureContext())
        return false;

    // A named device: the first capture device whose name contains the text, else the default with a warning.
    ma_device_id chosen{};
    bool named = false;
    ma_device_type type = ma_device_type_capture;
    if (options.source == CaptureSource::Playback && !FindPlayback(type, chosen, named))
        return false;
    if (options.source == CaptureSource::Input && !options.device.empty())
    {
        ma_device_info* playback = nullptr;
        ma_device_info* capture = nullptr;
        ma_uint32 playbackCount = 0, captureCount = 0;
        if (ma_context_get_devices(&m_Context, &playback, &playbackCount, &capture, &captureCount) == MA_SUCCESS)
        {
            for (ma_uint32 i = 0; i < captureCount && !named; ++i)
            {
                if (std::string_view(capture[i].name).find(options.device) != std::string_view::npos)
                {
                    chosen = capture[i].id;
                    named = true;
                }
            }
        }
        if (!named)
            Logger::Log::Warning("Audio: capture: no input device named like '{}'; using the default", options.device);
    }

    m_Channels = options.channels;
    const auto capacity = static_cast<ma_uint32>(std::ceil(options.bufferSeconds * static_cast<float>(options.sampleRate)));
    if (ma_pcm_rb_init(ma_format_s16, m_Channels, capacity, nullptr, nullptr, &m_Ring) != MA_SUCCESS)
        return false;
    m_RingInit = true;

    ma_device_config config = ma_device_config_init(type);
    config.capture.format = ma_format_s16;
    config.capture.channels = m_Channels;
    config.capture.pDeviceID = named ? &chosen : nullptr;
    config.sampleRate = options.sampleRate;
    // Reads are at most once a frame, so the device need not wake every 10 ms (miniaudio's default).
    config.periodSizeInMilliseconds = 30;
    config.dataCallback = &Capture::DataCallback;
    config.pUserData = this;
    const ma_result made = ma_device_init(&m_Context, &config, &m_Device);
    if (made != MA_SUCCESS)
    {
        Logger::Log::Warning("Audio: capture: no {} opened (backend={}, ma_result={} '{}'); {}",
                             options.source == CaptureSource::Playback ? "capture of what this computer plays" : "input device",
                             ma_get_backend_name(m_Context.backend), static_cast<int>(made), ma_result_description(made),
                             options.source == CaptureSource::Playback ? "does the system offer one?"
                                                                       : "is there a microphone, and may this app use it?");
        ma_pcm_rb_uninit(&m_Ring);
        m_RingInit = false;
        return false;
    }
    m_DeviceInit = true;
    m_Dropped.store(0, std::memory_order_relaxed);
    const ma_result started = ma_device_start(&m_Device);
    if (started != MA_SUCCESS)
    {
        Logger::Log::Warning("Audio: capture: the input device did not start (ma_result={})", static_cast<int>(started));
        Close();
        return false;
    }
    Logger::Log::Info("Audio: capture open: '{}'{} on {}, {} Hz, {} channel(s)", m_Device.capture.name,
                      options.source == CaptureSource::Playback ? " (what this computer plays)" : "",
                      ma_get_backend_name(m_Context.backend), options.sampleRate, m_Channels);
    return true;
}

bool AudioSystem::Capture::FindPlayback(ma_device_type& type, ma_device_id& chosen, bool& named) const
{
    switch (m_Context.backend)
    {
    case ma_backend_wasapi:
        // Windows hands out what the default output plays as a loopback device of its own.
        type = ma_device_type_loopback;
        return true;
    case ma_backend_null:
        // AudioOutput::Silent: the null backend's capture (silence on the device clock), so tests run without hardware.
        return true;
    case ma_backend_pulseaudio:
    {
        // PulseAudio and PipeWire offer each output's sound as a capture source, "Monitor of <output>": the default
        // output's, else the first monitor there is.
        ma_device_info* playback = nullptr;
        ma_device_info* capture = nullptr;
        ma_uint32 playbackCount = 0, captureCount = 0;
        if (ma_context_get_devices(&m_Context, &playback, &playbackCount, &capture, &captureCount) != MA_SUCCESS)
            break;
        std::string wanted;
        for (ma_uint32 i = 0; i < playbackCount; ++i)
            if (playback[i].isDefault)
                wanted = std::string("Monitor of ") + playback[i].name;
        for (int pass = 0; pass < 2 && !named; ++pass)
        {
            for (ma_uint32 i = 0; i < captureCount && !named; ++i)
            {
                const std::string_view name(capture[i].name);
                if (pass == 0 ? (!wanted.empty() && name == wanted) : name.starts_with("Monitor of "))
                {
                    chosen = capture[i].id;
                    named = true;
                }
            }
        }
        if (named)
            return true;
        Logger::Log::Warning("Audio: capture: no monitor source of an output among {} input devices", captureCount);
        return false;
    }
    default:
        break;
    }
    Logger::Log::Warning("Audio: capture: the {} backend offers no capture of what this computer plays",
                         ma_get_backend_name(m_Context.backend));
    return false;
}

void AudioSystem::Capture::Close()
{
    if (m_DeviceInit)
    {
        ma_device_uninit(&m_Device);
        m_DeviceInit = false;
    }
    if (m_RingInit)
    {
        ma_pcm_rb_uninit(&m_Ring);
        m_RingInit = false;
    }
}

void AudioSystem::Capture::DataCallback(ma_device* device, void*, const void* input, ma_uint32 frameCount)
{
    auto* self = static_cast<Capture*>(device->pUserData);
    if (input == nullptr)
        return;
    const auto* from = static_cast<const std::int16_t*>(input);
    ma_uint32 written = 0;
    while (written < frameCount)
    {
        ma_uint32 chunk = frameCount - written;
        void* region = nullptr;
        if (ma_pcm_rb_acquire_write(&self->m_Ring, &chunk, &region) != MA_SUCCESS || chunk == 0)
            break;
        std::memcpy(region, from + static_cast<std::size_t>(written) * self->m_Channels,
                    static_cast<std::size_t>(chunk) * self->m_Channels * sizeof(std::int16_t));
        ma_pcm_rb_commit_write(&self->m_Ring, chunk);
        written += chunk;
    }
    if (written < frameCount)
        self->m_Dropped.fetch_add(frameCount - written, std::memory_order_relaxed);
}

std::uint32_t AudioSystem::Capture::Read(std::int16_t* samples, std::uint32_t maxFrames)
{
    if (!m_RingInit || samples == nullptr || maxFrames == 0)
        return 0;
    std::uint32_t read = 0;
    while (read < maxFrames)
    {
        ma_uint32 chunk = maxFrames - read;
        void* region = nullptr;
        if (ma_pcm_rb_acquire_read(&m_Ring, &chunk, &region) != MA_SUCCESS || chunk == 0)
            break;
        std::memcpy(samples + static_cast<std::size_t>(read) * m_Channels, region,
                    static_cast<std::size_t>(chunk) * m_Channels * sizeof(std::int16_t));
        ma_pcm_rb_commit_read(&m_Ring, chunk);
        read += chunk;
    }
    return read;
}

std::uint32_t AudioSystem::Capture::Available() const
{
    return m_RingInit ? ma_pcm_rb_available_read(const_cast<ma_pcm_rb*>(&m_Ring)) : 0;
}

std::vector<std::string> AudioSystem::Capture::Devices() const
{
    std::vector<std::string> names;
    if (!EnsureContext())
        return names;
    ma_device_info* playback = nullptr;
    ma_device_info* capture = nullptr;
    ma_uint32 playbackCount = 0, captureCount = 0;
    if (ma_context_get_devices(&m_Context, &playback, &playbackCount, &capture, &captureCount) != MA_SUCCESS)
        return names;
    for (ma_uint32 i = 0; i < captureCount; ++i)
    {
        if (capture[i].isDefault)
            names.insert(names.begin(), capture[i].name);
        else
            names.emplace_back(capture[i].name);
    }
    return names;
}

} // namespace GameEngine::Audio
