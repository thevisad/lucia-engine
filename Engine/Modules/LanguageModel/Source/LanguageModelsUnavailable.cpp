// The LanguageModels script API where llama.cpp is not built (the web and mobile Players for now): it opens no model,
// and says why.
#include "LanguageModel/LanguageModelsScriptApi.h"

namespace GameEngine::LanguageModel
{

namespace
{
constexpr const char* kUnavailable = "on-device language models are not available on this platform";
}

std::uint64_t OpenModel(std::string_view, std::string_view, std::uint32_t, std::uint32_t)
{
    return 0;
}

ModelState GetModelState(std::uint64_t)
{
    return ModelState::Failed;
}

std::string ModelError(std::uint64_t)
{
    return kUnavailable;
}

bool SetProjector(std::uint64_t, std::uint32_t, std::string_view)
{
    return false;
}

bool Sees(std::uint64_t, std::uint32_t)
{
    return false;
}

std::uint64_t AddPicture(std::span<const std::uint8_t>, std::int32_t, std::int32_t)
{
    return 0;
}

void ReleasePicture(std::uint64_t)
{
}

std::uint64_t StartPictureReply(std::uint64_t, std::string_view, std::span<const std::uint64_t>, std::uint32_t, std::string_view, std::uint32_t, float)
{
    return 0;
}

std::uint64_t StartReply(std::uint64_t, std::string_view, std::string_view, std::uint32_t, float)
{
    return 0;
}

ReplyState GetReplyState(std::uint64_t)
{
    return ReplyState::Failed;
}

std::string ReplyText(std::uint64_t)
{
    return {};
}

std::string ReplyError(std::uint64_t)
{
    return kUnavailable;
}

std::string ReplyInfo(std::uint64_t)
{
    return R"({"prompt_tokens":0,"cached_tokens":0,"generated_tokens":0,"prompt_ms":0,"generate_ms":0})";
}

void CancelReply(std::uint64_t)
{
}

void ReleaseReply(std::uint64_t)
{
}

void CloseAll()
{
}

void CloseModel(std::uint64_t)
{
}

} // namespace GameEngine::LanguageModel
