// The Transcription script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/Transcription.g.cs), on a headless engine: a file that is not there is refused and
// one that is no model says why, unknown ids answer Failed, and, with a real model and a voice that speaks to it, what is
// said is written down, silence is known for what it is, a short piece is read too, and a transcript can be cancelled. A
// multilingual model writes Japanese and Mandarin in their own language and finds which of the languages asked is
// spoken; a model of English alone writes English whatever it is asked.
//
// The tests that recognize read a whisper.cpp model from LUCIA_TEST_WHISPER and a Kokoro voice's voice_part.json from
// LUCIA_TEST_VOICE, and are skipped without them; those of Japanese and Mandarin also want a multilingual model and a voice
// that speaks both. They run on the processor unless LUCIA_TEST_WHISPER_GPU is set.
#include "AssetCore/GUID.h"
#include "Core/Engine.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"
#include "scripting/Speech.script.gen.h"
#include "scripting/Transcription.script.gen.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <numbers>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

using namespace GameEngine;
using namespace GameEngine::Transcription::Script;
namespace fs = std::filesystem;

namespace
{

const GE_Transcription_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_Transcription_GetInterface(GE_Transcription_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_Transcription_Table_v1));
    return *static_cast<const GE_Transcription_Table_v1*>(table);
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

uint64_t Open(std::string_view model)
{
    uint64_t id = 99;
    EXPECT_EQ(Table().OpenRecognizer(model.data(), static_cast<int32_t>(model.size()), std::getenv("LUCIA_TEST_WHISPER_GPU") != nullptr ? 1 : 0, &id),
              GE_Result_Ok);
    return id;
}

RecognizerState State(uint64_t recognizer)
{
    RecognizerState state = RecognizerState::Loading;
    EXPECT_EQ(Table().GetRecognizerState(recognizer, &state), GE_Result_Ok);
    return state;
}

uint64_t Ask(uint64_t recognizer, const std::vector<std::int16_t>& samples, std::string_view prompt = {}, std::string_view language = "en")
{
    uint64_t id = 99;
    EXPECT_EQ(Table().Recognize(recognizer, samples.data(), static_cast<int32_t>(samples.size()), language.data(),
                                static_cast<int32_t>(language.size()), prompt.data(), static_cast<int32_t>(prompt.size()), &id),
              GE_Result_Ok);
    return id;
}

TranscriptState Made(uint64_t transcript)
{
    TranscriptState state = TranscriptState::Queued;
    EXPECT_EQ(Table().GetTranscriptState(transcript, &state), GE_Result_Ok);
    return state;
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

bool Final(TranscriptState state)
{
    return state == TranscriptState::Done || state == TranscriptState::Failed || state == TranscriptState::Cancelled;
}

// Small letters and digits, with single spaces.
std::string Plain(std::string_view text)
{
    std::string plain;
    for (const char c : text)
    {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0)
            plain += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        else if (c == ' ' && !plain.empty() && plain.back() != ' ')
            plain += ' ';
    }
    return plain;
}

class TranscriptionScriptApiTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        m_PreviousCwd = fs::current_path();
        m_Root = fs::temp_directory_path() / ("transcription-script-" + GUID::Generate().ToString());
        fs::create_directories(m_Root / "Assets");
        ScriptsConfig scripts{};
        scripts.disableClr = true;
        scripts.enableHotReload = false;
        scripts.enableAsyncHotReload = false;
        scripts.enableAutoProjectGeneration = false;
        EngineCore::GetInstance().SetScriptsConfig(scripts);
        ApplicationConfig config{};
        config.Name = "TranscriptionScriptApiTest";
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

// With the model of LUCIA_TEST_WHISPER and the voice of LUCIA_TEST_VOICE, loaded.
class ARecognizerHears : public TranscriptionScriptApiTest
{
  protected:
    void SetUp() override
    {
        const char* model = std::getenv("LUCIA_TEST_WHISPER");
        const char* voice = std::getenv("LUCIA_TEST_VOICE");
        if (model == nullptr || voice == nullptr)
            GTEST_SKIP() << "LUCIA_TEST_WHISPER and LUCIA_TEST_VOICE are not set";
        TranscriptionScriptApiTest::SetUp();
        m_Recognizer = Open(model);
        ASSERT_NE(m_Recognizer, 0u);
        ASSERT_TRUE(WaitUntil([&] { return State(m_Recognizer) != RecognizerState::Loading; }));
        ASSERT_EQ(State(m_Recognizer), RecognizerState::Ready) << Text(Table().RecognizerError, m_Recognizer);
        ASSERT_EQ(SpeechTable().OpenVoice(voice, static_cast<int32_t>(std::string_view(voice).size()), Speech::Script::SpeechDevice::Processor, &m_Voice),
                  GE_Result_Ok);
    }

    void TearDown() override
    {
        if (m_Voice != 0)
            SpeechTable().CloseVoice(m_Voice);
        if (m_Recognizer != 0)
        {
            EXPECT_EQ(Table().CloseRecognizer(m_Recognizer), GE_Result_Ok);
            EXPECT_EQ(State(m_Recognizer), RecognizerState::Failed);
        }
        TranscriptionScriptApiTest::TearDown();
    }

    // A text said by the voice, at 16 kHz.
    std::vector<std::int16_t> Said(std::string_view text)
    {
        uint64_t speech = 0;
        EXPECT_EQ(SpeechTable().Say(m_Voice, text.data(), static_cast<int32_t>(text.size()), 1.0f, &speech), GE_Result_Ok);
        Speech::Script::SpeechState state = Speech::Script::SpeechState::Queued;
        EXPECT_TRUE(WaitUntil(
            [&]
            {
                SpeechTable().GetSpeechState(speech, &state);
                return state == Speech::Script::SpeechState::Done || state == Speech::Script::SpeechState::Failed;
            }));
        EXPECT_EQ(state, Speech::Script::SpeechState::Done);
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

    std::string Written(const std::vector<std::int16_t>& samples, std::string_view prompt = {})
    {
        return Plain(WrittenIn(samples, "en", prompt).first);
    }

    // The text, as it is written, and the language it is written in.
    std::pair<std::string, std::string> WrittenIn(const std::vector<std::int16_t>& samples, std::string_view language, std::string_view prompt = {})
    {
        const uint64_t transcript = Ask(m_Recognizer, samples, prompt, language);
        EXPECT_TRUE(WaitUntil([&] { return Final(Made(transcript)); }));
        EXPECT_EQ(Made(transcript), TranscriptState::Done) << Text(Table().TranscriptError, transcript);
        const std::string details = Text(Table().TranscriptInfo, transcript);
        std::cout << "    " << Text(Table().TranscriptText, transcript) << "  " << details << "\n";
        const std::size_t at = details.find("\"language\":\"");
        const std::string written = at == std::string::npos ? std::string() : details.substr(at + 12, details.find('"', at + 12) - at - 12);
        return {Text(Table().TranscriptText, transcript), written};
    }

    bool Multilingual() const
    {
        return Text(Table().RecognizerInfo, m_Recognizer).find("\"multilingual\":true") != std::string::npos;
    }

    // Whether the voice speaks the language, now set.
    bool Speaks(std::string_view language)
    {
        std::uint8_t set = 0;
        SpeechTable().SetVoiceLanguage(m_Voice, language.data(), static_cast<int32_t>(language.size()), &set);
        return set == 1;
    }

    uint64_t m_Recognizer = 0;
    uint64_t m_Voice = 0;
};
} // namespace

TEST_F(TranscriptionScriptApiTest, AFileThatIsNotThereIsRefusedAndOneThatIsNoModelSaysWhy)
{
    EXPECT_EQ(Open((m_Root / "nope.bin").string()), 0u);
    const fs::path broken = m_Root / "broken.bin";
    std::ofstream(broken) << "not a model";
    const uint64_t recognizer = Open(broken.string());
    ASSERT_NE(recognizer, 0u);
    ASSERT_TRUE(WaitUntil([&] { return State(recognizer) != RecognizerState::Loading; }));
    EXPECT_EQ(State(recognizer), RecognizerState::Failed);
    EXPECT_NE(Text(Table().RecognizerError, recognizer).find("broken.bin"), std::string::npos);
    EXPECT_EQ(Made(Ask(recognizer, std::vector<std::int16_t>(16000))), TranscriptState::Failed);
    EXPECT_EQ(Table().CloseRecognizer(recognizer), GE_Result_Ok);
}

TEST_F(TranscriptionScriptApiTest, UnknownIdsAnswerNothing)
{
    EXPECT_EQ(State(12345), RecognizerState::Failed);
    EXPECT_EQ(Text(Table().RecognizerError, 12345), "no such recognizer");
    EXPECT_EQ(Ask(12345, std::vector<std::int16_t>(16000)), 0u);
    EXPECT_EQ(Made(12345), TranscriptState::Failed);
    EXPECT_EQ(Text(Table().TranscriptError, 12345), "no such transcript");
    EXPECT_EQ(Table().CancelTranscript(12345), GE_Result_Ok);
    EXPECT_EQ(Table().ReleaseTranscript(12345), GE_Result_Ok);
    EXPECT_EQ(Table().CloseRecognizer(12345), GE_Result_Ok);
}

TEST_F(ARecognizerHears, WhatIsSaidIsWrittenDown)
{
    EXPECT_EQ(Written(Said("What is the weather like tomorrow morning?")), "what is the weather like tomorrow morning");
    EXPECT_EQ(Written(Said("Please remind me to call my sister.")), "please remind me to call my sister");
    EXPECT_EQ(Written(Said("Hello!")), "hello") << "a piece shorter than a second";
    EXPECT_NE(Written(Said("Tomomaru, can you dance for me?"), "Tomomaru").find("can you dance for me"), std::string::npos);
}

TEST_F(ARecognizerHears, AModelOfEnglishAloneWritesEnglishWhateverItIsAsked)
{
    if (Multilingual())
        GTEST_SKIP() << "the model of LUCIA_TEST_WHISPER is multilingual";
    const std::vector<std::int16_t> samples = Said("What is the weather like tomorrow morning?");
    for (const std::string_view language : {"ja", "auto", "en,ja,zh"})
    {
        const auto [text, written] = WrittenIn(samples, language);
        EXPECT_EQ(Plain(text), "what is the weather like tomorrow morning") << language;
        EXPECT_EQ(written, "en") << language;
    }
}

TEST_F(ARecognizerHears, JapaneseAndMandarinAreWrittenInTheirOwnLanguage)
{
    if (!Multilingual())
        GTEST_SKIP() << "the model of LUCIA_TEST_WHISPER is for English alone";
    const std::string english = WrittenIn(Said("What is the weather like tomorrow morning?"), "en,ja,zh").second;
    EXPECT_EQ(english, "en");
    if (!Speaks("ja") || !Speaks("zh"))
        GTEST_SKIP() << "the voice of LUCIA_TEST_VOICE speaks no Japanese or Mandarin";

    ASSERT_TRUE(Speaks("ja"));
    const std::vector<std::int16_t> japanese = Said("今日はいい天気ですね。");
    const auto [fixed, fixedLanguage] = WrittenIn(japanese, "ja");
    EXPECT_NE(fixed.find("天気"), std::string::npos) << fixed;
    EXPECT_EQ(fixedLanguage, "ja");
    const auto [found, foundLanguage] = WrittenIn(japanese, "en,ja,zh");
    EXPECT_NE(found.find("天気"), std::string::npos) << found;
    EXPECT_EQ(foundLanguage, "ja");

    ASSERT_TRUE(Speaks("zh"));
    // Small models may write Traditional characters (天氣) for Mandarin: the words checked are the same in both.
    const std::vector<std::int16_t> mandarin = Said("今天天气真好。");
    const auto [chinese, chineseLanguage] = WrittenIn(mandarin, "en,ja,zh");
    EXPECT_NE(chinese.find("今天"), std::string::npos) << chinese;
    EXPECT_EQ(chineseLanguage, "zh");
    EXPECT_EQ(WrittenIn(mandarin, "en,ja").second, "en") << "a language that was not asked for is written in the first";
}

TEST_F(ARecognizerHears, SilenceIsNotSpeech)
{
    const uint64_t transcript = Ask(m_Recognizer, std::vector<std::int16_t>(32000, 0));
    ASSERT_TRUE(WaitUntil([&] { return Final(Made(transcript)); }));
    const std::string details = Text(Table().TranscriptInfo, transcript);
    EXPECT_TRUE(Text(Table().TranscriptText, transcript).empty() || details.find("\"no_speech\":0.") == std::string::npos ||
                details.find("\"no_speech\":0.0") == std::string::npos)
        << Text(Table().TranscriptText, transcript) << details;
    EXPECT_EQ(Table().ReleaseTranscript(transcript), GE_Result_Ok);
    EXPECT_EQ(Made(transcript), TranscriptState::Failed) << "a released transcript is forgotten";
}

TEST_F(ARecognizerHears, AWaitingTranscriptCanBeCancelled)
{
    const std::vector<std::int16_t> samples = Said("This is a sentence that takes the recognizer a little while to write down.");
    const uint64_t first = Ask(m_Recognizer, samples);
    const uint64_t second = Ask(m_Recognizer, samples);
    EXPECT_EQ(Table().CancelTranscript(second), GE_Result_Ok);
    EXPECT_EQ(Made(second), TranscriptState::Cancelled);
    ASSERT_TRUE(WaitUntil([&] { return Final(Made(first)); }));
    EXPECT_EQ(Made(first), TranscriptState::Done);
    EXPECT_EQ(Made(second), TranscriptState::Cancelled);
}
