#include "WakeWordModel.h"

#include "PartFile.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>

namespace GameEngine::Speech
{

namespace
{
// The mel spectrogram: 32 bands every 10 ms over a 32 ms window, which reaches three hops before the step.
constexpr std::size_t kContextSamples = 480;
constexpr std::size_t kBands = 32;
constexpr std::size_t kFramesPerStep = 8;
// The speech embedding: 96 values for the last 76 frames.
constexpr std::size_t kEmbeddingFrames = 76;
constexpr std::size_t kEmbeddingSize = 96;
constexpr std::int32_t kStepMilliseconds = 80;
// A step whose samples are this quiet (about -61 dBFS) holds no word.
constexpr double kQuietRms = 30.0;
} // namespace

bool WakeWordPart::Read(const std::string& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    const nlohmann::json read = nlohmann::json::parse(file, nullptr, /*allow_exceptions=*/false);
    if (!read.is_object() || !read.contains("wake_word") || !read["wake_word"].is_object())
    {
        error = std::format("{} is not a wake word part", path);
        return false;
    }
    const nlohmann::json& part = read["wake_word"];
    if (part.value("arch", "") != "speech-embedding")
    {
        error = std::format("{}: the wake word's architecture is not one the engine runs", path);
        return false;
    }
    id = part.value("id", "");
    if (part.contains("words") && part["words"].is_array())
        for (const nlohmann::json& word : part["words"])
            if (word.is_string())
                words.push_back(word.get<std::string>());
    threshold = part.value("threshold", threshold);
    const std::int32_t stepMilliseconds = part.value("embedding_step_ms", kStepMilliseconds);
    if (!(threshold > 0.0f && threshold < 1.0f) || stepMilliseconds < kStepMilliseconds || stepMilliseconds % kStepMilliseconds != 0)
    {
        error = std::format("{}: the threshold is between 0 and 1, and embedding_step_ms a multiple of {}", path, kStepMilliseconds);
        return false;
    }
    embeddingSteps = stepMilliseconds / kStepMilliseconds;
    const std::filesystem::path folder = std::filesystem::path(path).parent_path();
    const nlohmann::json none;
    const auto entry = [&](const char* name) -> const nlohmann::json& { return part.contains(name) ? part[name] : none; };
    return ReadPartFile(entry("melspectrogram"), folder, melSpectrogram, error) && ReadPartFile(entry("embedding"), folder, embedding, error) &&
           ReadPartFile(entry("classifier"), folder, classifier, error);
}

std::unique_ptr<WakeWordModel> WakeWordModel::Open(const OnnxRuntime& runtime, const WakeWordPart& part, std::string& error)
{
    std::unique_ptr<WakeWordModel> model(new WakeWordModel(runtime));
    const OrtApi& api = runtime.Api();
    if (!runtime.Ok(api.CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &model->m_Memory), error) ||
        !model->OpenSession(part.melSpectrogram, model->m_Mel, error) || !model->OpenSession(part.embedding, model->m_Embedding, error) ||
        !model->OpenSession(part.classifier, model->m_Classifier, error))
        return nullptr;

    // The classifier reads [1, embeddings, 96].
    OrtTypeInfo* type = nullptr;
    if (!runtime.Ok(api.SessionGetInputTypeInfo(model->m_Classifier.session, 0, &type), error))
        return nullptr;
    const OrtTensorTypeAndShapeInfo* tensor = nullptr;
    std::size_t count = 0;
    std::array<std::int64_t, 3> dimensions{};
    const bool shaped = runtime.Ok(api.CastTypeInfoToTensorInfo(type, &tensor), error) && tensor != nullptr &&
                        runtime.Ok(api.GetDimensionsCount(tensor, &count), error) && count == dimensions.size() &&
                        runtime.Ok(api.GetDimensions(tensor, dimensions.data(), dimensions.size()), error);
    api.ReleaseTypeInfo(type);
    if (!shaped || dimensions[1] <= 0 || dimensions[2] != static_cast<std::int64_t>(kEmbeddingSize))
    {
        error = std::format("{} does not read [1, embeddings, {}]", part.classifier, kEmbeddingSize);
        return nullptr;
    }
    model->m_Embeddings = static_cast<std::int32_t>(dimensions[1]);
    model->m_EmbeddingSteps = part.embeddingSteps;

    const std::size_t frames = kEmbeddingFrames + kFramesPerStep * static_cast<std::size_t>(model->m_EmbeddingSteps * (model->m_Embeddings - 1));
    model->m_Audio.assign(kContextSamples + kStepSamples, 0.0f);
    model->m_Frames.assign(frames * kBands, 0.0f);
    model->m_Vectors.assign(static_cast<std::size_t>(model->m_Embeddings) * kEmbeddingSize, 0.0f);
    model->m_Made.assign(static_cast<std::size_t>(model->m_Embeddings), false);
    // What the mel spectrogram makes of silence, which comes before what is heard first.
    const std::array<std::int64_t, 2> shape = {1, static_cast<std::int64_t>(model->m_Audio.size())};
    if (!model->Run(model->m_Mel, model->m_Audio, shape, model->m_Output, error))
        return nullptr;
    if (model->m_Output.size() != kFramesPerStep * kBands)
    {
        error = std::format("{} does not make {} frames of {} bands from {} samples", part.melSpectrogram, kFramesPerStep, kBands, model->m_Audio.size());
        return nullptr;
    }
    model->m_Silence.assign(model->m_Output.end() - kBands, model->m_Output.end());
    for (float& value : model->m_Silence)
        value = value / 10.0f + 2.0f;
    model->Reset();
    return model;
}

WakeWordModel::~WakeWordModel()
{
    const OrtApi& api = m_Runtime.Api();
    for (const Session* session : {&m_Mel, &m_Embedding, &m_Classifier})
        if (session->session != nullptr)
            api.ReleaseSession(session->session);
    if (m_Memory != nullptr)
        api.ReleaseMemoryInfo(m_Memory);
}

bool WakeWordModel::OpenSession(const std::string& path, Session& session, std::string& error)
{
    const OrtApi& api = m_Runtime.Api();
    OrtSessionOptions* options = nullptr;
    if (!m_Runtime.Ok(api.CreateSessionOptions(&options), error))
        return false;
    // Small models, every 80 ms: one thread each, which sleeps between steps.
    bool ready = m_Runtime.Ok(api.SetIntraOpNumThreads(options, 1), error) && m_Runtime.Ok(api.SetInterOpNumThreads(options, 1), error) &&
                 m_Runtime.Ok(api.SetSessionExecutionMode(options, ORT_SEQUENTIAL), error) &&
                 m_Runtime.Ok(api.SetSessionGraphOptimizationLevel(options, ORT_ENABLE_ALL), error) &&
                 m_Runtime.Ok(api.AddSessionConfigEntry(options, "session.intra_op.allow_spinning", "0"), error);
#ifdef _WIN32
    const std::wstring file = std::filesystem::path(path).wstring();
#else
    const std::string& file = path;
#endif
    ready = ready && m_Runtime.Ok(api.CreateSession(m_Runtime.Environment(), file.c_str(), options, &session.session), error);
    api.ReleaseSessionOptions(options);
    if (!ready)
    {
        error = std::format("{}: {}", path, error);
        return false;
    }
    OrtAllocator* allocator = nullptr;
    char* input = nullptr;
    char* output = nullptr;
    ready = m_Runtime.Ok(api.GetAllocatorWithDefaultOptions(&allocator), error) &&
            m_Runtime.Ok(api.SessionGetInputName(session.session, 0, allocator, &input), error) &&
            m_Runtime.Ok(api.SessionGetOutputName(session.session, 0, allocator, &output), error);
    if (input != nullptr)
    {
        session.input = input;
        static_cast<void>(api.AllocatorFree(allocator, input));
    }
    if (output != nullptr)
    {
        session.output = output;
        static_cast<void>(api.AllocatorFree(allocator, output));
    }
    return ready;
}

bool WakeWordModel::Run(const Session& session, std::span<float> input, std::span<const std::int64_t> shape, std::vector<float>& output,
                        std::string& error)
{
    const OrtApi& api = m_Runtime.Api();
    OrtValue* in = nullptr;
    OrtValue* out = nullptr;
    const char* inputName = session.input.c_str();
    const char* outputName = session.output.c_str();
    bool ran = m_Runtime.Ok(api.CreateTensorWithDataAsOrtValue(m_Memory, input.data(), input.size_bytes(), shape.data(), shape.size(),
                                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in),
                            error) &&
               m_Runtime.Ok(api.Run(session.session, nullptr, &inputName, &in, 1, &outputName, 1, &out), error);
    if (ran)
    {
        OrtTensorTypeAndShapeInfo* info = nullptr;
        std::size_t count = 0;
        float* data = nullptr;
        ran = m_Runtime.Ok(api.GetTensorTypeAndShape(out, &info), error) && m_Runtime.Ok(api.GetTensorShapeElementCount(info, &count), error) &&
              m_Runtime.Ok(api.GetTensorMutableData(out, reinterpret_cast<void**>(&data)), error);
        if (info != nullptr)
            api.ReleaseTensorTypeAndShapeInfo(info);
        if (ran)
            output.assign(data, data + count);
    }
    if (in != nullptr)
        api.ReleaseValue(in);
    if (out != nullptr)
        api.ReleaseValue(out);
    return ran;
}

void WakeWordModel::Reset()
{
    std::fill(m_Audio.begin(), m_Audio.end(), 0.0f);
    for (std::size_t at = 0; at < m_Frames.size(); at += kBands)
        std::copy(m_Silence.begin(), m_Silence.end(), m_Frames.begin() + static_cast<std::ptrdiff_t>(at));
    std::fill(m_Made.begin(), m_Made.end(), false);
    m_Steps = 0;
    m_QuietSteps = std::numeric_limits<std::int32_t>::max();
}

bool WakeWordModel::Step(std::span<const std::int16_t> samples, float& score, std::string& error)
{
    score = -1.0f;
    if (samples.size() != kStepSamples)
    {
        error = std::format("a step is {} samples, not {}", kStepSamples, samples.size());
        return false;
    }
    std::copy(m_Audio.end() - kContextSamples, m_Audio.end(), m_Audio.begin());
    double energy = 0.0;
    for (std::size_t index = 0; index < kStepSamples; ++index)
    {
        const float sample = samples[index];
        m_Audio[kContextSamples + index] = sample;
        energy += static_cast<double>(sample) * sample;
    }
    if (std::sqrt(energy / kStepSamples) >= kQuietRms)
        m_QuietSteps = 0;
    else if (m_QuietSteps < std::numeric_limits<std::int32_t>::max())
        ++m_QuietSteps;

    const std::array<std::int64_t, 2> audioShape = {1, static_cast<std::int64_t>(m_Audio.size())};
    if (!Run(m_Mel, m_Audio, audioShape, m_Output, error))
        return false;
    if (m_Output.size() != kFramesPerStep * kBands)
    {
        error = "the mel spectrogram made a step of another size";
        return false;
    }
    const std::size_t made = kFramesPerStep * kBands;
    std::copy(m_Frames.begin() + made, m_Frames.end(), m_Frames.begin());
    std::transform(m_Output.begin(), m_Output.end(), m_Frames.end() - made, [](float value) { return value / 10.0f + 2.0f; });

    if (++m_Steps % m_EmbeddingSteps != 0)
        return true;
    std::copy(m_Vectors.begin() + kEmbeddingSize, m_Vectors.end(), m_Vectors.begin());
    m_Made.erase(m_Made.begin());
    m_Made.push_back(false);
    // The steps that the oldest embedding read: while all of them were quiet, the word was not said.
    const std::int32_t reach = static_cast<std::int32_t>(kEmbeddingFrames / kFramesPerStep) + 2 + m_EmbeddingSteps * (m_Embeddings - 1);
    if (m_QuietSteps > reach)
        return true;
    if (!Embed(error))
        return false;
    const std::array<std::int64_t, 3> vectorsShape = {1, m_Embeddings, static_cast<std::int64_t>(kEmbeddingSize)};
    if (!Run(m_Classifier, m_Vectors, vectorsShape, m_Output, error))
        return false;
    if (m_Output.empty())
    {
        error = "the classifier made no score";
        return false;
    }
    score = m_Output.front();
    return true;
}

// Makes the embeddings the classifier reads that are not made yet, from the frames they read, in one run.
bool WakeWordModel::Embed(std::string& error)
{
    const std::size_t embeddings = static_cast<std::size_t>(m_Embeddings);
    const std::size_t frames = m_Frames.size() / kBands;
    const std::size_t window = kEmbeddingFrames * kBands;
    m_Batch.clear();
    for (std::size_t slot = 0; slot < embeddings; ++slot)
    {
        if (m_Made[slot])
            continue;
        const std::size_t end = frames - kFramesPerStep * static_cast<std::size_t>(m_EmbeddingSteps) * (embeddings - 1 - slot);
        const auto from = m_Frames.begin() + static_cast<std::ptrdiff_t>((end - kEmbeddingFrames) * kBands);
        m_Batch.insert(m_Batch.end(), from, from + static_cast<std::ptrdiff_t>(window));
    }
    if (m_Batch.empty())
        return true;
    const std::int64_t count = static_cast<std::int64_t>(m_Batch.size() / window);
    const std::array<std::int64_t, 4> shape = {count, static_cast<std::int64_t>(kEmbeddingFrames), static_cast<std::int64_t>(kBands), 1};
    if (!Run(m_Embedding, m_Batch, shape, m_Output, error))
        return false;
    if (m_Output.size() != static_cast<std::size_t>(count) * kEmbeddingSize)
    {
        error = "the speech embedding made vectors of another size";
        return false;
    }
    std::size_t next = 0;
    for (std::size_t slot = 0; slot < embeddings; ++slot)
    {
        if (m_Made[slot])
            continue;
        std::copy_n(m_Output.begin() + static_cast<std::ptrdiff_t>(next * kEmbeddingSize), kEmbeddingSize,
                    m_Vectors.begin() + static_cast<std::ptrdiff_t>(slot * kEmbeddingSize));
        m_Made[slot] = true;
        ++next;
    }
    return true;
}

} // namespace GameEngine::Speech
