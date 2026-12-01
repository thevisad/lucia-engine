// The LanguageModels script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/LanguageModels.g.cs), on a headless engine: files that are not there or not
// models are refused, unknown ids answer Failed, and, with a real GGUF model, a model loads in the background, replies
// stay inside their grammar, a repeated prompt is read from the cache, a reply can be cancelled and the next one still
// runs, maxTokens bounds a reply, refused requests fail with their reason, and closing forgets the model.
//
// A model that sees (LUCIA_TEST_VISION_MODEL and its LUCIA_TEST_VISION_PROJECTOR) tells what a picture shows, and says why
// when it has no projector or a marker is missing.
//
// The tests that need a model read its path from LUCIA_TEST_LANGUAGE_MODEL (a chat model in GGUF, such as a small
// instruct model at Q4_K_M) and are skipped without it.
#include "AssetCore/GUID.h"
#include "Core/Application.h"
#include "Core/Engine.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"
#include "scripting/LanguageModels.script.gen.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <regex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace GameEngine;
using GameEngine::LanguageModel::ModelState;
using GameEngine::LanguageModel::ReplyState;
namespace fs = std::filesystem;

namespace
{

const GE_LanguageModels_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_LanguageModels_GetInterface(GE_LanguageModels_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_LanguageModels_Table_v1));
    return *static_cast<const GE_LanguageModels_Table_v1*>(table);
}

uint64_t Open(std::string_view model, std::string_view adapter = {}, uint32_t context = 2048)
{
    uint64_t id = 99;
    EXPECT_EQ(Table().OpenModel(model.data(), static_cast<int32_t>(model.size()), adapter.data(), static_cast<int32_t>(adapter.size()),
                                context, 8, &id),
              GE_Result_Ok);
    return id;
}

ModelState State(uint64_t model)
{
    ModelState state = ModelState::Loading;
    EXPECT_EQ(Table().GetModelState(model, &state), GE_Result_Ok);
    return state;
}

using TextCall = GE_Result(GE_CDECL*)(std::uint64_t, char*, std::int32_t, std::int32_t*);

std::string Text(TextCall call, uint64_t id)
{
    std::string text(4096, '\0');
    int32_t length = 0;
    EXPECT_EQ(call(id, text.data(), static_cast<int32_t>(text.size()), &length), GE_Result_Ok);
    if (length > static_cast<int32_t>(text.size()))
    {
        text.resize(static_cast<std::size_t>(length));
        EXPECT_EQ(call(id, text.data(), length, &length), GE_Result_Ok);
    }
    text.resize(static_cast<std::size_t>(length));
    return text;
}

uint64_t Start(uint64_t model, std::string_view messages, std::string_view grammar, uint32_t maxTokens)
{
    uint64_t reply = 99;
    EXPECT_EQ(Table().StartReply(model, messages.data(), static_cast<int32_t>(messages.size()), grammar.data(),
                                 static_cast<int32_t>(grammar.size()), maxTokens, 0.7f, &reply),
              GE_Result_Ok);
    return reply;
}

ReplyState Reply(uint64_t reply)
{
    ReplyState state = ReplyState::Queued;
    EXPECT_EQ(Table().GetReplyState(reply, &state), GE_Result_Ok);
    return state;
}

bool WaitUntil(const std::function<bool()>& done, std::chrono::seconds limit = std::chrono::seconds(180))
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!done())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

bool Final(ReplyState state)
{
    return state == ReplyState::Done || state == ReplyState::Failed || state == ReplyState::Cancelled;
}

// "key":number from ReplyInfo's JSON.
double Info(uint64_t reply, std::string_view key)
{
    const std::string info = Text(Table().ReplyInfo, reply);
    std::smatch match;
    const std::regex pattern("\"" + std::string(key) + "\":([0-9.]+)");
    return std::regex_search(info, match, pattern) ? std::stod(match[1]) : -1;
}

constexpr std::string_view kGreeting =
    R"([{"role":"system","content":"You are Tomomaru, a cute round desktop pet. Answer in one short sentence."},)"
    R"({"role":"user","content":"Hi! Who are you?"}])";
constexpr std::string_view kSayGrammar = R"(root ::= "{\"say\":\"" [A-Za-z ,.!'?]{1,80} "\"}")";

class LanguageModelsScriptApiTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        m_PreviousCwd = fs::current_path();
        m_Root = fs::temp_directory_path() / ("language-models-" + GUID::Generate().ToString());
        fs::create_directories(m_Root / "Assets");
        ScriptsConfig scripts{};
        scripts.disableClr = true;
        scripts.enableHotReload = false;
        scripts.enableAsyncHotReload = false;
        scripts.enableAutoProjectGeneration = false;
        EngineCore::GetInstance().SetScriptsConfig(scripts);
        ApplicationConfig config{};
        config.Name = "LanguageModelsScriptApiTest";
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

    // The test model, or skip.
    std::string ModelPath()
    {
        const char* path = std::getenv("LUCIA_TEST_LANGUAGE_MODEL");
        std::error_code ec;
        if (path == nullptr || !fs::is_regular_file(path, ec))
            return {};
        return path;
    }

    fs::path m_PreviousCwd;
    fs::path m_Root;
};

#define REQUIRE_MODEL(path)                                                                                                 \
    const std::string path = ModelPath();                                                                                   \
    if (path.empty())                                                                                                       \
    GTEST_SKIP() << "set LUCIA_TEST_LANGUAGE_MODEL to a GGUF chat model to run this test"

} // namespace

TEST_F(LanguageModelsScriptApiTest, FilesThatAreNotThereOrNotModelsAreRefused)
{
    EXPECT_EQ(Open((m_Root / "nope.gguf").string()), 0u);
    const fs::path text = m_Root / "notes.gguf";
    std::ofstream(text) << "not a model";
    EXPECT_EQ(Open(text.string(), (m_Root / "missing-adapter.gguf").string()), 0u) << "a missing adapter is refused too";

    const uint64_t model = Open(text.string());
    ASSERT_NE(model, 0u);
    ASSERT_TRUE(WaitUntil([&] { return State(model) != ModelState::Loading; }, std::chrono::seconds(30)));
    EXPECT_EQ(State(model), ModelState::Failed);
    EXPECT_NE(Text(Table().ModelError, model).find("cannot load"), std::string::npos) << Text(Table().ModelError, model);
    const uint64_t reply = Start(model, kGreeting, {}, 8);
    ASSERT_TRUE(WaitUntil([&] { return Final(Reply(reply)); }, std::chrono::seconds(10)));
    EXPECT_EQ(Reply(reply), ReplyState::Failed) << "a model that did not load fails its replies";
    EXPECT_EQ(Table().CloseModel(model), GE_Result_Ok);
}

TEST_F(LanguageModelsScriptApiTest, UnknownIdsAnswerFailed)
{
    EXPECT_EQ(State(999), ModelState::Failed);
    EXPECT_EQ(Text(Table().ModelError, 999), "no such model");
    EXPECT_EQ(Start(999, kGreeting, {}, 8), 0u);
    EXPECT_EQ(Reply(12345), ReplyState::Failed);
    EXPECT_EQ(Text(Table().ReplyError, 12345), "no such reply");
    EXPECT_EQ(Text(Table().ReplyText, 12345), "");
}

TEST_F(LanguageModelsScriptApiTest, AModelAnswersInsideItsGrammarAndReadsARepeatedPromptFromItsCache)
{
    REQUIRE_MODEL(path);
    const uint64_t model = Open(path);
    ASSERT_NE(model, 0u);
    EXPECT_EQ(State(model), ModelState::Loading) << "it loads in the background";
    ASSERT_TRUE(WaitUntil([&] { return State(model) != ModelState::Loading; })) << "still loading";
    ASSERT_EQ(State(model), ModelState::Ready) << Text(Table().ModelError, model);

    const uint64_t first = Start(model, kGreeting, kSayGrammar, 64);
    ASSERT_TRUE(WaitUntil([&] { return Final(Reply(first)); }));
    ASSERT_EQ(Reply(first), ReplyState::Done) << Text(Table().ReplyError, first);
    const std::string text = Text(Table().ReplyText, first);
    EXPECT_TRUE(std::regex_match(text, std::regex(R"(\{"say":"[A-Za-z ,.!'?]{1,80}"\})"))) << text;
    EXPECT_GT(Info(first, "prompt_tokens"), 10);
    EXPECT_GE(Info(first, "generated_tokens"), 3);

    const uint64_t second = Start(model, kGreeting, kSayGrammar, 64);
    ASSERT_TRUE(WaitUntil([&] { return Final(Reply(second)); }));
    ASSERT_EQ(Reply(second), ReplyState::Done) << Text(Table().ReplyError, second);
    EXPECT_EQ(Info(second, "cached_tokens"), Info(second, "prompt_tokens") - 1) << "all but the last prompt token reused";
    EXPECT_LT(Info(second, "prompt_ms"), Info(first, "prompt_ms"));

    EXPECT_EQ(Table().ReleaseReply(first), GE_Result_Ok);
    EXPECT_EQ(Reply(first), ReplyState::Failed) << "a released reply is forgotten";
    EXPECT_EQ(Table().CloseModel(model), GE_Result_Ok);
}

TEST_F(LanguageModelsScriptApiTest, AReplyCanBeCancelledAndMaxTokensBoundsOne)
{
    REQUIRE_MODEL(path);
    const uint64_t model = Open(path);
    ASSERT_TRUE(WaitUntil([&] { return State(model) == ModelState::Ready; })) << Text(Table().ModelError, model);

    constexpr std::string_view story = R"([{"role":"user","content":"Tell me a long story about a sprout."}])";
    const uint64_t longReply = Start(model, story, {}, 400);
    ASSERT_TRUE(WaitUntil([&] { return !Text(Table().ReplyText, longReply).empty(); }));
    EXPECT_EQ(Table().CancelReply(longReply), GE_Result_Ok);
    ASSERT_TRUE(WaitUntil([&] { return Final(Reply(longReply)); }, std::chrono::seconds(10)));
    EXPECT_EQ(Reply(longReply), ReplyState::Cancelled);
    EXPECT_LT(Info(longReply, "generated_tokens"), 400);
    EXPECT_FALSE(Text(Table().ReplyText, longReply).empty()) << "the text so far is kept";

    const uint64_t shortReply = Start(model, story, {}, 6);
    ASSERT_TRUE(WaitUntil([&] { return Final(Reply(shortReply)); }));
    EXPECT_EQ(Reply(shortReply), ReplyState::Done) << "the next reply still runs";
    EXPECT_LE(Info(shortReply, "generated_tokens"), 6);
    EXPECT_EQ(Table().CloseModel(model), GE_Result_Ok);
}

TEST_F(LanguageModelsScriptApiTest, RefusedRequestsFailWithTheirReasonAndClosingForgetsTheModel)
{
    REQUIRE_MODEL(path);
    const uint64_t model = Open(path, {}, 1024);
    ASSERT_TRUE(WaitUntil([&] { return State(model) == ModelState::Ready; })) << Text(Table().ModelError, model);

    const uint64_t notJson = Start(model, "not json", {}, 8);
    ASSERT_NE(notJson, 0u);
    EXPECT_EQ(Reply(notJson), ReplyState::Failed);
    EXPECT_NE(Text(Table().ReplyError, notJson).find("JSON array"), std::string::npos) << Text(Table().ReplyError, notJson);

    const uint64_t badGrammar = Start(model, kGreeting, "root ::= (", 8);
    ASSERT_TRUE(WaitUntil([&] { return Final(Reply(badGrammar)); }));
    EXPECT_EQ(Reply(badGrammar), ReplyState::Failed);
    EXPECT_NE(Text(Table().ReplyError, badGrammar).find("grammar"), std::string::npos) << Text(Table().ReplyError, badGrammar);

    const uint64_t tooLong = Start(model, kGreeting, {}, 5000);
    ASSERT_TRUE(WaitUntil([&] { return Final(Reply(tooLong)); }));
    EXPECT_EQ(Reply(tooLong), ReplyState::Failed);
    EXPECT_NE(Text(Table().ReplyError, tooLong).find("do not fit"), std::string::npos) << Text(Table().ReplyError, tooLong);

    EXPECT_EQ(Table().CloseModel(model), GE_Result_Ok);
    EXPECT_EQ(State(model), ModelState::Failed);
    EXPECT_EQ(Text(Table().ModelError, model), "no such model");
    EXPECT_EQ(Reply(tooLong), ReplyState::Failed);
    EXPECT_EQ(Text(Table().ReplyError, tooLong), "no such reply") << "its replies are forgotten";
}

TEST_F(LanguageModelsScriptApiTest, PicturesOfAWrongSizeAreRefusedAndUnknownModelsSeeNothing)
{
    uint64_t picture = 99;
    const std::vector<uint8_t> pixels(12, 200);
    EXPECT_EQ(Table().AddPicture(pixels.data(), 12, 2, 3, &picture), GE_Result_Ok);
    EXPECT_EQ(picture, 0u);
    EXPECT_EQ(Table().AddPicture(pixels.data(), 12, 2, 2, &picture), GE_Result_Ok);
    EXPECT_NE(picture, 0u);
    EXPECT_EQ(Table().ReleasePicture(picture), GE_Result_Ok);
    uint8_t yes = 9;
    EXPECT_EQ(Table().Sees(999, 0, &yes), GE_Result_Ok);
    EXPECT_EQ(yes, 0);
    EXPECT_EQ(Table().SetProjector(999, 0, "x", 1, &yes), GE_Result_Ok);
    EXPECT_EQ(yes, 0);
}

TEST_F(LanguageModelsScriptApiTest, AModelThatSeesTellsWhatAPictureShows)
{
    const char* modelPath = std::getenv("LUCIA_TEST_VISION_MODEL");
    const char* projectorPath = std::getenv("LUCIA_TEST_VISION_PROJECTOR");
    if (modelPath == nullptr || projectorPath == nullptr)
        GTEST_SKIP() << "set LUCIA_TEST_VISION_MODEL and LUCIA_TEST_VISION_PROJECTOR to run this test";
    const uint64_t model = Open(modelPath);
    ASSERT_NE(model, 0u);
    // A red square on white.
    constexpr int kSize = 384;
    std::vector<uint8_t> pixels(kSize * kSize * 3, 255);
    for (int y = 100; y < 284; ++y)
        for (int x = 100; x < 284; ++x)
        {
            pixels[static_cast<std::size_t>((y * kSize + x) * 3 + 1)] = 0;
            pixels[static_cast<std::size_t>((y * kSize + x) * 3 + 2)] = 0;
        }
    uint64_t picture = 0;
    ASSERT_EQ(Table().AddPicture(pixels.data(), static_cast<int32_t>(pixels.size()), kSize, kSize, &picture), GE_Result_Ok);
    ASSERT_NE(picture, 0u);
    const auto ask = [&](std::string_view messages)
    {
        uint64_t reply = 0;
        EXPECT_EQ(Table().StartPictureReply(model, messages.data(), static_cast<int32_t>(messages.size()), &picture, 1, 0, "", 0, 48, 0.1f, &reply),
                  GE_Result_Ok);
        EXPECT_TRUE(WaitUntil([&] { return Final(Reply(reply)); }));
        return reply;
    };
    constexpr std::string_view kAsk = R"([{"role":"user","content":"<__media__>\nWhat color is the square? Answer with one word."}])";
    const uint64_t blind = ask(kAsk);
    EXPECT_EQ(Reply(blind), ReplyState::Failed);
    EXPECT_NE(Text(Table().ReplyError, blind).find("no vision projector"), std::string::npos);

    uint8_t found = 0;
    ASSERT_EQ(Table().SetProjector(model, 0, projectorPath, static_cast<int32_t>(std::string_view(projectorPath).size()), &found), GE_Result_Ok);
    ASSERT_EQ(found, 1);
    ASSERT_TRUE(WaitUntil(
        [&]
        {
            uint8_t sees = 0;
            Table().Sees(model, 0, &sees);
            return sees == 1;
        }));
    const uint64_t first = ask(kAsk);
    ASSERT_EQ(Reply(first), ReplyState::Done) << Text(Table().ReplyError, first);
    std::string said = Text(Table().ReplyText, first);
    std::cout << "    " << said << "  " << Text(Table().ReplyInfo, first) << "\n";
    std::transform(said.begin(), said.end(), said.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    EXPECT_NE(said.find("red"), std::string::npos) << said;

    const uint64_t unmarked = ask(R"([{"role":"user","content":"What color is the square?"}])");
    EXPECT_EQ(Reply(unmarked), ReplyState::Failed);
    EXPECT_NE(Text(Table().ReplyError, unmarked).find("<__media__>"), std::string::npos) << Text(Table().ReplyError, unmarked);

    // Text after a picture is read as ever.
    const uint64_t text = Start(model, R"([{"role":"user","content":"Say hello."}])", "", 24);
    ASSERT_TRUE(WaitUntil([&] { return Final(Reply(text)); }));
    EXPECT_EQ(Reply(text), ReplyState::Done) << Text(Table().ReplyError, text);
    EXPECT_FALSE(Text(Table().ReplyText, text).empty());
    EXPECT_EQ(Table().ReleasePicture(picture), GE_Result_Ok);
    EXPECT_EQ(Table().CloseModel(model), GE_Result_Ok);
}
