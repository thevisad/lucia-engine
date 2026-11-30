#pragma once

#include "Audio/AudioSystem.h"

#include <miniaudio.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace GameEngine::Audio
{

/**
 * A capture of an AudioSystem: the microphone (AudioSystem::OpenCapture), or one of its other captures (OpenCaptureStream:
 * another input device, or what this computer plays). One miniaudio capture device, converted by miniaudio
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
    // The device that records what this computer plays, on this backend: the loopback type, or the monitor source;
    // false, with the reason logged, when the backend offers none.
    bool FindPlayback(ma_device_type& type, ma_device_id& chosen, bool& named) const;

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

/**
 * An AudioSystem's other captures (OpenCaptureStream), by id: each its own Capture, so they run beside the microphone
 * and each other. The table is locked for opening, closing and finding; a capture's own ring is single-producer,
 * single-consumer as the microphone's is.
 */
class AudioSystem::CaptureTable
{
public:
    explicit CaptureTable(AudioOutput output) : m_Output(output) {}

    std::uint64_t Open(const CaptureOptions& options)
    {
        auto capture = std::make_unique<Capture>(m_Output);
        if (!capture->Open(options))
            return 0;
        std::lock_guard guard(m_Lock);
        const std::uint64_t id = m_Next++;
        m_Captures.emplace(id, std::move(capture));
        return id;
    }

    void Close(std::uint64_t id)
    {
        std::unique_ptr<Capture> closing;
        {
            std::lock_guard guard(m_Lock);
            auto found = m_Captures.find(id);
            if (found == m_Captures.end())
                return;
            closing = std::move(found->second);
            m_Captures.erase(found);
        }
        // Closed outside the lock: stopping a device waits for its audio thread.
        closing.reset();
    }

    template <typename Fn>
    auto With(std::uint64_t id, Fn&& fn, decltype(fn(std::declval<Capture&>())) otherwise) const
    {
        std::lock_guard guard(m_Lock);
        auto found = m_Captures.find(id);
        return found == m_Captures.end() ? otherwise : fn(*found->second);
    }

    std::size_t Count() const
    {
        std::lock_guard guard(m_Lock);
        return m_Captures.size();
    }

private:
    AudioOutput m_Output;
    mutable std::mutex m_Lock;
    std::unordered_map<std::uint64_t, std::unique_ptr<Capture>> m_Captures;
    std::uint64_t m_Next = 1;
};

} // namespace GameEngine::Audio
