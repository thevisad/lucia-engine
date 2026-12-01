// The Speech script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/Speech.g.cs), on a headless engine: a file that is not there is refused, a part
// that is not one fails and says why, unknown ids answer Failed, and, with a real voice, texts are pronounced as Kokoro's
// voices were taught, a line comes as samples with a sound for each phoneme, a long one in pieces, lines are said in
// order, one can be stopped, and closing forgets the voice.
//
// The tests that speak read the path of a voice_part.json (Kokoro) from LUCIA_TEST_VOICE and are skipped without it. They
// run on the processor unless LUCIA_TEST_VOICE_GPU is set.
#include "AssetCore/GUID.h"
#include "Core/Engine.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"
#include "scripting/Speech.script.gen.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace GameEngine;
using namespace GameEngine::Speech::Script;
namespace fs = std::filesystem;

namespace
{

const GE_Speech_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_Speech_GetInterface(GE_Speech_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_Speech_Table_v1));
    return *static_cast<const GE_Speech_Table_v1*>(table);
}

using TextCall = GE_Result(GE_CDECL*)(std::uint64_t, char*, std::int32_t, std::int32_t*);

std::string Text(TextCall call, uint64_t id)
{
    std::string text(4096, '\0');
    int32_t length = 0;
    EXPECT_EQ(call(id, text.data(), static_cast<int32_t>(text.size()), &length), GE_Result_Ok);
    text.resize(static_cast<std::size_t>(length));
    return text;
}

uint64_t Open(std::string_view part, SpeechDevice device = SpeechDevice::Processor)
{
    uint64_t id = 99;
    EXPECT_EQ(Table().OpenVoice(part.data(), static_cast<int32_t>(part.size()), device, &id), GE_Result_Ok);
    return id;
}

VoiceState State(uint64_t voice)
{
    VoiceState state = VoiceState::Loading;
    EXPECT_EQ(Table().GetVoiceState(voice, &state), GE_Result_Ok);
    return state;
}

uint64_t ScriptSay(uint64_t voice, std::string_view text, float speed = 1.0f)
{
    uint64_t id = 99;
    EXPECT_EQ(Table().Say(voice, text.data(), static_cast<int32_t>(text.size()), speed, &id), GE_Result_Ok);
    return id;
}

SpeechState Spoken(uint64_t speech)
{
    SpeechState state = SpeechState::Queued;
    EXPECT_EQ(Table().GetSpeechState(speech, &state), GE_Result_Ok);
    return state;
}

std::vector<std::int16_t> Samples(uint64_t speech)
{
    int32_t count = 0;
    EXPECT_EQ(Table().SpeechSamples(speech, &count), GE_Result_Ok);
    std::vector<std::int16_t> samples(static_cast<std::size_t>(count));
    EXPECT_EQ(Table().ReadSpeech(speech, 0, samples.data(), count, &count), GE_Result_Ok);
    return samples;
}

std::vector<SpeechSound> Sounds(uint64_t speech)
{
    std::vector<SpeechSound> sounds(2048);
    int32_t count = 0;
    EXPECT_EQ(Table().ReadSounds(speech, 0, sounds.data(), static_cast<int32_t>(sounds.size()), &count), GE_Result_Ok);
    sounds.resize(static_cast<std::size_t>(count));
    return sounds;
}

std::string Pronounced(uint64_t voice, std::string_view text)
{
    std::string sounds(4096, '\0');
    int32_t length = 0;
    EXPECT_EQ(Table().Pronounce(voice, text.data(), static_cast<int32_t>(text.size()), sounds.data(), static_cast<int32_t>(sounds.size()), &length),
              GE_Result_Ok);
    sounds.resize(static_cast<std::size_t>(length));
    return sounds;
}

bool WaitUntil(const std::function<bool()>& done, std::chrono::seconds limit = std::chrono::seconds(120))
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!done())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

bool Final(SpeechState state)
{
    return state == SpeechState::Done || state == SpeechState::Failed || state == SpeechState::Stopped;
}

class SpeechScriptApiTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        m_PreviousCwd = fs::current_path();
        m_Root = fs::temp_directory_path() / ("speech-script-" + GUID::Generate().ToString());
        fs::create_directories(m_Root / "Assets");
        ScriptsConfig scripts{};
        scripts.disableClr = true;
        scripts.enableHotReload = false;
        scripts.enableAsyncHotReload = false;
        scripts.enableAutoProjectGeneration = false;
        EngineCore::GetInstance().SetScriptsConfig(scripts);
        ApplicationConfig config{};
        config.Name = "SpeechScriptApiTest";
        config.WorkspaceDirectory = m_Root.string();
        config.AssetDirectory = "Assets";
        config.Headless = true;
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

// With the voice of LUCIA_TEST_VOICE, loaded.
class AVoiceSpeaks : public SpeechScriptApiTest
{
  protected:
    void SetUp() override
    {
        const char* part = std::getenv("LUCIA_TEST_VOICE");
        if (part == nullptr)
            GTEST_SKIP() << "LUCIA_TEST_VOICE is not set";
        SpeechScriptApiTest::SetUp();
        m_Voice = Open(part, std::getenv("LUCIA_TEST_VOICE_GPU") != nullptr ? SpeechDevice::Automatic : SpeechDevice::Processor);
        ASSERT_NE(m_Voice, 0u);
        ASSERT_TRUE(WaitUntil([&] { return State(m_Voice) != VoiceState::Loading; }));
        ASSERT_EQ(State(m_Voice), VoiceState::Ready) << Text(Table().VoiceError, m_Voice);
    }

    void TearDown() override
    {
        if (m_Voice != 0)
        {
            EXPECT_EQ(Table().CloseVoice(m_Voice), GE_Result_Ok);
            EXPECT_EQ(State(m_Voice), VoiceState::Failed);
        }
        SpeechScriptApiTest::TearDown();
    }

    uint64_t m_Voice = 0;
};
} // namespace

TEST_F(SpeechScriptApiTest, AFileThatIsNotThereIsRefusedAndOneThatIsNoVoiceSaysWhy)
{
    EXPECT_EQ(Open((m_Root / "nope.json").string()), 0u);
    const fs::path broken = m_Root / "voice_part.json";
    std::ofstream(broken) << "{\"voice\": {\"arch\": \"kokoro\", \"model\": {\"path\": \"../outside.onnx\"}}}";
    const uint64_t voice = Open(broken.string());
    ASSERT_NE(voice, 0u);
    const uint64_t early = ScriptSay(voice, "Hello.");
    ASSERT_TRUE(WaitUntil([&] { return State(voice) != VoiceState::Loading; }));
    EXPECT_EQ(State(voice), VoiceState::Failed);
    EXPECT_NE(Text(Table().VoiceError, voice).find("leaves the voice's folder"), std::string::npos) << Text(Table().VoiceError, voice);
    EXPECT_TRUE(WaitUntil([&] { return Spoken(early) == SpeechState::Failed; }));
    EXPECT_EQ(Spoken(ScriptSay(voice, "Hello.")), SpeechState::Failed);
    EXPECT_EQ(Table().CloseVoice(voice), GE_Result_Ok);
}

TEST_F(SpeechScriptApiTest, UnknownIdsAnswerNothing)
{
    EXPECT_EQ(State(12345), VoiceState::Failed);
    EXPECT_EQ(Text(Table().VoiceError, 12345), "no such voice");
    EXPECT_EQ(ScriptSay(12345, "Hello."), 0u);
    EXPECT_EQ(Spoken(12345), SpeechState::Failed);
    EXPECT_EQ(Text(Table().SpeechError, 12345), "no such speech");
    EXPECT_TRUE(Samples(12345).empty());
    EXPECT_TRUE(Sounds(12345).empty());
    EXPECT_EQ(Table().StopSpeech(12345), GE_Result_Ok);
    EXPECT_EQ(Table().ReleaseSpeech(12345), GE_Result_Ok);
    EXPECT_EQ(Table().CloseVoice(12345), GE_Result_Ok);
}

TEST_F(AVoiceSpeaks, TextsArePronouncedAsTheVoiceWasTaught)
{
    const std::pair<std::string_view, std::string_view> cases[] = {
        {"Hi there!", "hˈI ðˈɛɹ!"},
        {"The apple and the pear.", "ði ˈæpᵊl ænd ðə pˈɛɹ."},
        {"That was the third time today!", "ðˈæt wʌz ðə θˈɜɹd tˈIm tədˈA!"},
        {"I think that you are right.", "ˌI θˈɪŋk ðæt ju ɑɹ ɹˈIt."},
        {"He used to record music. I bought a new record.", "hˌi jˈust tə ɹəkˈɔɹd mjˈuzɪk. ˌI bˈɔt ɐ nˈu ɹˈɛkəɹd."},
        {"It's 9:05.", "ˌɪts nˈIn O fˈIv."},
        {"That costs $5.50.", "ðˈæt kˈɔsts fˈIv dˈɑləɹz ænd fˈɪfti sˈɛnts."},
        {"In 1999, the 3rd of 1,250.", "ɪn nˌIntˈin nˈIndi nˈIn, ðə θˈɜɹd ʌv wˈʌn θˈWzᵊnd tˈu hˈʌndɹəd fˈɪfti."},
        {"Dr. Smith's dogs.", "dˈɑktəɹ smˈɪθs dˈɔɡz."},
        {"The U.S. and NASA.", "ðə jˌuˈɛs ænd nˈæsə."},
    };
    for (const auto& [text, sounds] : cases)
        EXPECT_EQ(Pronounced(m_Voice, text), sounds) << text;
    EXPECT_FALSE(Pronounced(m_Voice, "Zblorp").empty()) << "a word no lexicon has is said from its letters";
}

TEST_F(AVoiceSpeaks, ALineComesAsSamplesWithASoundForEachPhoneme)
{
    const uint64_t speech = ScriptSay(m_Voice, "Hi there, how are you?");
    ASSERT_TRUE(WaitUntil([&] { return Final(Spoken(speech)); }));
    ASSERT_EQ(Spoken(speech), SpeechState::Done) << Text(Table().SpeechError, speech);
    const std::vector<std::int16_t> samples = Samples(speech);
    const double seconds = static_cast<double>(samples.size()) / 24000.0;
    EXPECT_GT(seconds, 0.8);
    EXPECT_LT(seconds, 4.0);
    EXPECT_GT(*std::max_element(samples.begin(), samples.end()), 2000) << "it is heard";
    const std::vector<SpeechSound> sounds = Sounds(speech);
    ASSERT_FALSE(sounds.empty());
    EXPECT_EQ(sounds.front().phoneme, static_cast<std::uint32_t>(U'h'));
    EXPECT_LT(sounds.front().start, 0.1f) << "little silence before the first sound";
    for (std::size_t index = 1; index < sounds.size(); ++index)
        EXPECT_FLOAT_EQ(sounds[index].start, sounds[index - 1].end);
    EXPECT_LE(sounds.back().end, static_cast<float>(seconds) + 0.03f);

    const uint64_t slow = ScriptSay(m_Voice, "Hi there, how are you?", 0.7f);
    ASSERT_TRUE(WaitUntil([&] { return Final(Spoken(slow)); }));
    EXPECT_GT(Samples(slow).size(), samples.size());
    EXPECT_EQ(Table().ReleaseSpeech(speech), GE_Result_Ok);
    EXPECT_EQ(Spoken(speech), SpeechState::Failed) << "a released speech is forgotten";
}

TEST_F(AVoiceSpeaks, ALongTextComesInPiecesInOrderAndCanBeStopped)
{
    const uint64_t first = ScriptSay(m_Voice, "This is a long sentence that goes on for quite a while, and it has a second half as well. "
                                              "Then there is another one! And a third one after that, to be sure.");
    const uint64_t second = ScriptSay(m_Voice, "And this one waits for its turn.");
    ASSERT_TRUE(WaitUntil([&] { return !Samples(first).empty(); }));
    EXPECT_FALSE(Final(Spoken(first))) << "its first piece is there before the last is made";
    EXPECT_EQ(Spoken(second), SpeechState::Queued);
    EXPECT_EQ(Table().StopSpeech(first), GE_Result_Ok);
    EXPECT_EQ(Spoken(first), SpeechState::Stopped);
    const std::size_t kept = Samples(first).size();
    ASSERT_TRUE(WaitUntil([&] { return Final(Spoken(second)); }));
    EXPECT_EQ(Spoken(second), SpeechState::Done);
    EXPECT_EQ(Samples(first).size(), kept) << "a stopped speech keeps what it had, and no more comes";
    const uint64_t silent = ScriptSay(m_Voice, "   ");
    ASSERT_TRUE(WaitUntil([&] { return Final(Spoken(silent)); }));
    EXPECT_EQ(Spoken(silent), SpeechState::Done);
    EXPECT_TRUE(Samples(silent).empty());
}
