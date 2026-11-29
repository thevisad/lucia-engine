#pragma once

#include "Audio/AudioSystem.h"

#include <miniaudio.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace GameEngine::Audio
{

/**
 * The microphone of an AudioSystem (AudioSystem::OpenCapture): one miniaudio capture device, converted by miniaudio
 * to 16-bit samples at the rate and channel count asked for, written by the audio thread into a single-producer,
 * single-consumer ring that the game thread reads. Frames that do not fit (the game did not read in time) are
 * dropped and counted. It has its own context: miniaudio's null backend under AudioOutput::Silent, which captures
 * silence on the device clock, else the system's.
 */
class AudioSystem::Capture
{
public:
    explicit Capture(AudioOutput output);
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    bool Open(const CaptureOptions& options);
    void Close();
    bool IsOpen() const { return m_DeviceInit; }
    std::uint32_t Read(std::int16_t* samples, std::uint32_t maxFrames);
    std::uint32_t Available() const;
    std::uint32_t Channels() const { return m_DeviceInit ? m_Channels : 0; }
    std::uint64_t Dropped() const { return m_Dropped.load(std::memory_order_relaxed); }
    std::vector<std::string> Devices() const;

private:
    static void DataCallback(ma_device* device, void* output, const void* input, ma_uint32 frameCount);
    bool EnsureContext() const;

    AudioOutput m_Output;
    mutable ma_context m_Context{};
    mutable bool m_ContextInit = false;
    ma_device m_Device{};
    bool m_DeviceInit = false;
    ma_pcm_rb m_Ring{};
    bool m_RingInit = false;
    ma_uint32 m_Channels = 1;
    std::atomic<std::uint64_t> m_Dropped{0};
};

} // namespace GameEngine::Audio
