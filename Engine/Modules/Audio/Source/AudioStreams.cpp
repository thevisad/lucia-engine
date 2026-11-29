#include "AudioStreams.h"

#include "Logger/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace GameEngine::Audio
{

struct AudioSystem::StreamTable::Voice
{
    // The data source must come first: miniaudio hands the read callbacks this struct as an ma_data_source*.
    ma_data_source_base source{};
    ma_pcm_rb ring{};
    ma_sound sound{};
    ma_uint32 channels = 1;
    ma_uint32 sampleRate = 24000;
    std::atomic<std::uint64_t> played{0};
    std::atomic<bool> clearAsked{false};
    bool sourceInit = false;
    bool ringInit = false;
    bool soundInit = false;

    ~Voice()
    {
        if (soundInit)
            ma_sound_uninit(&sound);
        if (sourceInit)
            ma_data_source_uninit(&source);
        if (ringInit)
            ma_pcm_rb_uninit(&ring);
    }

    // Audio thread: the queued frames, then silence. Never fewer frames than asked, so the sound never ends.
    static ma_result Read(ma_data_source* source, void* out, ma_uint64 frameCount, ma_uint64* framesRead)
    {
        auto* voice = reinterpret_cast<Voice*>(source);
        auto* destination = static_cast<float*>(out);
        if (voice->clearAsked.exchange(false, std::memory_order_acq_rel))
            ma_pcm_rb_seek_read(&voice->ring, ma_pcm_rb_available_read(&voice->ring));
        ma_uint64 done = 0;
        while (done < frameCount)
        {
            ma_uint32 chunk = static_cast<ma_uint32>(std::min<ma_uint64>(frameCount - done, 0x7FFFFFFF));
            void* region = nullptr;
            if (ma_pcm_rb_acquire_read(&voice->ring, &chunk, &region) != MA_SUCCESS || chunk == 0)
                break;
            std::memcpy(destination + done * voice->channels, region, static_cast<std::size_t>(chunk) * voice->channels * sizeof(float));
            ma_pcm_rb_commit_read(&voice->ring, chunk);
            done += chunk;
        }
        voice->played.fetch_add(done, std::memory_order_relaxed);
        if (done < frameCount)
            std::memset(destination + done * voice->channels, 0,
                        static_cast<std::size_t>(frameCount - done) * voice->channels * sizeof(float));
        if (framesRead != nullptr)
            *framesRead = frameCount;
        return MA_SUCCESS;
    }

    static ma_result Seek(ma_data_source*, ma_uint64) { return MA_NOT_IMPLEMENTED; }

    static ma_result Format(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* sampleRate,
                            ma_channel* channelMap, size_t channelMapCapacity)
    {
        auto* voice = reinterpret_cast<Voice*>(source);
        *format = ma_format_f32;
        *channels = voice->channels;
        *sampleRate = voice->sampleRate;
        if (channelMap != nullptr)
            ma_channel_map_init_standard(ma_standard_channel_map_default, channelMap, channelMapCapacity, voice->channels);
        return MA_SUCCESS;
    }

    static ma_result Cursor(ma_data_source* source, ma_uint64* cursor)
    {
        *cursor = reinterpret_cast<Voice*>(source)->played.load(std::memory_order_relaxed);
        return MA_SUCCESS;
    }

    static ma_result Length(ma_data_source*, ma_uint64* length)
    {
        *length = 0;
        return MA_NOT_IMPLEMENTED;
    }

    static constexpr ma_data_source_vtable kVtable = {&Read, &Seek, &Format, &Cursor, &Length, nullptr, 0};
};

AudioSystem::StreamTable::StreamTable(ma_engine* engine) : m_Engine(engine)
{
}

AudioSystem::StreamTable::~StreamTable()
{
    DestroyAll();
}

AudioStreamHandle AudioSystem::StreamTable::Create(const StreamOptions& options, ma_sound_group* bus)
{
    if (m_Engine == nullptr || bus == nullptr)
        return {};
    if (options.sampleRate < 8000 || options.sampleRate > 192000 || (options.channels != 1 && options.channels != 2) ||
        !(options.capacitySeconds >= 0.5f && options.capacitySeconds <= 120.0f) || !std::isfinite(options.volume))
    {
        Logger::Log::Warning("Audio: CreateStream refused: {} Hz, {} channels, {} s (8000..192000 Hz, 1 or 2 channels, 0.5..120 s)",
                             options.sampleRate, options.channels, options.capacitySeconds);
        return {};
    }
    std::size_t index = 0;
    while (index < m_Slots.size() && m_Slots[index].voice)
        ++index;
    if (index == m_Slots.size())
    {
        if (m_Slots.size() >= kMaxStreams)
        {
            Logger::Log::Warning("Audio: CreateStream refused: all {} stream slots are in use", kMaxStreams);
            return {};
        }
        m_Slots.emplace_back();
    }

    auto voice = std::make_unique<Voice>();
    voice->channels = options.channels;
    voice->sampleRate = options.sampleRate;
    const auto capacity = static_cast<ma_uint32>(std::ceil(options.capacitySeconds * static_cast<float>(options.sampleRate)));
    if (ma_pcm_rb_init(ma_format_f32, voice->channels, capacity, nullptr, nullptr, &voice->ring) != MA_SUCCESS)
        return {};
    voice->ringInit = true;
    ma_data_source_config sourceConfig = ma_data_source_config_init();
    sourceConfig.vtable = &Voice::kVtable;
    if (ma_data_source_init(&sourceConfig, &voice->source) != MA_SUCCESS)
        return {};
    voice->sourceInit = true;
    const ma_result made = ma_sound_init_from_data_source(m_Engine, &voice->source, MA_SOUND_FLAG_NO_SPATIALIZATION, bus, &voice->sound);
    if (made != MA_SUCCESS)
    {
        Logger::Log::Warning("Audio: CreateStream: ma_sound_init_from_data_source failed (ma_result={})", static_cast<int>(made));
        return {};
    }
    voice->soundInit = true;
    ma_sound_set_volume(&voice->sound, std::max(0.0f, options.volume));
    ma_sound_start(&voice->sound);

    Slot& slot = m_Slots[index];
    slot.voice = std::move(voice);
    return AudioStreamHandle(index + 1, slot.generation);
}

AudioSystem::StreamTable::Voice* AudioSystem::StreamTable::Find(AudioStreamHandle stream) const
{
    if (!stream.IsValid() || stream.Index() == 0 || stream.Index() > m_Slots.size())
        return nullptr;
    const Slot& slot = m_Slots[stream.Index() - 1];
    return slot.generation == stream.Generation() ? slot.voice.get() : nullptr;
}

template <typename Sample>
std::uint32_t AudioSystem::StreamTable::PushSamples(AudioStreamHandle stream, const Sample* samples, std::uint32_t frames)
{
    Voice* voice = Find(stream);
    if (voice == nullptr || samples == nullptr || frames == 0)
        return 0;
    std::uint32_t written = 0;
    while (written < frames)
    {
        ma_uint32 chunk = frames - written;
        void* region = nullptr;
        if (ma_pcm_rb_acquire_write(&voice->ring, &chunk, &region) != MA_SUCCESS || chunk == 0)
            break;
        auto* destination = static_cast<float*>(region);
        const Sample* from = samples + static_cast<std::size_t>(written) * voice->channels;
        const std::size_t values = static_cast<std::size_t>(chunk) * voice->channels;
        for (std::size_t i = 0; i < values; ++i)
        {
            if constexpr (std::is_same_v<Sample, std::int16_t>)
                destination[i] = static_cast<float>(from[i]) / 32768.0f;
            else
                destination[i] = std::isfinite(from[i]) ? std::clamp(from[i], -1.0f, 1.0f) : 0.0f;
        }
        ma_pcm_rb_commit_write(&voice->ring, chunk);
        written += chunk;
    }
    return written;
}

std::uint32_t AudioSystem::StreamTable::Push(AudioStreamHandle stream, const std::int16_t* samples, std::uint32_t frames)
{
    return PushSamples(stream, samples, frames);
}

std::uint32_t AudioSystem::StreamTable::Push(AudioStreamHandle stream, const float* samples, std::uint32_t frames)
{
    return PushSamples(stream, samples, frames);
}

std::uint64_t AudioSystem::StreamTable::Played(AudioStreamHandle stream) const
{
    const Voice* voice = Find(stream);
    return voice ? voice->played.load(std::memory_order_relaxed) : 0;
}

std::uint32_t AudioSystem::StreamTable::Queued(AudioStreamHandle stream) const
{
    Voice* voice = Find(stream);
    if (voice == nullptr || voice->clearAsked.load(std::memory_order_acquire))
        return 0;
    return ma_pcm_rb_available_read(&voice->ring);
}

std::uint32_t AudioSystem::StreamTable::Channels(AudioStreamHandle stream) const
{
    const Voice* voice = Find(stream);
    return voice ? voice->channels : 0;
}

void AudioSystem::StreamTable::Clear(AudioStreamHandle stream)
{
    if (Voice* voice = Find(stream))
        voice->clearAsked.store(true, std::memory_order_release);
}

void AudioSystem::StreamTable::SetVolume(AudioStreamHandle stream, float linearVolume)
{
    if (Voice* voice = Find(stream); voice != nullptr && std::isfinite(linearVolume))
        ma_sound_set_volume(&voice->sound, std::max(0.0f, linearVolume));
}

void AudioSystem::StreamTable::Destroy(AudioStreamHandle stream)
{
    if (Find(stream) == nullptr)
        return;
    Slot& slot = m_Slots[stream.Index() - 1];
    slot.voice.reset();
    slot.generation = static_cast<std::uint8_t>(slot.generation == 0xFF ? 1 : slot.generation + 1);
}

void AudioSystem::StreamTable::DestroyAll()
{
    for (Slot& slot : m_Slots)
    {
        if (slot.voice)
        {
            slot.voice.reset();
            slot.generation = static_cast<std::uint8_t>(slot.generation == 0xFF ? 1 : slot.generation + 1);
        }
    }
}

std::size_t AudioSystem::StreamTable::Count() const
{
    return static_cast<std::size_t>(std::count_if(m_Slots.begin(), m_Slots.end(), [](const Slot& slot) { return slot.voice != nullptr; }));
}

} // namespace GameEngine::Audio
