// The Speech script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/Speech.g.cs), on a headless engine: a file that is not there is refused, a part
// that is not one fails and says why, unknown ids answer Failed, and, with a real voice, texts are pronounced as Kokoro's
// voices were taught, a line comes as samples with a sound for each phoneme, a long one in pieces, lines are said in
// order, one can be stopped, and closing forgets the voice. A voice that speaks Japanese and Mandarin as well reads them
// as misaki does, says them, and refuses a language its part does not name.
//
// The tests that speak read the path of a voice_part.json (Kokoro) from LUCIA_TEST_VOICE and are skipped without it; those
// of Japanese and Mandarin are skipped for a voice whose part does not name them. They run on the processor unless
// LUCIA_TEST_VOICE_GPU is set.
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

bool SetLanguage(uint64_t voice, std::string_view language)
{
    std::uint8_t set = 2;
    EXPECT_EQ(Table().SetVoiceLanguage(voice, language.data(), static_cast<int32_t>(language.size()), &set), GE_Result_Ok);
    return set == 1;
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

// With a voice whose part names Japanese and Mandarin too.
class AVoiceSpeaksThreeLanguages : public AVoiceSpeaks
{
  protected:
    void SetUp() override
    {
        AVoiceSpeaks::SetUp();
        if (IsSkipped() || HasFatalFailure())
            return;
        const std::string info = Text(Table().VoiceInfo, m_Voice);
        if (info.find("\"ja\"") == std::string::npos || info.find("\"zh\"") == std::string::npos)
            GTEST_SKIP() << "the voice of LUCIA_TEST_VOICE speaks no Japanese or Mandarin: " << info;
    }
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

TEST_F(SpeechScriptApiTest, ALanguageWhoseFilesAreNotThereSaysWhichAndOneTheEngineDoesNotReadIsPassedOver)
{
    for (const char* name : {"model.onnx", "vocab.json", "style.bin", "lexicon.json"})
        std::ofstream(m_Root / name) << "x";
    const fs::path part = m_Root / "voice_part.json";
    std::ofstream(part) << R"({"voice": {"arch": "kokoro", "model": {"path": "model.onnx"}, "vocab": {"path": "vocab.json"},
        "style": {"path": "style.bin"}, "lexicon": [{"path": "lexicon.json"}],
        "languages": {"xx": {"style": {"path": "nowhere.bin"}},
                      "ja": {"style": {"path": "style.bin"}, "lexicon": [{"path": "ja/sys.dic"}]}}}})";
    const uint64_t voice = Open(part.string());
    ASSERT_NE(voice, 0u);
    ASSERT_TRUE(WaitUntil([&] { return State(voice) != VoiceState::Loading; }));
    EXPECT_EQ(State(voice), VoiceState::Failed);
    const std::string why = Text(Table().VoiceError, voice);
    EXPECT_NE(why.find("the language ja"), std::string::npos) << why;
    EXPECT_NE(why.find("sys.dic is not there"), std::string::npos) << why;
    EXPECT_EQ(why.find("xx"), std::string::npos) << why;
    EXPECT_FALSE(SetLanguage(voice, "ja")) << "a voice that is not ready keeps its language";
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
    EXPECT_FALSE(SetLanguage(12345, "ja"));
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

TEST_F(AVoiceSpeaksThreeLanguages, JapaneseAndMandarinArePronouncedAsMisakiReadsThem)
{
    EXPECT_NE(Text(Table().VoiceInfo, m_Voice).find("\"language\":\"en-us\""), std::string::npos) << "the part's own language first";
    ASSERT_TRUE(SetLanguage(m_Voice, "ja"));
    EXPECT_NE(Text(Table().VoiceInfo, m_Voice).find("\"language\":\"ja\""), std::string::npos);
    const std::pair<std::string_view, std::string_view> japanese[] = {
        {"こんにちは！僕はトモだよ。", "koɲɲiʨiβa! bokɯ βa tomo da jo"},
        {"タイマーを5分にセットしたよ。", "taimaː o ɡo bɯɴ ɲi seʔto ɕita jo"},
        {"今、午後3時15分だよ。", "ima ɡoɡo saɴ ʥi ʥɨː ɡo bɯɴ da jo"},
        {"コーヒーとお茶、どっちが好き？", "koːçiː to oʨa doʔʨi ɡa sɨkʲi?"},
        {"三時間たったよ。少し休もう。", "saɴ ʥikaɴ taʔta jo sɨkoɕi jasɨmoː"},
        {"僕はAIだよ。", "bokɯ βa AI da jo"},
        {"時々、人々。", "tokʲidokʲi çitobʲito"},
        {"ディズニーランドに行こう！", "dʲizɨɲiːɾando ɲi ikoː!"},
        {"「はい」と言った。", "hai to iʔta"},
    };
    for (const auto& [text, sounds] : japanese)
        EXPECT_EQ(Pronounced(m_Voice, text), sounds) << text;

    ASSERT_TRUE(SetLanguage(m_Voice, "zh"));
    const std::pair<std::string_view, std::string_view> mandarin[] = {
        {"你好！我是小智。", "ni↓xau↓! wo↓ ʂɨ↘ ɕjau↓ꭧɨ↘."},
        {"已经三个小时了，休息一下吧。", "i↓ʨi→ŋ sa→nkɤ↘ ɕjau↓ʂɨ↗ lɤ, ɕjou→ɕi→ i→ɕja↘ pa."},
        {"现在是下午3点15分。", "ɕjɛ↘nʦai↘ ʂɨ↘ ɕja↘u↓ sa→ntjɛ↓n ʂɨ↗u↓fə→n."},
        {"这个要2500元。", "ꭧɤ↘kɤ jau↘ ɚ↘ʨʰjɛ→nu↓pai↓ɥɛ↗n."},
        {"2024年12月2日", "ɚ↘li↗ŋɚ↘ sɨ↘njɛ↗n ʂɨ↗ɚ↘ɥe↘ ɚ↘ɻɨ↘"},
        {"50%的人", "pai↓fə→nꭧɨ→u↓ʂɨ↗ tɤ ɻə↗n"},
        {"3-5个人", "sa→ntau↘ u↓kɤ↘ ɻə↗n"},
        {"我們試試看！", "wo↓mən ʂɨ↘ʂɨ↘ kʰa↘n!"},
        {"你喜欢咖啡还是茶？", "ni↓ ɕi↓xwa→n kʰa→fei→ xai↗ʂɨ↘ ꭧʰa↗?"},
    };
    for (const auto& [text, sounds] : mandarin)
        EXPECT_EQ(Pronounced(m_Voice, text), sounds) << text;

    ASSERT_TRUE(SetLanguage(m_Voice, "en-us"));
    EXPECT_EQ(Pronounced(m_Voice, "Hi there!"), "hˈI ðˈɛɹ!");
}

TEST_F(AVoiceSpeaksThreeLanguages, ALanguageThePartDoesNotNameIsRefused)
{
    ASSERT_TRUE(SetLanguage(m_Voice, "zh"));
    EXPECT_FALSE(SetLanguage(m_Voice, "ko"));
    EXPECT_FALSE(SetLanguage(m_Voice, ""));
    EXPECT_NE(Text(Table().VoiceInfo, m_Voice).find("\"language\":\"zh\""), std::string::npos) << "the language it had is kept";
}

TEST_F(AVoiceSpeaksThreeLanguages, JapaneseAndMandarinLinesComeAsSamplesInTheirOwnLanguage)
{
    const auto say = [&](std::string_view language, std::string_view text, char32_t first)
    {
        ASSERT_TRUE(SetLanguage(m_Voice, language));
        const uint64_t speech = ScriptSay(m_Voice, text);
        ASSERT_TRUE(SetLanguage(m_Voice, "en-us")) << "a queued line keeps the language it was said in";
        ASSERT_TRUE(WaitUntil([&] { return Final(Spoken(speech)); }));
        ASSERT_EQ(Spoken(speech), SpeechState::Done) << Text(Table().SpeechError, speech);
        const std::vector<std::int16_t> samples = Samples(speech);
        const double seconds = static_cast<double>(samples.size()) / 24000.0;
        EXPECT_GT(seconds, 1.0) << text;
        EXPECT_LT(seconds, 8.0) << text;
        EXPECT_GT(*std::max_element(samples.begin(), samples.end()), 2000) << text;
        const std::vector<SpeechSound> sounds = Sounds(speech);
        ASSERT_FALSE(sounds.empty());
        EXPECT_EQ(sounds.front().phoneme, static_cast<std::uint32_t>(first)) << text;
    };
    say("ja", "こんにちは！僕はトモだよ。お名前を教えてくれる？", U'k');
    say("zh", "你好！我是小智。你叫什么名字？", U'n');

    // Sentence by sentence: the first is there before the last is made.
    ASSERT_TRUE(SetLanguage(m_Voice, "ja"));
    const uint64_t paragraph = ScriptSay(m_Voice, "今日はとてもいい天気ですね。公園に散歩に行きませんか？お弁当も持っていきましょう。"
                                                  "帰りに本屋さんにも寄りたいな。");
    ASSERT_TRUE(WaitUntil([&] { return !Samples(paragraph).empty(); }));
    EXPECT_FALSE(Final(Spoken(paragraph))) << "its first piece is there before the last is made";
    EXPECT_EQ(Table().StopSpeech(paragraph), GE_Result_Ok);
}
