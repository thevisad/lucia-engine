#pragma once

#include "Audio/AudioSystem.h"

#include <miniaudio.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace GameEngine::Audio
{

/**
 * The streamed voices of an AudioSystem (AudioSystem::CreateStream). Each is a miniaudio data source over a
 * single-producer, single-consumer ring of f32 frames at the stream's own rate, played as a 2D sound on its bus,
 * so miniaudio resamples it into the mix. The game thread pushes; the audio thread reads, and plays silence when
 * the ring is empty, so a stream never ends on its own. A clear is asked for by the game thread and done by the
 * reader, which keeps the ring single-consumer.
 */
class AudioSystem::StreamTable
{
public:
    static constexpr std::size_t kMaxStreams = 32;

    explicit StreamTable(ma_engine* engine);
    ~StreamTable();
    StreamTable(const StreamTable&) = delete;
    StreamTable& operator=(const StreamTable&) = delete;

    AudioStreamHandle Create(const StreamOptions& options, ma_sound_group* bus);
    std::uint32_t Push(AudioStreamHandle stream, const std::int16_t* samples, std::uint32_t frames);
    std::uint32_t Push(AudioStreamHandle stream, const float* samples, std::uint32_t frames);
    std::uint64_t Played(AudioStreamHandle stream) const;
    std::uint32_t Queued(AudioStreamHandle stream) const;
    std::uint32_t Channels(AudioStreamHandle stream) const;
    void Clear(AudioStreamHandle stream);
    void SetVolume(AudioStreamHandle stream, float linearVolume);
    void Destroy(AudioStreamHandle stream);
    void DestroyAll();
    std::size_t Count() const;

private:
    struct Voice;
    struct Slot
    {
        std::uint8_t generation = 1;
        std::unique_ptr<Voice> voice;
    };

    Voice* Find(AudioStreamHandle stream) const;
    template <typename Sample>
    std::uint32_t PushSamples(AudioStreamHandle stream, const Sample* samples, std::uint32_t frames);

    ma_engine* m_Engine; // not owned
    std::vector<Slot> m_Slots;
};

} // namespace GameEngine::Audio
