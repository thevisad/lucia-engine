#include "LanguageModel/LanguageModel.h"

#include "Logger/Logger.h"

#include <ggml-backend.h>
#include <llama.h>
#include <mtmd-helper.h>
#include <mtmd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <mutex>
#include <random>
#include <thread>
#include <unordered_map>
#include <utility>

namespace GameEngine::LanguageModel
{

namespace
{

std::atomic<std::uint64_t> g_NextReply{1};

void InitializeBackendOnce()
{
    static std::once_flag once;
    std::call_once(once,
                   []
                   {
                       llama_backend_init();
                       // llama.cpp logs every tensor it loads: keep its warnings and errors only.
                       llama_log_set(
                           [](ggml_log_level level, const char* text, void*)
                           {
                               if (level == GGML_LOG_LEVEL_ERROR)
                                   Logger::Log::Error("LanguageModel: {}", std::string_view(text));
                               else if (level == GGML_LOG_LEVEL_WARN)
                                   Logger::Log::Warning("LanguageModel: {}", std::string_view(text));
                           },
                           nullptr);
                       mtmd_helper_log_set([](ggml_log_level level, const char* text, void*)
                                           { if (level == GGML_LOG_LEVEL_ERROR) Logger::Log::Error("LanguageModel: {}", std::string_view(text)); },
                                           nullptr);
                   });
}

// Stands in the memory's list of tokens for a picture's, which have no token: it is never another prompt's.
constexpr llama_token kPictureToken = -1;

std::uint32_t DefaultThreads()
{
    const unsigned hardware = std::max(1u, std::thread::hardware_concurrency());
    return std::clamp(hardware / 2, 1u, 8u);
}

/// The dedicated GPU a model of modelBytes runs on: of the GPUs with room for it and its context (a
/// quarter more, and 512 MiB), the one with the most free memory; null when there is none, or the environment says
/// GE_LANGUAGE_MODEL_GPU=0. where says which, or why the CPU.
ggml_backend_dev_t ChooseGpu(std::uintmax_t modelBytes, std::string& where)
{
    if (const char* setting = std::getenv("GE_LANGUAGE_MODEL_GPU"); setting != nullptr && std::string_view(setting) == "0")
    {
        where = "the CPU (GE_LANGUAGE_MODEL_GPU=0)";
        return nullptr;
    }
    const std::uintmax_t needed = modelBytes + modelBytes / 4 + (512ull << 20);
    ggml_backend_dev_t best = nullptr;
    std::size_t bestFree = 0;
    std::size_t gpus = 0;
    for (std::size_t i = 0; i < ggml_backend_dev_count(); ++i)
    {
        ggml_backend_dev_t device = ggml_backend_dev_get(i);
        if (ggml_backend_dev_type(device) != GGML_BACKEND_DEVICE_TYPE_GPU)
            continue;
        ++gpus;
        std::size_t freeBytes = 0, totalBytes = 0;
        ggml_backend_dev_memory(device, &freeBytes, &totalBytes);
        if (freeBytes >= needed && freeBytes > bestFree)
        {
            best = device;
            bestFree = freeBytes;
        }
    }
    if (best != nullptr)
        where = std::string(ggml_backend_dev_description(best)) + " (" + std::to_string(bestFree >> 20) + " MiB free)";
    else
        where = gpus == 0 ? "the CPU (no dedicated GPU)"
                          : "the CPU (no dedicated GPU has " + std::to_string(needed >> 20) + " MiB free)";
    return best;
}

} // namespace

struct Model::Impl
{
    struct Reply
    {
        ReplyRequest request;
        ReplyState state = ReplyState::Queued;
        std::string text;
        std::string error;
        ReplyStats stats;
        std::atomic<bool> cancel{false};
    };

    ModelOptions options;
    mutable std::mutex lock;
    std::condition_variable wake;
    ModelState state = ModelState::Loading;
    std::string error;
    std::deque<std::uint64_t> queue;
    std::unordered_map<std::uint64_t, std::shared_ptr<Reply>> replies;
    bool stopping = false;
    std::array<std::string, kProjectors> projectorPaths; // asked for, and not loaded yet
    std::array<bool, kProjectors> sees{};
    std::thread worker;

    // Owned by the worker.
    llama_model* model = nullptr;
    llama_context* context = nullptr;
    llama_adapter_lora* adapter = nullptr;
    std::array<mtmd_context*, kProjectors> projectors{};
    bool onGpu = false;
    std::vector<llama_token> cached; // the tokens in the context's memory, in order

    void Run();
    bool Load();
    void Write(Reply& reply);
    std::string Template(const std::vector<Message>& messages, std::string& why) const;
    bool Decode(const llama_token* tokens, std::int32_t count, Reply& reply);
    void LoadProjectors();
    void LoadProjector(std::uint32_t index, const std::string& path);

    bool ProjectorAsked() const
    {
        return std::any_of(projectorPaths.begin(), projectorPaths.end(), [](const std::string& path) { return !path.empty(); });
    }
    bool ReadPrompt(const std::string& prompt, Reply& reply);
    bool ReadPicturePrompt(const std::string& prompt, Reply& reply);
    bool EvaluateChunks(mtmd_context* projector, const mtmd_input_chunks* chunks, Reply& reply);
    void Free();

    void Fail(Reply& reply, std::string why)
    {
        std::lock_guard guard(lock);
        reply.state = ReplyState::Failed;
        reply.error = std::move(why);
    }
};

std::shared_ptr<Model> Model::Open(const ModelOptions& options)
{
    return std::shared_ptr<Model>(new Model(options));
}

Model::Model(const ModelOptions& options) : m_Impl(std::make_unique<Impl>())
{
    m_Impl->options = options;
    if (m_Impl->options.contextTokens == 0)
        m_Impl->options.contextTokens = 4096;
    if (m_Impl->options.threads == 0)
        m_Impl->options.threads = DefaultThreads();
    m_Impl->worker = std::thread([impl = m_Impl.get()] { impl->Run(); });
}

Model::~Model()
{
    {
        std::lock_guard guard(m_Impl->lock);
        m_Impl->stopping = true;
        for (auto& [id, reply] : m_Impl->replies)
            reply->cancel = true;
    }
    m_Impl->wake.notify_all();
    if (m_Impl->worker.joinable())
        m_Impl->worker.join();
}

ModelState Model::State() const
{
    std::lock_guard guard(m_Impl->lock);
    return m_Impl->state;
}

std::string Model::Error() const
{
    std::lock_guard guard(m_Impl->lock);
    return m_Impl->error;
}

void Model::SetProjector(std::uint32_t index, std::string path)
{
    {
        std::lock_guard guard(m_Impl->lock);
        m_Impl->projectorPaths[index] = std::move(path);
    }
    m_Impl->wake.notify_all();
}

bool Model::Sees(std::uint32_t index) const
{
    std::lock_guard guard(m_Impl->lock);
    return index < kProjectors && m_Impl->sees[index];
}

std::uint64_t Model::StartReply(ReplyRequest request)
{
    if (request.maxTokens == 0)
        request.maxTokens = 256;
    auto reply = std::make_shared<Impl::Reply>();
    reply->request = std::move(request);
    const std::uint64_t id = g_NextReply.fetch_add(1);
    {
        std::lock_guard guard(m_Impl->lock);
        m_Impl->replies.emplace(id, reply);
        m_Impl->queue.push_back(id);
    }
    m_Impl->wake.notify_all();
    return id;
}

std::uint64_t Model::RefuseReply(std::string why)
{
    auto reply = std::make_shared<Impl::Reply>();
    reply->state = ReplyState::Failed;
    reply->error = std::move(why);
    const std::uint64_t id = g_NextReply.fetch_add(1);
    std::lock_guard guard(m_Impl->lock);
    m_Impl->replies.emplace(id, std::move(reply));
    return id;
}

ReplyState Model::GetReplyState(std::uint64_t reply) const
{
    std::lock_guard guard(m_Impl->lock);
    const auto it = m_Impl->replies.find(reply);
    return it != m_Impl->replies.end() ? it->second->state : ReplyState::Failed;
}

std::string Model::ReplyText(std::uint64_t reply) const
{
    std::lock_guard guard(m_Impl->lock);
    const auto it = m_Impl->replies.find(reply);
    return it != m_Impl->replies.end() ? it->second->text : std::string();
}

std::string Model::ReplyError(std::uint64_t reply) const
{
    std::lock_guard guard(m_Impl->lock);
    const auto it = m_Impl->replies.find(reply);
    return it != m_Impl->replies.end() ? it->second->error : std::string("no such reply");
}

ReplyStats Model::GetReplyStats(std::uint64_t reply) const
{
    std::lock_guard guard(m_Impl->lock);
    const auto it = m_Impl->replies.find(reply);
    return it != m_Impl->replies.end() ? it->second->stats : ReplyStats{};
}

void Model::CancelReply(std::uint64_t reply)
{
    std::lock_guard guard(m_Impl->lock);
    const auto it = m_Impl->replies.find(reply);
    if (it == m_Impl->replies.end())
        return;
    it->second->cancel = true;
    if (it->second->state == ReplyState::Queued)
        it->second->state = ReplyState::Cancelled;
}

void Model::ReleaseReply(std::uint64_t reply)
{
    std::lock_guard guard(m_Impl->lock);
    const auto it = m_Impl->replies.find(reply);
    if (it == m_Impl->replies.end())
        return;
    it->second->cancel = true;
    if (it->second->state == ReplyState::Queued)
        it->second->state = ReplyState::Cancelled;
    m_Impl->replies.erase(it); // the worker keeps its own reference while it writes
}

bool Model::HasReply(std::uint64_t reply) const
{
    std::lock_guard guard(m_Impl->lock);
    return m_Impl->replies.contains(reply);
}

void Model::Impl::Run()
{
    const bool loaded = Load();
    {
        std::lock_guard guard(lock);
        state = loaded ? ModelState::Ready : ModelState::Failed;
    }
    while (true)
    {
        std::shared_ptr<Reply> reply;
        {
            std::unique_lock guard(lock);
            wake.wait(guard, [&] { return stopping || !queue.empty() || ProjectorAsked(); });
            if (stopping)
                break;
            if (ProjectorAsked())
            {
                guard.unlock();
                LoadProjectors();
                continue;
            }
            const std::uint64_t id = queue.front();
            queue.pop_front();
            const auto it = replies.find(id);
            if (it == replies.end() || it->second->state != ReplyState::Queued)
                continue;
            reply = it->second;
            if (!loaded)
            {
                reply->state = ReplyState::Failed;
                reply->error = "the model did not load: " + error;
                continue;
            }
            reply->state = ReplyState::Running;
        }
        Write(*reply);
    }
    Free();
}

bool Model::Impl::Load()
{
    auto fail = [&](std::string why)
    {
        std::lock_guard guard(lock);
        error = std::move(why);
        Logger::Log::Warning("LanguageModel: {}", error);
        return false;
    };
    InitializeBackendOnce();
    const auto started = std::chrono::steady_clock::now();
    llama_model_params modelParams = llama_model_default_params();
    // The devices are always named: left out, llama.cpp would spread the model over every GPU it finds, integrated
    // ones included. An empty list keeps it on the CPU.
    ggml_backend_dev_t devices[2] = {nullptr, nullptr};
    modelParams.devices = devices;
    modelParams.n_gpu_layers = 0;
    std::string where = "the CPU";
    std::error_code sizeError;
    const std::uintmax_t modelBytes = std::filesystem::file_size(options.modelPath, sizeError);
    if (options.gpu && !sizeError)
    {
        if (ggml_backend_dev_t gpu = ChooseGpu(modelBytes, where))
        {
            devices[0] = gpu;
            modelParams.n_gpu_layers = -1; // every layer
            modelParams.split_mode = LLAMA_SPLIT_MODE_NONE;
            modelParams.main_gpu = 0;
            onGpu = true;
        }
    }
    model = llama_model_load_from_file(options.modelPath.c_str(), modelParams);
    if (model == nullptr)
        return fail("cannot load the model " + options.modelPath + " (not a GGUF model llama.cpp b8189 can read?)");
    if (!options.adapterPath.empty())
    {
        adapter = llama_adapter_lora_init(model, options.adapterPath.c_str());
        if (adapter == nullptr)
            return fail("cannot load the adapter " + options.adapterPath + " for this model (not a GGUF LoRA of its base?)");
    }
    llama_context_params contextParams = llama_context_default_params();
    contextParams.n_ctx = options.contextTokens;
    contextParams.n_batch = 512;
    contextParams.n_threads = static_cast<std::int32_t>(options.threads);
    contextParams.n_threads_batch = static_cast<std::int32_t>(options.threads);
    context = llama_init_from_model(model, contextParams);
    if (context == nullptr)
        return fail("cannot create a context of " + std::to_string(options.contextTokens) + " tokens for the model");
    if (adapter != nullptr)
    {
        float scale = options.adapterScale;
        if (llama_set_adapters_lora(context, &adapter, 1, &scale) != 0)
            return fail("cannot apply the adapter " + options.adapterPath);
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    Logger::Log::Info("LanguageModel: loaded {}{} in {:.1f} s on {} ({} context tokens, {} threads)",
                      std::filesystem::path(options.modelPath).filename().string(),
                      adapter ? " + " + std::filesystem::path(options.adapterPath).filename().string() : std::string(), seconds,
                      where, options.contextTokens, options.threads);
    return true;
}

std::string Model::Impl::Template(const std::vector<Message>& messages, std::string& why) const
{
    std::vector<llama_chat_message> chat;
    chat.reserve(messages.size());
    for (const Message& message : messages)
        chat.push_back({message.role.c_str(), message.content.c_str()});
    const char* format = llama_model_chat_template(model, nullptr);
    if (format == nullptr)
        format = "chatml"; // a model without a template of its own
    std::string text(4096, '\0');
    std::int32_t length = llama_chat_apply_template(format, chat.data(), chat.size(), true, text.data(),
                                                    static_cast<std::int32_t>(text.size()));
    if (length > static_cast<std::int32_t>(text.size()))
    {
        text.resize(static_cast<std::size_t>(length));
        length = llama_chat_apply_template(format, chat.data(), chat.size(), true, text.data(), length);
    }
    if (length < 0)
    {
        why = "the model's chat template could not format the messages";
        return {};
    }
    text.resize(static_cast<std::size_t>(length));
    return text;
}

bool Model::Impl::Decode(const llama_token* tokens, std::int32_t count, Reply& reply)
{
    for (std::int32_t done = 0; done < count;)
    {
        if (reply.cancel)
            return false;
        const std::int32_t batch = std::min<std::int32_t>(512, count - done);
        if (llama_decode(context, llama_batch_get_one(const_cast<llama_token*>(tokens + done), batch)) != 0)
        {
            Fail(reply, "the model could not read the prompt");
            return false;
        }
        cached.insert(cached.end(), tokens + done, tokens + done + batch);
        done += batch;
    }
    return true;
}

// Reads a prompt of text into the context's memory.
bool Model::Impl::ReadPrompt(const std::string& prompt, Reply& reply)
{
    const ReplyRequest& request = reply.request;
    const llama_vocab* vocab = llama_model_get_vocab(model);
    std::vector<llama_token> tokens(prompt.size() + 16);
    std::int32_t count = llama_tokenize(vocab, prompt.c_str(), static_cast<std::int32_t>(prompt.size()), tokens.data(),
                                        static_cast<std::int32_t>(tokens.size()), true, true);
    if (count < 0)
    {
        tokens.resize(static_cast<std::size_t>(-count));
        count = llama_tokenize(vocab, prompt.c_str(), static_cast<std::int32_t>(prompt.size()), tokens.data(),
                               static_cast<std::int32_t>(tokens.size()), true, true);
    }
    tokens.resize(static_cast<std::size_t>(std::max(0, count)));
    const std::uint32_t room = llama_n_ctx(context);
    if (tokens.empty() || tokens.size() + request.maxTokens > room)
        {
        Fail(reply, "the prompt (" + std::to_string(tokens.size()) + " tokens) and " + std::to_string(request.maxTokens) +
                        " tokens of reply do not fit the context of " + std::to_string(room));
        return false;
    }

    // Keep what the context already holds of this prompt, and read the rest. At least the last token is read again,
    // for the logits the first reply token is sampled from.
    std::size_t common = 0;
    while (common < cached.size() && common < tokens.size() && cached[common] == tokens[common])
        ++common;
    common = std::min(common, tokens.size() - 1);
    llama_memory_seq_rm(llama_get_memory(context), 0, static_cast<llama_pos>(common), -1);
    cached.resize(common);
    if (!Decode(tokens.data() + common, static_cast<std::int32_t>(tokens.size() - common), reply))
        return false;
    std::lock_guard guard(lock);
    reply.stats.promptTokens = static_cast<std::int32_t>(tokens.size());
    reply.stats.cachedTokens = static_cast<std::int32_t>(common);
    return true;
}

// Reads a prompt with pictures into the context's memory: the text before the first picture is kept when it is there
// already, as with text alone, and the rest is read in pieces of text and pictures.
bool Model::Impl::ReadPicturePrompt(const std::string& prompt, Reply& reply)
{
    const ReplyRequest& request = reply.request;
    mtmd_context* projector = request.projector < kProjectors ? projectors[request.projector] : nullptr;
    if (projector == nullptr)
    {
        Fail(reply, "the model has no vision projector, so it sees no pictures");
        return false;
    }
    std::vector<mtmd_bitmap*> bitmaps;
    for (const std::shared_ptr<const Picture>& picture : request.pictures)
        bitmaps.push_back(mtmd_bitmap_init(picture->width, picture->height, picture->pixels.data()));
    mtmd_input_chunks* chunks = mtmd_input_chunks_init();
    const mtmd_input_text text{prompt.c_str(), true, true};
    const std::int32_t tokenized = mtmd_tokenize(projector, chunks, &text, const_cast<const mtmd_bitmap**>(bitmaps.data()), bitmaps.size());
    for (mtmd_bitmap* bitmap : bitmaps)
        mtmd_bitmap_free(bitmap);
    const bool made = tokenized == 0 && EvaluateChunks(projector, chunks, reply);
    if (tokenized != 0)
        Fail(reply, tokenized == 1 ? "the messages have not one <__media__> marker for each picture" : "a picture could not be prepared for the model");
    mtmd_input_chunks_free(chunks);
    return made;
}

bool Model::Impl::EvaluateChunks(mtmd_context* projector, const mtmd_input_chunks* chunks, Reply& reply)
{
    const std::size_t count = mtmd_input_chunks_size(chunks);
    const auto total = static_cast<std::size_t>(mtmd_helper_get_n_pos(chunks));
    const std::uint32_t room = llama_n_ctx(context);
    if (total + reply.request.maxTokens > room)
    {
        Fail(reply, "the prompt (" + std::to_string(total) + " tokens) and " + std::to_string(reply.request.maxTokens) +
                        " tokens of reply do not fit the context of " + std::to_string(room));
        return false;
    }
    std::size_t kept = 0;
    for (std::size_t index = 0; index < count; ++index)
    {
        if (reply.cancel)
            return false;
        const mtmd_input_chunk* chunk = mtmd_input_chunks_get(chunks, index);
        if (mtmd_input_chunk_get_type(chunk) == MTMD_INPUT_CHUNK_TYPE_TEXT)
        {
            std::size_t length = 0;
            const llama_token* tokens = mtmd_input_chunk_get_tokens_text(chunk, &length);
            std::size_t common = 0;
            if (index == 0)
            {
                while (common < cached.size() && common < length && cached[common] == tokens[common])
                    ++common;
                common = std::min(common, length > 0 ? length - 1 : 0);
                llama_memory_seq_rm(llama_get_memory(context), 0, static_cast<llama_pos>(common), -1);
                cached.resize(common);
                kept = common;
            }
            if (!Decode(tokens + common, static_cast<std::int32_t>(length - common), reply))
                return false;
            continue;
        }
        if (index == 0)
        {
            llama_memory_seq_rm(llama_get_memory(context), 0, 0, -1);
            cached.clear();
        }
        llama_pos past = static_cast<llama_pos>(cached.size());
        const llama_pos before = past;
        if (mtmd_helper_eval_chunk_single(projector, context, chunk, past, 0, 512, index + 1 == count, &past) != 0)
        {
            // What the memory holds of the picture is unknown.
            llama_memory_seq_rm(llama_get_memory(context), 0, before, -1);
            Fail(reply, "the model could not read a picture");
            return false;
        }
        cached.insert(cached.end(), static_cast<std::size_t>(past - before), kPictureToken);
    }
    std::lock_guard guard(lock);
    reply.stats.promptTokens = static_cast<std::int32_t>(total);
    reply.stats.cachedTokens = static_cast<std::int32_t>(kept);
    return true;
}

void Model::Impl::LoadProjectors()
{
    std::array<std::string, kProjectors> paths;
    {
        std::lock_guard guard(lock);
        paths = std::exchange(projectorPaths, {});
    }
    for (std::uint32_t index = 0; index < kProjectors; ++index)
        if (model != nullptr && !paths[index].empty())
            LoadProjector(index, paths[index]);
}

void Model::Impl::LoadProjector(std::uint32_t index, const std::string& path)
{
    const auto started = std::chrono::steady_clock::now();
    mtmd_context_params parameters = mtmd_context_params_default();
    parameters.use_gpu = onGpu;
    parameters.print_timings = false;
    parameters.n_threads = static_cast<int>(options.threads);
    mtmd_context* loaded = mtmd_init_from_file(path.c_str(), model, parameters);
    if (loaded == nullptr || !mtmd_support_vision(loaded))
    {
        Logger::Log::Warning("LanguageModel: {} is not a vision projector for this model", path);
        if (loaded != nullptr)
            mtmd_free(loaded);
        return;
    }
    if (projectors[index] != nullptr)
        mtmd_free(projectors[index]);
    projectors[index] = loaded;
    Logger::Log::Info("LanguageModel: loaded the vision projector {} in {:.1f} s", std::filesystem::path(path).filename().string(),
                      std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    std::lock_guard guard(lock);
    sees[index] = true;
}

void Model::Impl::Write(Reply& reply)
{
    const ReplyRequest& request = reply.request;
    std::string why;
    const std::string prompt = Template(request.messages, why);
    if (!why.empty())
        return Fail(reply, why);

    const llama_vocab* vocab = llama_model_get_vocab(model);
    llama_sampler* sampler = nullptr;
    if (!request.grammar.empty())
    {
        sampler = llama_sampler_init_grammar(vocab, request.grammar.c_str(), "root");
        if (sampler == nullptr)
            return Fail(reply, "the grammar does not parse (GBNF with a \"root\" rule)");
    }

    const auto promptStarted = std::chrono::steady_clock::now();
    if (!(request.pictures.empty() ? ReadPrompt(prompt, reply) : ReadPicturePrompt(prompt, reply)))
    {
        if (sampler)
            llama_sampler_free(sampler);
        if (reply.cancel)
        {
            std::lock_guard guard(lock);
            reply.state = ReplyState::Cancelled;
        }
        return;
    }
    const auto promptDone = std::chrono::steady_clock::now();
    {
        std::lock_guard guard(lock);
        reply.stats.promptMilliseconds = std::chrono::duration<double, std::milli>(promptDone - promptStarted).count();
    }

    llama_sampler* chain = llama_sampler_chain_init(llama_sampler_chain_default_params());
    if (sampler)
        llama_sampler_chain_add(chain, sampler);
    llama_sampler_chain_add(chain, llama_sampler_init_top_p(request.topP, 1));
    llama_sampler_chain_add(chain, llama_sampler_init_temp(request.temperature));
    const std::uint32_t seed = request.seed != 0xFFFFFFFF ? request.seed : std::random_device{}();
    llama_sampler_chain_add(chain, llama_sampler_init_dist(seed));

    ReplyState ending = ReplyState::Done;
    std::int32_t generated = 0;
    char piece[256];
    while (generated < static_cast<std::int32_t>(request.maxTokens))
    {
        if (reply.cancel)
        {
            ending = ReplyState::Cancelled;
            break;
        }
        llama_token token = llama_sampler_sample(chain, context, -1);
        if (llama_vocab_is_eog(vocab, token))
            break;
        const std::int32_t length = llama_token_to_piece(vocab, token, piece, sizeof(piece), 0, false);
        ++generated;
        {
            std::lock_guard guard(lock);
            if (length > 0)
                reply.text.append(piece, static_cast<std::size_t>(length));
            reply.stats.generatedTokens = generated;
        }
        if (llama_decode(context, llama_batch_get_one(&token, 1)) != 0)
        {
            ending = ReplyState::Failed;
            std::lock_guard guard(lock);
            reply.error = "the model could not continue the reply";
            break;
        }
        cached.push_back(token);
    }
    llama_sampler_free(chain);
    const auto finished = std::chrono::steady_clock::now();
    std::lock_guard guard(lock);
    reply.stats.generateMilliseconds = std::chrono::duration<double, std::milli>(finished - promptDone).count();
    reply.state = ending;
}

void Model::Impl::Free()
{
    // The adapter is freed with its model.
    for (mtmd_context*& projector : projectors)
        if (projector != nullptr)
            mtmd_free(std::exchange(projector, nullptr));
    if (context != nullptr)
        llama_free(context);
    if (model != nullptr)
        llama_model_free(model);
    adapter = nullptr;
    context = nullptr;
    model = nullptr;
}

} // namespace GameEngine::LanguageModel
