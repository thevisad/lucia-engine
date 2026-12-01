#pragma once

// The LanguageModels script API: on-device language models for a game's scripts (docs/scripting/language-models.mdx).
// Every marked declaration is generated into the C# binding (LanguageModels); a native script calls the same
// functions. A model loads, and writes its replies, on its own worker thread: every call here returns at once, and
// may be made from any thread. The bodies are in this module (Source/LanguageModelsScriptApi.cpp), over the Model
// class (LanguageModel/LanguageModel.h).

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace GameEngine::LanguageModel
{

/// Where a model is: loading on its worker, ready for replies, or failed (ModelError says why).
// @ge-script
enum class ModelState : std::int32_t
{
    Loading = 0,
    Ready = 1,
    Failed = -1,
};

/// Where a reply is: waiting behind others, being written, finished, failed (ReplyError says why), or cancelled.
/// Done, Failed and Cancelled are final.
// @ge-script
enum class ReplyState : std::int32_t
{
    Queued = 0,
    Running = 1,
    Done = 2,
    Failed = -1,
    Cancelled = -2,
};

/// Starts loading the GGUF model at `modelPath`, with the GGUF LoRA adapter at `adapterPath` when it is not empty, and
/// returns its id at once: the model is Loading until its worker has it. `contextTokens` is how many tokens a reply's
/// prompt and text may hold together (0: 4096); `threads` how many CPU threads it computes on (0: half the hardware
/// threads, at most 8). Returns 0 when a file does not exist.
// @ge-script @ge-any-thread
std::uint64_t OpenModel(std::string_view modelPath, std::string_view adapterPath, std::uint32_t contextTokens,
                        std::uint32_t threads);

/// Where the model is; Failed for a model id that is not open.
// @ge-script @ge-any-thread
ModelState GetModelState(std::uint64_t model);

/// Why the model failed, or empty.
// @ge-script @ge-any-thread
std::string ModelError(std::uint64_t model);

/// Gives a model that sees a vision projector, a GGUF mmproj file made for it: loaded on the model's worker, before the next
/// reply. `index` (0 to 3) keeps several apart: one may read a picture as one tile, another a screen as many. Returns false
/// for a model id that is not open, an index past 3 or a file that does not exist.
// @ge-script @ge-any-thread
bool SetProjector(std::uint64_t model, std::uint32_t index, std::string_view projectorPath);

/// Whether the model has loaded the projector, and sees with it.
// @ge-script @ge-any-thread
bool Sees(std::uint64_t model, std::uint32_t index);

/// Keeps a picture for a reply, and returns its id (0 for a size that does not fit the bytes): rows of 8-bit red, green and
/// blue from the top left, copied. It is forgotten by ReleasePicture; a reply that was started with it keeps its own.
// @ge-script @ge-any-thread
std::uint64_t AddPicture(std::span<const std::uint8_t> pixels, std::int32_t width, std::int32_t height);

/// Forgets a picture.
// @ge-script @ge-any-thread
void ReleasePicture(std::uint64_t picture);

/// StartReply for a model that sees: `pictures` are ids from AddPicture, one for each marker `<__media__>` in the messages'
/// content, in order, read with the projector `projector`. The reply fails when the model has no such projector, or a picture
/// or a marker is missing.
// @ge-script @ge-any-thread
std::uint64_t StartPictureReply(std::uint64_t model, std::string_view messages, std::span<const std::uint64_t> pictures,
                                std::uint32_t projector, std::string_view grammar, std::uint32_t maxTokens, float temperature);

/// Queues a reply and returns its id (0 for a model id that is not open). `messages` is a JSON array of
/// {"role": "system" | "user" | "assistant", "content": "..."}, formatted with the model's own chat template.
/// `grammar` is a GBNF grammar with a "root" rule that every reply must match (a JSON reply schema), or empty for free
/// text. A reply stops at the model's end of turn, when the grammar is complete, or after `maxTokens` (0: 256).
/// A refused request (messages that are not such an array, a grammar that does not parse, a prompt longer than the
/// context) fails, with the reason in ReplyError.
// @ge-script @ge-any-thread
std::uint64_t StartReply(std::uint64_t model, std::string_view messages, std::string_view grammar,
                         std::uint32_t maxTokens, float temperature);

/// Where the reply is; Failed for a reply id that is not known.
// @ge-script @ge-any-thread
ReplyState GetReplyState(std::uint64_t reply);

/// The reply's text so far; complete once it is Done.
// @ge-script @ge-any-thread
std::string ReplyText(std::uint64_t reply);

/// Why the reply failed, or empty.
// @ge-script @ge-any-thread
std::string ReplyError(std::uint64_t reply);

/// How the reply went, as JSON: {"prompt_tokens", "cached_tokens", "generated_tokens", "prompt_ms", "generate_ms"}.
/// cached_tokens are the prompt tokens reused from the previous reply's prompt.
// @ge-script @ge-any-thread
std::string ReplyInfo(std::uint64_t reply);

/// Stops a queued or running reply; its text so far is kept.
// @ge-script @ge-any-thread
void CancelReply(std::uint64_t reply);

/// Forgets a reply (a running one is cancelled first). Replies are kept until released or their model closes.
// @ge-script @ge-any-thread
void ReleaseReply(std::uint64_t reply);

/// Closes the model: its replies are cancelled and forgotten, and its memory is freed once its worker stops.
// @ge-script @ge-any-thread
void CloseModel(std::uint64_t model);

/// Closes every model there is, with its thread: the engine's own, as it shuts down (no library is torn down under them).
void CloseAll();

} // namespace GameEngine::LanguageModel
