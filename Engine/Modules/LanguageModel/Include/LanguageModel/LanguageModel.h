#pragma once

// On-device language models (llama.cpp, GGUF): a model loads on its own worker thread and answers replies there, in
// order, so nothing here blocks the caller. See docs/scripting/language-models.mdx; scripts reach it through the
// LanguageModels script API (LanguageModel/LanguageModelsScriptApi.h).

#include "LanguageModel/LanguageModelsScriptApi.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace GameEngine::LanguageModel
{

struct ModelOptions
{
    std::string modelPath;         // a GGUF model
    std::string adapterPath;       // a GGUF LoRA adapter for it, or empty
    float adapterScale = 1.0f;
    std::uint32_t contextTokens = 4096;
    std::uint32_t threads = 0;     // 0: half the hardware threads, 1..8
    // Run the model on a dedicated GPU when there is one with room for it (llama.cpp's Vulkan backend, any vendor), else
    // on the CPU. An integrated GPU is never used: it writes more slowly than the CPU. GE_LANGUAGE_MODEL_GPU=0 in the
    // environment keeps every model on the CPU.
    bool gpu = true;
};

/// A picture for a model that sees: rows of 8-bit red, green and blue from the top left.
struct Picture
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
};

struct Message
{
    std::string role;    // "system", "user" or "assistant"
    std::string content;
};

struct ReplyRequest
{
    std::vector<Message> messages; // formatted with the model's own chat template
    // One for each marker (<__media__>) in the messages, in order; the model then needs its projector.
    std::vector<std::shared_ptr<const Picture>> pictures;
    std::uint32_t projector = 0;   // which of the model's projectors reads them
    std::string grammar;           // GBNF with a "root" rule, or empty for free text
    std::uint32_t maxTokens = 256;
    float temperature = 0.7f;
    float topP = 0.95f;
    std::uint32_t seed = 0xFFFFFFFF; // the default: a new seed each reply
};

/// How a reply went, for logs and tuning.
struct ReplyStats
{
    std::int32_t promptTokens = 0;
    std::int32_t cachedTokens = 0;    // of promptTokens, those reused from the previous reply's prompt
    std::int32_t generatedTokens = 0;
    double promptMilliseconds = 0;
    double generateMilliseconds = 0;
};

/// A GGUF model and its context, loaded on a worker thread that then writes replies one at a time. The processed
/// prompt is kept between replies, so a conversation that grows by a turn re-reads only the new turn (and a fixed
/// system prompt is read once). All members are thread-safe.
class Model
{
public:
    /// Starts loading and returns at once. The model is Loading until its worker has it (or Failed).
    static std::shared_ptr<Model> Open(const ModelOptions& options);
    ~Model();
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    ModelState State() const;
    std::string Error() const;

    /// How many projectors a model may have: they cut pictures differently, one tile for a face, many for a screen.
    static constexpr std::uint32_t kProjectors = 4;
    /// Gives the model a vision projector (a GGUF mmproj file made for it), loaded on the worker once the model is.
    void SetProjector(std::uint32_t index, std::string path);
    /// Whether the model has loaded the projector, and sees with it.
    bool Sees(std::uint32_t index) const;
    /// Queues a reply and returns its id (never 0). It runs once the model is ready, after the replies before it.
    std::uint64_t StartReply(ReplyRequest request);
    /// Records a request refused before it reached the model: a reply that is Failed at once, with `why` as its error.
    std::uint64_t RefuseReply(std::string why);
    ReplyState GetReplyState(std::uint64_t reply) const;
    /// The text so far: complete once the state is Done. Empty for an unknown reply.
    std::string ReplyText(std::uint64_t reply) const;
    std::string ReplyError(std::uint64_t reply) const;
    ReplyStats GetReplyStats(std::uint64_t reply) const;
    /// Stops a queued or running reply; its text so far is kept.
    void CancelReply(std::uint64_t reply);
    /// Forgets a finished reply (a running one is cancelled first).
    void ReleaseReply(std::uint64_t reply);
    bool HasReply(std::uint64_t reply) const;

private:
    struct Impl;
    explicit Model(const ModelOptions& options);
    std::unique_ptr<Impl> m_Impl;
};

} // namespace GameEngine::LanguageModel
