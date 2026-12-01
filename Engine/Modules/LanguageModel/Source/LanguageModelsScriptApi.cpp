#include "LanguageModel/LanguageModelsScriptApi.h"

#include "LanguageModel/LanguageModel.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace GameEngine::LanguageModel
{

namespace
{

// The open models by id, and which model each reply belongs to. Calls come from any thread.
struct Registry
{
    std::mutex lock;
    std::uint64_t nextModel = 1;
    std::unordered_map<std::uint64_t, std::shared_ptr<Model>> models;
    std::unordered_map<std::uint64_t, std::uint64_t> replyModel;
    std::uint64_t nextPicture = 1;
    std::unordered_map<std::uint64_t, std::shared_ptr<const Picture>> pictures;

    std::shared_ptr<Model> FindModel(std::uint64_t id)
    {
        std::lock_guard guard(lock);
        const auto it = models.find(id);
        return it != models.end() ? it->second : nullptr;
    }

    std::shared_ptr<Model> FindReplyModel(std::uint64_t reply)
    {
        std::lock_guard guard(lock);
        const auto owner = replyModel.find(reply);
        if (owner == replyModel.end())
            return nullptr;
        const auto it = models.find(owner->second);
        return it != models.end() ? it->second : nullptr;
    }
};

Registry& Open()
{
    static Registry registry;
    return registry;
}

// The messages of a request, or why they are refused.
bool ReadMessages(std::string_view text, std::vector<Message>& messages, std::string& why)
{
    nlohmann::json parsed = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (!parsed.is_array() || parsed.empty())
    {
        why = "messages is not a JSON array of {\"role\", \"content\"}";
        return false;
    }
    for (const nlohmann::json& message : parsed)
    {
        if (!message.is_object() || !message.contains("role") || !message["role"].is_string() || !message.contains("content") ||
            !message["content"].is_string())
        {
            why = "every message needs a \"role\" and a \"content\" string";
            return false;
        }
        messages.push_back({message["role"].get<std::string>(), message["content"].get<std::string>()});
    }
    return true;
}

} // namespace

std::uint64_t OpenModel(std::string_view modelPath, std::string_view adapterPath, std::uint32_t contextTokens,
                        std::uint32_t threads)
{
    std::error_code ec;
    if (modelPath.empty() || !std::filesystem::is_regular_file(std::filesystem::path(modelPath), ec))
        return 0;
    if (!adapterPath.empty() && !std::filesystem::is_regular_file(std::filesystem::path(adapterPath), ec))
        return 0;
    ModelOptions options;
    options.modelPath = std::string(modelPath);
    options.adapterPath = std::string(adapterPath);
    options.contextTokens = contextTokens;
    options.threads = threads;
    std::shared_ptr<Model> model = Model::Open(options);
    Registry& registry = Open();
    std::lock_guard guard(registry.lock);
    const std::uint64_t id = registry.nextModel++;
    registry.models.emplace(id, std::move(model));
    return id;
}

ModelState GetModelState(std::uint64_t model)
{
    const std::shared_ptr<Model> found = Open().FindModel(model);
    return found ? found->State() : ModelState::Failed;
}

std::string ModelError(std::uint64_t model)
{
    const std::shared_ptr<Model> found = Open().FindModel(model);
    return found ? found->Error() : std::string("no such model");
}

bool SetProjector(std::uint64_t model, std::uint32_t index, std::string_view projectorPath)
{
    const std::shared_ptr<Model> found = Open().FindModel(model);
    std::error_code ec;
    if (!found || index >= Model::kProjectors || projectorPath.empty() || !std::filesystem::is_regular_file(std::filesystem::path(projectorPath), ec))
        return false;
    found->SetProjector(index, std::string(projectorPath));
    return true;
}

bool Sees(std::uint64_t model, std::uint32_t index)
{
    const std::shared_ptr<Model> found = Open().FindModel(model);
    return found && found->Sees(index);
}

std::uint64_t AddPicture(std::span<const std::uint8_t> pixels, std::int32_t width, std::int32_t height)
{
    if (width <= 0 || height <= 0 || pixels.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u)
        return 0;
    auto picture = std::make_shared<Picture>();
    picture->width = static_cast<std::uint32_t>(width);
    picture->height = static_cast<std::uint32_t>(height);
    picture->pixels.assign(pixels.begin(), pixels.end());
    Registry& registry = Open();
    std::lock_guard guard(registry.lock);
    const std::uint64_t id = registry.nextPicture++;
    registry.pictures.emplace(id, std::move(picture));
    return id;
}

void ReleasePicture(std::uint64_t picture)
{
    Registry& registry = Open();
    std::lock_guard guard(registry.lock);
    registry.pictures.erase(picture);
}

std::uint64_t StartPictureReply(std::uint64_t model, std::string_view messages, std::span<const std::uint64_t> pictures,
                                std::uint32_t projector, std::string_view grammar, std::uint32_t maxTokens, float temperature)
{
    const std::shared_ptr<Model> found = Open().FindModel(model);
    if (!found)
        return 0;
    ReplyRequest request;
    request.grammar = std::string(grammar);
    request.maxTokens = maxTokens;
    request.temperature = temperature;
    request.projector = projector;
    std::string why;
    Registry& registry = Open();
    {
        std::lock_guard guard(registry.lock);
        for (const std::uint64_t picture : pictures)
        {
            const auto at = registry.pictures.find(picture);
            if (at == registry.pictures.end())
            {
                why = "no such picture";
                break;
            }
            request.pictures.push_back(at->second);
        }
    }
    const bool good = why.empty() && ReadMessages(messages, request.messages, why);
    const std::uint64_t reply = good ? found->StartReply(std::move(request)) : found->RefuseReply(why);
    std::lock_guard guard(registry.lock);
    registry.replyModel.emplace(reply, model);
    return reply;
}

std::uint64_t StartReply(std::uint64_t model, std::string_view messages, std::string_view grammar, std::uint32_t maxTokens,
                         float temperature)
{
    return StartPictureReply(model, messages, {}, 0, grammar, maxTokens, temperature);
}

ReplyState GetReplyState(std::uint64_t reply)
{
    const std::shared_ptr<Model> model = Open().FindReplyModel(reply);
    return model ? model->GetReplyState(reply) : ReplyState::Failed;
}

std::string ReplyText(std::uint64_t reply)
{
    const std::shared_ptr<Model> model = Open().FindReplyModel(reply);
    return model ? model->ReplyText(reply) : std::string();
}

std::string ReplyError(std::uint64_t reply)
{
    const std::shared_ptr<Model> model = Open().FindReplyModel(reply);
    return model ? model->ReplyError(reply) : std::string("no such reply");
}

std::string ReplyInfo(std::uint64_t reply)
{
    const std::shared_ptr<Model> model = Open().FindReplyModel(reply);
    const ReplyStats stats = model ? model->GetReplyStats(reply) : ReplyStats{};
    return std::format(R"({{"prompt_tokens":{},"cached_tokens":{},"generated_tokens":{},"prompt_ms":{:.1f},"generate_ms":{:.1f}}})",
                       stats.promptTokens, stats.cachedTokens, stats.generatedTokens, stats.promptMilliseconds,
                       stats.generateMilliseconds);
}

void CancelReply(std::uint64_t reply)
{
    if (const std::shared_ptr<Model> model = Open().FindReplyModel(reply))
        model->CancelReply(reply);
}

void ReleaseReply(std::uint64_t reply)
{
    const std::shared_ptr<Model> model = Open().FindReplyModel(reply);
    if (model)
        model->ReleaseReply(reply);
    Registry& registry = Open();
    std::lock_guard guard(registry.lock);
    registry.replyModel.erase(reply);
}

void CloseAll()
{
    Registry& registry = Open();
    decltype(registry.models) closing;
    {
        std::lock_guard guard(registry.lock);
        closing.swap(registry.models);
        registry.replyModel.clear();
        registry.pictures.clear();
    }
}

void CloseModel(std::uint64_t model)
{
    std::shared_ptr<Model> closing;
    {
        Registry& registry = Open();
        std::lock_guard guard(registry.lock);
        const auto it = registry.models.find(model);
        if (it == registry.models.end())
            return;
        closing = std::move(it->second);
        registry.models.erase(it);
        std::erase_if(registry.replyModel, [&](const auto& entry) { return entry.second == model; });
    }
    // The model's destructor stops its worker; it may finish the token it is on first. Outside the lock, so other
    // models' calls are not held up.
    closing.reset();
}

} // namespace GameEngine::LanguageModel
