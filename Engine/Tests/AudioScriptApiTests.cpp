// The Audio script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/Audio.g.cs). On an engine with audio (the default Silent output, mixed on
// miniaudio's null backend on the device clock): a streamed voice takes 16-bit samples, plays them and counts them,
// clears and closes; the microphone opens, delivers whole frames into the caller's span, names its devices and closes.
// On a headless engine, which has no audio system, every call answers "nothing" rather than failing.
#include "AssetCore/GUID.h"
#include "Core/Application.h"
#include "Core/Engine.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"
#include "scripting/Audio.script.gen.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace GameEngine;
namespace fs = std::filesystem;

namespace
{

const GE_Audio_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_Audio_GetInterface(GE_Audio_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_Audio_Table_v1));
    return *static_cast<const GE_Audio_Table_v1*>(table);
}

uint64_t OpenStream(uint32_t sampleRate, uint32_t channels)
{
    uint64_t stream = 99;
    EXPECT_EQ(Table().OpenStream(sampleRate, channels, &stream), GE_Result_Ok);
    return stream;
}

int32_t Push(uint64_t stream, const std::vector<int16_t>& samples)
{
    int32_t taken = -1;
    EXPECT_EQ(Table().PushStream(stream, samples.data(), static_cast<int32_t>(samples.size()), &taken), GE_Result_Ok);
    return taken;
}

uint64_t Played(uint64_t stream)
{
    uint64_t played = 0;
    EXPECT_EQ(Table().StreamPlayedFrames(stream, &played), GE_Result_Ok);
    return played;
}

uint32_t Queued(uint64_t stream)
{
    uint32_t queued = 0;
    EXPECT_EQ(Table().StreamQueuedFrames(stream, &queued), GE_Result_Ok);
    return queued;
}

bool OpenMicrophone(uint32_t sampleRate, uint32_t channels, std::string_view device = {})
{
    uint8_t opened = 0;
    EXPECT_EQ(Table().OpenMicrophone(sampleRate, channels, device.data(), static_cast<int32_t>(device.size()), &opened), GE_Result_Ok);
    return opened != 0;
}

int32_t ReadMicrophone(std::vector<int16_t>& samples)
{
    int32_t count = -1;
    EXPECT_EQ(Table().ReadMicrophone(samples.data(), static_cast<int32_t>(samples.size()), &count), GE_Result_Ok);
    return count;
}

uint32_t Available()
{
    uint32_t frames = 0;
    EXPECT_EQ(Table().MicrophoneAvailableFrames(&frames), GE_Result_Ok);
    return frames;
}

bool IsOpen()
{
    uint8_t open = 0;
    EXPECT_EQ(Table().IsMicrophoneOpen(&open), GE_Result_Ok);
    return open != 0;
}

std::string Names()
{
    char text[1024] = {};
    int32_t length = 0;
    EXPECT_EQ(Table().MicrophoneNames(text, static_cast<int32_t>(sizeof(text)), &length), GE_Result_Ok);
    return std::string(text, static_cast<std::size_t>(std::min<int32_t>(length, sizeof(text))));
}

bool WaitUntil(const std::function<bool()>& done)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

std::vector<int16_t> Tone(uint32_t sampleRate, uint32_t channels, float seconds)
{
    std::vector<int16_t> samples(static_cast<std::size_t>(sampleRate * seconds) * channels);
    for (std::size_t i = 0; i < samples.size(); ++i)
        samples[i] = static_cast<int16_t>(12000.0 * std::sin(0.06 * static_cast<double>(i / channels)));
    return samples;
}

// An engine started with the given headless flag, in a throwaway workspace, with no scripts.
class AudioScriptApiTest : public ::testing::Test
{
  protected:
    void Start(bool headless)
    {
        m_PreviousCwd = fs::current_path();
        m_Root = fs::temp_directory_path() / ("audio-script-" + GUID::Generate().ToString());
        fs::create_directories(m_Root / "Assets");
        ScriptsConfig scripts{};
        scripts.disableClr = true;
        scripts.enableHotReload = false;
        scripts.enableAsyncHotReload = false;
        scripts.enableAutoProjectGeneration = false;
        EngineCore::GetInstance().SetScriptsConfig(scripts);
        ApplicationConfig config{};
        config.Name = "AudioScriptApiTest";
        config.WorkspaceDirectory = m_Root.string();
        config.AssetDirectory = "Assets";
        config.Headless = headless;
        ASSERT_TRUE(EngineCore::GetInstance().Initialize(config));
    }

    void TearDown() override
    {
        EngineCore::GetInstance().Shutdown();
        std::error_code ec;
        fs::current_path(m_PreviousCwd, ec);
        fs::remove_all(m_Root, ec);
    }

    fs::path m_PreviousCwd;
    fs::path m_Root;
};

class AudioWithOutput : public AudioScriptApiTest
{
  protected:
    void SetUp() override { Start(/*headless=*/false); }
};

class AudioHeadless : public AudioScriptApiTest
{
  protected:
    void SetUp() override { Start(/*headless=*/true); }
};

} // namespace

TEST_F(AudioWithOutput, AStreamTakesSamplesPlaysThemAndCountsThem)
{
    const uint64_t stream = OpenStream(24000, 1);
    ASSERT_NE(stream, 0u);
    const std::vector<int16_t> tone = Tone(24000, 1, 0.3f);
    EXPECT_EQ(Push(stream, tone), static_cast<int32_t>(tone.size()));
    ASSERT_TRUE(WaitUntil([&] { return Played(stream) >= tone.size(); })) << "played " << Played(stream);
    EXPECT_EQ(Queued(stream), 0u);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(Played(stream), tone.size()) << "silence is not counted";

    float latency = -1.0f;
    EXPECT_EQ(Table().OutputLatencySeconds(&latency), GE_Result_Ok);
    EXPECT_GE(latency, 0.0f);

    EXPECT_EQ(Table().CloseStream(stream), GE_Result_Ok);
    EXPECT_EQ(Push(stream, tone), 0) << "a closed stream takes nothing";
    EXPECT_EQ(Played(stream), 0u);
}

TEST_F(AudioWithOutput, AStereoStreamCountsFramesAndIgnoresAHalfFrame)
{
    const uint64_t stream = OpenStream(48000, 2);
    ASSERT_NE(stream, 0u);
    std::vector<int16_t> tone = Tone(48000, 2, 0.1f);
    tone.push_back(1234);
    EXPECT_EQ(Push(stream, tone), static_cast<int32_t>((tone.size() - 1) / 2));
}

TEST_F(AudioWithOutput, ClearingDropsWhatIsQueued)
{
    const uint64_t stream = OpenStream(24000, 1);
    const std::vector<int16_t> tone = Tone(24000, 1, 5.0f);
    Push(stream, tone);
    ASSERT_TRUE(WaitUntil([&] { return Played(stream) > 2400; }));
    EXPECT_EQ(Table().ClearStream(stream), GE_Result_Ok);
    EXPECT_EQ(Queued(stream), 0u);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const uint64_t atClear = Played(stream);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_EQ(Played(stream), atClear);
    EXPECT_EQ(Table().SetStreamVolume(stream, 0.5f), GE_Result_Ok);
}

TEST_F(AudioWithOutput, BadValuesOpenNothing)
{
    EXPECT_EQ(OpenStream(4000, 1), 0u);
    EXPECT_EQ(OpenStream(24000, 3), 0u);
    EXPECT_EQ(Push(12345, Tone(24000, 1, 0.1f)), 0) << "an unknown stream takes nothing";
    EXPECT_FALSE(OpenMicrophone(1000, 1));
    EXPECT_FALSE(IsOpen());
}

TEST_F(AudioWithOutput, TheMicrophoneFillsTheCallersSpanWithWholeFrames)
{
    EXPECT_FALSE(Names().empty()) << "the null backend has a capture device";
    ASSERT_TRUE(OpenMicrophone(16000, 1));
    EXPECT_TRUE(IsOpen());
    ASSERT_TRUE(WaitUntil([] { return Available() >= 1600; }));
    std::vector<int16_t> samples(1600, 7);
    EXPECT_EQ(ReadMicrophone(samples), 1600);
    EXPECT_EQ(samples[0], 0) << "the null device hears silence";

    ASSERT_TRUE(OpenMicrophone(16000, 2, "no such device"));
    ASSERT_TRUE(WaitUntil([] { return Available() >= 800; }));
    std::vector<int16_t> odd(1601);
    EXPECT_EQ(ReadMicrophone(odd), 1600) << "800 whole stereo frames, counted in samples; the odd sample stays unwritten";

    uint64_t dropped = 99;
    EXPECT_EQ(Table().MicrophoneDroppedFrames(&dropped), GE_Result_Ok);
    EXPECT_EQ(Table().CloseMicrophone(), GE_Result_Ok);
    EXPECT_FALSE(IsOpen());
    EXPECT_EQ(ReadMicrophone(samples), 0);
}

uint64_t OpenCapture(uint32_t sampleRate, uint32_t channels, std::string_view device = {})
{
    uint64_t capture = 0;
    EXPECT_EQ(Table().OpenCapture(sampleRate, channels, device.data(), static_cast<int32_t>(device.size()), &capture), GE_Result_Ok);
    return capture;
}

uint64_t OpenPlaybackCapture(uint32_t sampleRate, uint32_t channels)
{
    uint64_t capture = 0;
    EXPECT_EQ(Table().OpenPlaybackCapture(sampleRate, channels, &capture), GE_Result_Ok);
    return capture;
}

int32_t ReadCapture(uint64_t capture, std::vector<int16_t>& samples)
{
    int32_t count = -1;
    EXPECT_EQ(Table().ReadCapture(capture, samples.data(), static_cast<int32_t>(samples.size()), &count), GE_Result_Ok);
    return count;
}

uint32_t CaptureAvailable(uint64_t capture)
{
    uint32_t frames = 0;
    EXPECT_EQ(Table().CaptureAvailableFrames(capture, &frames), GE_Result_Ok);
    return frames;
}

TEST_F(AudioWithOutput, CapturesRunBesideTheMicrophoneAndEachOther)
{
    ASSERT_TRUE(OpenMicrophone(16000, 1));
    const uint64_t input = OpenCapture(16000, 1);
    const uint64_t playback = OpenPlaybackCapture(16000, 2);
    ASSERT_NE(input, 0u) << "a second capture of an input device opens beside the microphone";
    ASSERT_NE(playback, 0u) << "under the null backend, what the computer plays is its silent capture";
    EXPECT_NE(input, playback);
    EXPECT_TRUE(IsOpen()) << "the microphone stays open";

    ASSERT_TRUE(WaitUntil([&] { return CaptureAvailable(input) >= 1600 && CaptureAvailable(playback) >= 800 && Available() >= 1600; }));
    std::vector<int16_t> samples(1600, 7);
    EXPECT_EQ(ReadCapture(input, samples), 1600);
    EXPECT_EQ(samples[0], 0) << "the null device hears silence";
    std::vector<int16_t> stereo(1601, 7);
    EXPECT_EQ(ReadCapture(playback, stereo), 1600) << "800 whole stereo frames; the odd sample stays unwritten";
    EXPECT_EQ(ReadMicrophone(samples), 1600) << "the microphone's own buffer is untouched by the others";

    uint64_t dropped = 99;
    EXPECT_EQ(Table().CaptureDroppedFrames(input, &dropped), GE_Result_Ok);
    EXPECT_EQ(Table().CloseCapture(input), GE_Result_Ok);
    EXPECT_EQ(ReadCapture(input, samples), 0) << "a closed capture reads nothing";
    EXPECT_EQ(CaptureAvailable(input), 0u);
    EXPECT_EQ(ReadCapture(12345, samples), 0) << "nor does an id that never opened";
    ASSERT_TRUE(WaitUntil([&] { return CaptureAvailable(playback) >= 800; })) << "the other capture runs on";
    EXPECT_EQ(Table().CloseCapture(playback), GE_Result_Ok);
    EXPECT_EQ(Table().CloseCapture(playback), GE_Result_Ok) << "closing twice is harmless";
    EXPECT_TRUE(IsOpen());
    EXPECT_EQ(OpenCapture(1000, 1), 0u) << "out of range opens nothing";
}

TEST_F(AudioHeadless, AHeadlessEngineHasNoAudioAndEveryCallAnswersNothing)
{
    EXPECT_EQ(OpenStream(24000, 1), 0u);
    EXPECT_EQ(Push(1, Tone(24000, 1, 0.1f)), 0);
    EXPECT_EQ(Played(1), 0u);
    EXPECT_FALSE(OpenMicrophone(16000, 1));
    EXPECT_FALSE(IsOpen());
    std::vector<int16_t> samples(160);
    EXPECT_EQ(ReadMicrophone(samples), 0);
    EXPECT_TRUE(Names().empty());
    EXPECT_EQ(OpenCapture(16000, 1), 0u);
    EXPECT_EQ(OpenPlaybackCapture(16000, 1), 0u);
    EXPECT_EQ(ReadCapture(1, samples), 0);
}
