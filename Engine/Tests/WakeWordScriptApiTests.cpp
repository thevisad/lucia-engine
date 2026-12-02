// The WakeWord script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/WakeWord.g.cs), on a headless engine: a file that is not there is refused and
// one that is no wake word part says why, unknown ids answer nothing, and, with a real wake word and a voice that says it,
// the word is heard where it is said and each time it is said, other speech is not the word, and silence costs next to
// nothing and does not stop the word that follows it from being heard.
//
// The tests that listen read a wake_word.json from LUCIA_TEST_WAKE_WORD and a Kokoro voice's voice_part.json from
// LUCIA_TEST_VOICE, whose lexicon knows the word "Tomo", and are skipped without them.
#include "AssetCore/GUID.h"
#include "Core/Engine.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"
#include "scripting/Speech.script.gen.h"
#include "scripting/WakeWord.script.gen.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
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

constexpr std::size_t kSampleRate = 16000;

const GE_WakeWord_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_WakeWord_GetInterface(GE_WakeWord_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_WakeWord_Table_v1));
    return *static_cast<const GE_WakeWord_Table_v1*>(table);
}

const GE_Speech_Table_v1& SpeechTable()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_Speech_GetInterface(GE_Speech_Hash, &table, &size), GE_Result_Ok);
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

uint64_t Open(std::string_view part)
{
    uint64_t id = 99;
    EXPECT_EQ(Table().OpenWakeWord(part.data(), static_cast<int32_t>(part.size()), &id), GE_Result_Ok);
    return id;
}

WakeWordState State(uint64_t wakeWord)
{
    WakeWordState state = WakeWordState::Loading;
    EXPECT_EQ(Table().GetWakeWordState(wakeWord, &state), GE_Result_Ok);
    return state;
}

std::vector<WakeWordHeard> Heard(uint64_t wakeWord)
{
    std::vector<WakeWordHeard> heard(16);
    int32_t count = 0;
    EXPECT_EQ(Table().ReadWakeWordHeard(wakeWord, 0, heard.data(), static_cast<int32_t>(heard.size()), &count), GE_Result_Ok);
    heard.resize(static_cast<std::size_t>(std::min<int32_t>(count, 16)));
    return heard;
}

// A number of the wake word's info.
double Number(uint64_t wakeWord, std::string_view name)
{
    const std::string info = Text(Table().WakeWordInfo, wakeWord);
    const std::string key = "\"" + std::string(name) + "\":";
    const std::size_t at = info.find(key);
    return at == std::string::npos ? -1.0 : std::stod(info.substr(at + key.size()));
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

class WakeWordScriptApiTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        m_PreviousCwd = fs::current_path();
        m_Root = fs::temp_directory_path() / ("wake-word-script-" + GUID::Generate().ToString());
        fs::create_directories(m_Root / "Assets");
        ScriptsConfig scripts{};
        scripts.disableClr = true;
        scripts.enableHotReload = false;
        scripts.enableAsyncHotReload = false;
        scripts.enableAutoProjectGeneration = false;
        EngineCore::GetInstance().SetScriptsConfig(scripts);
        ApplicationConfig config{};
        config.Name = "WakeWordScriptApiTest";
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

// With the wake word of LUCIA_TEST_WAKE_WORD listening, and the voice of LUCIA_TEST_VOICE to say things to it.
class AWakeWordListens : public WakeWordScriptApiTest
{
  protected:
    void SetUp() override
    {
        const char* part = std::getenv("LUCIA_TEST_WAKE_WORD");
        const char* voice = std::getenv("LUCIA_TEST_VOICE");
        if (part == nullptr || voice == nullptr)
            GTEST_SKIP() << "LUCIA_TEST_WAKE_WORD and LUCIA_TEST_VOICE are not set";
        WakeWordScriptApiTest::SetUp();
        m_WakeWord = Open(part);
        ASSERT_NE(m_WakeWord, 0u);
        ASSERT_TRUE(WaitUntil([&] { return State(m_WakeWord) != WakeWordState::Loading; }));
        ASSERT_EQ(State(m_WakeWord), WakeWordState::Ready) << Text(Table().WakeWordError, m_WakeWord);
        ASSERT_EQ(SpeechTable().OpenVoice(voice, static_cast<int32_t>(std::string_view(voice).size()), SpeechDevice::Processor, &m_Voice),
                  GE_Result_Ok);
    }

    void TearDown() override
    {
        if (m_Voice != 0)
            SpeechTable().CloseVoice(m_Voice);
        if (m_WakeWord != 0)
        {
            EXPECT_EQ(Table().CloseWakeWord(m_WakeWord), GE_Result_Ok);
            EXPECT_EQ(State(m_WakeWord), WakeWordState::Failed);
        }
        WakeWordScriptApiTest::TearDown();
    }

    // A text said by the voice, at 16 kHz.
    std::vector<std::int16_t> Said(std::string_view text)
    {
        uint64_t speech = 0;
        EXPECT_EQ(SpeechTable().Say(m_Voice, text.data(), static_cast<int32_t>(text.size()), 1.0f, &speech), GE_Result_Ok);
        SpeechState state = SpeechState::Queued;
        EXPECT_TRUE(WaitUntil(
            [&]
            {
                SpeechTable().GetSpeechState(speech, &state);
                return state == SpeechState::Done || state == SpeechState::Failed;
            }));
        EXPECT_EQ(state, SpeechState::Done);
        int32_t count = 0;
        SpeechTable().SpeechSamples(speech, &count);
        std::vector<std::int16_t> made(static_cast<std::size_t>(count));
        SpeechTable().ReadSpeech(speech, 0, made.data(), count, &count);
        std::vector<std::int16_t> heard;
        for (double at = 0.0; at + 1.0 < static_cast<double>(made.size()); at += 1.5)
        {
            const auto index = static_cast<std::size_t>(at);
            const double part = at - static_cast<double>(index);
            heard.push_back(static_cast<std::int16_t>(made[index] * (1.0 - part) + made[index + 1] * part));
        }
        return heard;
    }

    // Gives the wake word audio as a microphone does, 10 ms at a time, and waits until it has listened to all of it but
    // the part of a step that may be left (audio more than four seconds behind is dropped, which moves where steps fall).
    void Listen(const std::vector<std::int16_t>& samples)
    {
        for (std::size_t at = 0; at < samples.size(); at += kSampleRate / 100)
        {
            const std::size_t count = std::min(kSampleRate / 100, samples.size() - at);
            EXPECT_EQ(Table().ListenForWakeWord(m_WakeWord, samples.data() + at, static_cast<int32_t>(count)), GE_Result_Ok);
        }
        m_Given += samples.size();
        const double listened = static_cast<double>(m_Given - 1279) / kSampleRate;
        EXPECT_TRUE(WaitUntil([&] { return Number(m_WakeWord, "listened_seconds") >= listened; }))
            << "given " << m_Given << " samples; " << Text(Table().WakeWordInfo, m_WakeWord);
    }

    static std::vector<std::int16_t> Silence(double seconds) { return std::vector<std::int16_t>(static_cast<std::size_t>(seconds * kSampleRate), 0); }

    uint64_t m_WakeWord = 0;
    uint64_t m_Voice = 0;
    std::size_t m_Given = 0;
};
} // namespace

TEST_F(WakeWordScriptApiTest, AFileThatIsNotThereIsRefusedAndOneThatIsNoPartSaysWhy)
{
    EXPECT_EQ(Open((m_Root / "nope.json").string()), 0u);
    const fs::path broken = m_Root / "broken.json";
    std::ofstream(broken) << "not a part";
    const uint64_t wakeWord = Open(broken.string());
    ASSERT_NE(wakeWord, 0u);
    ASSERT_TRUE(WaitUntil([&] { return State(wakeWord) != WakeWordState::Loading; }));
    EXPECT_EQ(State(wakeWord), WakeWordState::Failed);
    EXPECT_NE(Text(Table().WakeWordError, wakeWord).find("is not a wake word part"), std::string::npos) << Text(Table().WakeWordError, wakeWord);
    EXPECT_TRUE(Text(Table().WakeWordInfo, wakeWord).empty());

    const fs::path outside = m_Root / "wake_word.json";
    std::ofstream(outside) << R"({"wake_word": {"arch": "speech-embedding", "melspectrogram": {"path": "../outside.onnx"}}})";
    const uint64_t leaving = Open(outside.string());
    ASSERT_TRUE(WaitUntil([&] { return State(leaving) != WakeWordState::Loading; }));
    EXPECT_NE(Text(Table().WakeWordError, leaving).find("leaves the part's folder"), std::string::npos) << Text(Table().WakeWordError, leaving);
    EXPECT_EQ(Table().CloseWakeWord(wakeWord), GE_Result_Ok);
    EXPECT_EQ(Table().CloseWakeWord(leaving), GE_Result_Ok);
}

TEST_F(WakeWordScriptApiTest, UnknownIdsAnswerNothing)
{
    EXPECT_EQ(State(12345), WakeWordState::Failed);
    EXPECT_EQ(Text(Table().WakeWordError, 12345), "no such wake word");
    EXPECT_TRUE(Text(Table().WakeWordInfo, 12345).empty());
    const std::vector<std::int16_t> samples(1280);
    EXPECT_EQ(Table().ListenForWakeWord(12345, samples.data(), static_cast<int32_t>(samples.size())), GE_Result_Ok);
    EXPECT_EQ(Table().ResetWakeWord(12345), GE_Result_Ok);
    EXPECT_TRUE(Heard(12345).empty());
    EXPECT_EQ(Table().CloseWakeWord(12345), GE_Result_Ok);
}

TEST_F(AWakeWordListens, TheWordIsHeardWhereItIsSaidAndEachTimeItIsSaid)
{
    const std::vector<std::int16_t> word = Said("Hey Tomo.");
    Listen(Silence(1.0));
    Listen(word);
    Listen(Silence(1.5));
    std::vector<WakeWordHeard> heard = Heard(m_WakeWord);
    ASSERT_EQ(heard.size(), 1u);
    std::cout << "    heard at " << heard[0].sample << " (" << heard[0].score << "); said from 16000 to " << 16000 + word.size() << "\n";
    EXPECT_GT(heard[0].sample, kSampleRate + word.size() / 3) << "heard before the word was said";
    EXPECT_LT(heard[0].sample, kSampleRate + word.size() + kSampleRate / 2) << "heard long after the word";
    EXPECT_GE(heard[0].score, Number(m_WakeWord, "threshold"));

    Listen(Said("Hey Tomo!"));
    Listen(Silence(1.5));
    heard = Heard(m_WakeWord);
    ASSERT_EQ(heard.size(), 2u) << "the word said again is heard again";
    EXPECT_GT(heard[1].sample, heard[0].sample + kSampleRate);
}

TEST_F(AWakeWordListens, OtherSpeechIsNotTheWord)
{
    for (const char* text : {"Good morning! How are you today?", "I will see you at the office tomorrow.", "Could you pass me the salt, please?",
                             "The weather is lovely, let's go for a walk in the park."})
    {
        Listen(Said(text));
        Listen(Silence(0.5));
    }
    EXPECT_TRUE(Heard(m_WakeWord).empty());
    std::cout << "    listening to speech took " << 100.0 * Number(m_WakeWord, "work_seconds") / Number(m_WakeWord, "listened_seconds")
              << "% of a processor core\n";
}

TEST_F(AWakeWordListens, SilenceCostsNextToNothingAndTheWordAfterItIsHeard)
{
    Listen(Silence(20.0));
    const double work = Number(m_WakeWord, "work_seconds");
    std::cout << "    20 s of silence took " << work * 1000.0 << " ms of work\n";
    EXPECT_LT(work, 20.0 * 0.005) << "more than half a percent of a processor core for silence";
    Listen(Said("Hey Tomo."));
    Listen(Silence(1.0));
    EXPECT_EQ(Heard(m_WakeWord).size(), 1u);
}
