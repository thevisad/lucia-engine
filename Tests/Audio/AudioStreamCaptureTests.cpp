// AudioStreamCaptureTests.cpp: streamed voices (sound the game pushes as it arrives) and the microphone.
//
// Harness shape: a REAL AudioSystem on the Silent output (miniaudio's null backend): voices advance and the
// capture device delivers frames on the device clock, and no device opens. Real time has to pass between pushes
// and reads, so each check steps until a condition holds or a generous timeout passes. The mix is observed
// through the output capture tap (SetOutputCaptureCallback), which sees the final mixed PCM.

#include <gtest/gtest.h>

#include "Assets/AssetManager.h"
#include "Audio/AudioSystem.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

using GameEngine::AssetManager;
namespace Audio = GameEngine::Audio;

namespace
{

constexpr std::chrono::seconds kTimeout{5};

bool UpdateUntil(Audio::AudioSystem& audio, const std::function<bool()>& done)
{
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    while (!done())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        audio.Update(0.016f);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

void Wait(Audio::AudioSystem& audio, std::chrono::milliseconds time)
{
    const auto end = std::chrono::steady_clock::now() + time;
    UpdateUntil(audio, [&] { return std::chrono::steady_clock::now() >= end; });
}

std::vector<std::int16_t> Tone(std::uint32_t sampleRate, float seconds, float amplitude = 0.5f)
{
    std::vector<std::int16_t> samples(static_cast<std::size_t>(sampleRate * seconds));
    for (std::size_t i = 0; i < samples.size(); ++i)
        samples[i] = static_cast<std::int16_t>(amplitude * 32767.0f * std::sin(6.2831853f * 440.0f * static_cast<float>(i) / static_cast<float>(sampleRate)));
    return samples;
}

} // namespace

class AudioStreamCaptureTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_Assets = std::make_unique<AssetManager>();
        m_Audio = std::make_unique<Audio::AudioSystem>(*m_Assets);
        Audio::AudioSystemConfig config{};
        config.maxVoices = 32;
        ASSERT_TRUE(m_Audio->Initialize(config));
        m_Audio->SetOutputCaptureCallback(
            [this](const float* samples, std::uint32_t frames, std::uint32_t channels, std::uint32_t)
            {
                float peak = 0.0f;
                bool finite = true;
                for (std::size_t i = 0; i < static_cast<std::size_t>(frames) * channels; ++i)
                {
                    finite = finite && std::isfinite(samples[i]);
                    peak = std::max(peak, std::fabs(samples[i]));
                }
                float seen = m_Peak.load();
                while (peak > seen && !m_Peak.compare_exchange_weak(seen, peak))
                {
                }
                if (!finite)
                    m_NonFinite.store(true);
            });
    }

    void TearDown() override
    {
        m_Audio->SetOutputCaptureCallback(nullptr);
        m_Audio->Shutdown();
        m_Audio.reset();
        m_Assets.reset();
    }

    Audio::AudioStreamHandle Stream(std::uint32_t sampleRate = 24000, float capacitySeconds = 30.0f)
    {
        Audio::StreamOptions options{};
        options.sampleRate = sampleRate;
        options.capacitySeconds = capacitySeconds;
        return m_Audio->CreateStream(options);
    }

    std::unique_ptr<AssetManager> m_Assets;
    std::unique_ptr<Audio::AudioSystem> m_Audio;
    std::atomic<float> m_Peak{0.0f};
    std::atomic<bool> m_NonFinite{false};
};

TEST_F(AudioStreamCaptureTest, AStreamPlaysWhatIsPushedAndCountsOnlyThat)
{
    const Audio::AudioStreamHandle stream = Stream();
    ASSERT_TRUE(stream.IsValid());
    const std::vector<std::int16_t> tone = Tone(24000, 0.4f);
    ASSERT_EQ(m_Audio->PushStream(stream, tone.data(), static_cast<std::uint32_t>(tone.size())), tone.size());

    ASSERT_TRUE(UpdateUntil(*m_Audio, [&] { return m_Audio->GetStreamPlayedFrames(stream) >= tone.size(); }))
        << "played " << m_Audio->GetStreamPlayedFrames(stream) << " of " << tone.size();
    EXPECT_EQ(m_Audio->GetStreamQueuedFrames(stream), 0u);
    EXPECT_GT(m_Peak.load(), 0.2f) << "the tone reached the mix";

    // Nothing more queued: the stream keeps running on silence, and silence is not counted.
    Wait(*m_Audio, std::chrono::milliseconds(300));
    EXPECT_EQ(m_Audio->GetStreamPlayedFrames(stream), tone.size());
    EXPECT_EQ(m_Audio->GetStreamCount(), 1u);

    // Pushing late just plays on.
    ASSERT_EQ(m_Audio->PushStream(stream, tone.data(), 2400), 2400u);
    EXPECT_TRUE(UpdateUntil(*m_Audio, [&] { return m_Audio->GetStreamPlayedFrames(stream) == tone.size() + 2400; }));
}

TEST_F(AudioStreamCaptureTest, AFullQueueTakesWhatFitsAndSaysSo)
{
    const Audio::AudioStreamHandle stream = Stream(8000, 0.5f);
    const std::vector<std::int16_t> tone = Tone(8000, 2.0f);
    const std::uint32_t taken = m_Audio->PushStream(stream, tone.data(), static_cast<std::uint32_t>(tone.size()));
    EXPECT_GE(taken, 4000u);
    EXPECT_LT(taken, tone.size());
}

TEST_F(AudioStreamCaptureTest, ClearingDropsWhatIsQueuedAndItIsNeverCounted)
{
    const Audio::AudioStreamHandle stream = Stream();
    const std::vector<std::int16_t> tone = Tone(24000, 5.0f);
    m_Audio->PushStream(stream, tone.data(), static_cast<std::uint32_t>(tone.size()));
    ASSERT_TRUE(UpdateUntil(*m_Audio, [&] { return m_Audio->GetStreamPlayedFrames(stream) > 2400; }));

    m_Audio->ClearStream(stream);
    EXPECT_EQ(m_Audio->GetStreamQueuedFrames(stream), 0u) << "a clear in flight reads as empty";
    Wait(*m_Audio, std::chrono::milliseconds(100));
    const std::uint64_t atClear = m_Audio->GetStreamPlayedFrames(stream);
    m_Peak.store(0.0f);
    Wait(*m_Audio, std::chrono::milliseconds(300));
    EXPECT_EQ(m_Audio->GetStreamPlayedFrames(stream), atClear);
    EXPECT_LT(atClear, tone.size() / 2);
    EXPECT_LT(m_Peak.load(), 1e-4f) << "silence after the clear";
}

TEST_F(AudioStreamCaptureTest, FloatSamplesAreClampedAndNonFiniteOnesSilenced)
{
    const Audio::AudioStreamHandle stream = Stream(48000);
    std::vector<float> samples(4800, std::numeric_limits<float>::quiet_NaN());
    for (std::size_t i = 0; i < samples.size(); i += 2)
        samples[i] = 40.0f;
    ASSERT_EQ(m_Audio->PushStream(stream, samples.data(), static_cast<std::uint32_t>(samples.size())), samples.size());
    ASSERT_TRUE(UpdateUntil(*m_Audio, [&] { return m_Audio->GetStreamPlayedFrames(stream) >= samples.size(); }));
    EXPECT_FALSE(m_NonFinite.load());
    EXPECT_LE(m_Peak.load(), 1.0001f);
}

TEST_F(AudioStreamCaptureTest, BadOptionsStaleHandlesAndAFullTableAreRefused)
{
    Audio::StreamOptions options{};
    options.sampleRate = 4000;
    EXPECT_FALSE(m_Audio->CreateStream(options).IsValid());
    options.sampleRate = 24000;
    options.channels = 3;
    EXPECT_FALSE(m_Audio->CreateStream(options).IsValid());
    options.channels = 1;
    options.capacitySeconds = 0.1f;
    EXPECT_FALSE(m_Audio->CreateStream(options).IsValid());

    const Audio::AudioStreamHandle stream = Stream();
    m_Audio->DestroyStream(stream);
    const std::vector<std::int16_t> tone = Tone(24000, 0.1f);
    EXPECT_EQ(m_Audio->PushStream(stream, tone.data(), static_cast<std::uint32_t>(tone.size())), 0u);
    EXPECT_EQ(m_Audio->GetStreamPlayedFrames(stream), 0u);
    const Audio::AudioStreamHandle reused = Stream();
    EXPECT_NE(reused, stream) << "a reused slot has a new generation";
    EXPECT_EQ(m_Audio->PushStream(stream, tone.data(), 10), 0u);

    std::vector<Audio::AudioStreamHandle> all{reused};
    while (all.size() < 32)
        all.push_back(Stream(24000, 1.0f));
    EXPECT_TRUE(std::all_of(all.begin(), all.end(), [](auto handle) { return handle.IsValid(); }));
    EXPECT_FALSE(Stream(24000, 1.0f).IsValid());
}

TEST_F(AudioStreamCaptureTest, TheMicrophoneDeliversFramesOnTheDeviceClockAndCountsWhatIsNotRead)
{
    EXPECT_FALSE(m_Audio->ListCaptureDevices().empty()) << "the null backend has a capture device";
    Audio::CaptureOptions options{};
    options.bufferSeconds = 0.5f;
    ASSERT_TRUE(m_Audio->OpenCapture(options));
    ASSERT_TRUE(m_Audio->IsCaptureOpen());
    ASSERT_TRUE(UpdateUntil(*m_Audio, [&] { return m_Audio->GetCaptureAvailableFrames() >= 3200; }));

    std::vector<std::int16_t> read(1600, 1);
    ASSERT_EQ(m_Audio->ReadCapture(read.data(), 1600), 1600u);
    EXPECT_TRUE(std::all_of(read.begin(), read.end(), [](std::int16_t s) { return s == 0; })) << "the null device hears silence";
    EXPECT_EQ(m_Audio->GetCaptureDroppedFrames(), 0u);

    // Nobody reads for longer than the buffer holds: what does not fit is dropped and counted.
    Wait(*m_Audio, std::chrono::milliseconds(900));
    EXPECT_GT(m_Audio->GetCaptureDroppedFrames(), 0u);
    EXPECT_LE(m_Audio->GetCaptureAvailableFrames(), 8000u);

    m_Audio->CloseCapture();
    EXPECT_FALSE(m_Audio->IsCaptureOpen());
    EXPECT_EQ(m_Audio->ReadCapture(read.data(), 1600), 0u);

    options.sampleRate = 48000;
    options.channels = 2;
    ASSERT_TRUE(m_Audio->OpenCapture(options));
    ASSERT_TRUE(UpdateUntil(*m_Audio, [&] { return m_Audio->GetCaptureAvailableFrames() >= 4800; }));
    std::vector<std::int16_t> stereo(2 * 480);
    EXPECT_EQ(m_Audio->ReadCapture(stereo.data(), 480), 480u);

    options.sampleRate = 1000;
    EXPECT_FALSE(m_Audio->OpenCapture(options));
    EXPECT_FALSE(m_Audio->IsCaptureOpen()) << "a refused open closes the previous device first";
}

TEST_F(AudioStreamCaptureTest, ShuttingDownWithStreamsAndTheMicrophoneOpenIsSafe)
{
    const Audio::AudioStreamHandle stream = Stream();
    const std::vector<std::int16_t> tone = Tone(24000, 2.0f);
    m_Audio->PushStream(stream, tone.data(), static_cast<std::uint32_t>(tone.size()));
    ASSERT_TRUE(m_Audio->OpenCapture({}));
    Wait(*m_Audio, std::chrono::milliseconds(100));
    m_Audio->Shutdown();
    EXPECT_FALSE(m_Audio->CreateStream({}).IsValid());
    EXPECT_EQ(m_Audio->GetStreamPlayedFrames(stream), 0u);
    EXPECT_FALSE(m_Audio->IsCaptureOpen());
    EXPECT_FALSE(m_Audio->OpenCapture({}));
}
