#include "KokoroModel.h"

#include "PhonemeText.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <thread>

namespace GameEngine::Speech
{

namespace
{
constexpr std::size_t kStyleSize = 256;
constexpr std::string_view kDefaultLanguage = "en-us";

// The path of a file entry, when the file is there with its size.
bool ReadEntry(const nlohmann::json& entry, const std::filesystem::path& folder, std::string& path, std::string& error)
{
    if (!entry.is_object() || !entry.contains("path") || !entry["path"].is_string())
    {
        error = "a file entry names no path";
        return false;
    }
    const std::filesystem::path named(entry["path"].get<std::string>());
    if (named.is_absolute() || std::any_of(named.begin(), named.end(), [](const auto& part) { return part == ".."; }))
    {
        error = std::format("{} leaves the voice's folder", named.string());
        return false;
    }
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(folder / named, ec);
    if (ec || (entry.contains("bytes") && entry["bytes"].is_number_unsigned() && entry["bytes"].get<std::uintmax_t>() != size))
    {
        error = std::format("{} is {}", (folder / named).string(), ec ? "not there" : "not the size it should be");
        return false;
    }
    path = (folder / named).string();
    return true;
}

const nlohmann::json& Field(const nlohmann::json& object, const char* name)
{
    static const nlohmann::json none;
    return object.contains(name) ? object[name] : none;
}

std::optional<Reading> ReadingOf(std::string_view code)
{
    if (code == "en" || code.starts_with("en-"))
        return Reading::English;
    if (code == "ja")
        return Reading::Japanese;
    if (code == "zh")
        return Reading::Mandarin;
    return std::nullopt;
}

// A language's style and lexicons, from the voice itself or from an entry of its "languages".
bool ReadLanguage(const std::string& code, const nlohmann::json& described, const std::filesystem::path& folder, VoiceLanguage& language,
                  std::string& error)
{
    language.code = code;
    language.reading = *ReadingOf(code);
    if (!ReadEntry(Field(described, "style"), folder, language.style, error))
        return false;
    const nlohmann::json& lexicons = Field(described, "lexicon");
    if (!lexicons.is_array() || lexicons.empty())
    {
        error = "it names no lexicon";
        return false;
    }
    for (const nlohmann::json& lexicon : lexicons)
        if (!ReadEntry(lexicon, folder, language.lexicons.emplace_back(), error))
            return false;
    return true;
}
} // namespace

bool VoicePart::Read(const std::string& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    const nlohmann::json read = nlohmann::json::parse(file, nullptr, /*allow_exceptions=*/false);
    if (!read.is_object() || !read.contains("voice") || !read["voice"].is_object())
    {
        error = std::format("{} is not a voice part", path);
        return false;
    }
    const nlohmann::json& voice = read["voice"];
    if (voice.value("arch", "") != "kokoro")
    {
        error = std::format("{}: the voice's architecture is not one the engine runs", path);
        return false;
    }
    const std::filesystem::path folder = std::filesystem::path(path).parent_path();
    id = voice.value("id", "");
    sampleRate = voice.value("sample_rate", sampleRate);
    frameHop = voice.value("frame_hop", frameHop);
    speed = voice.value("speed", speed);
    if (!ReadEntry(Field(voice, "model"), folder, model, error) || !ReadEntry(Field(voice, "vocab"), folder, vocabulary, error))
        return false;
    languages.clear();
    const std::string own = voice.value("language", std::string(kDefaultLanguage));
    if (!ReadingOf(own))
    {
        error = std::format("{}: the voice's language {} is not one the engine reads", path, own);
        return false;
    }
    if (!ReadLanguage(own, voice, folder, languages.emplace_back(), error))
    {
        error = std::format("{}: {}", path, error);
        return false;
    }
    // Languages this engine does not read are left for one that does.
    const nlohmann::json& more = Field(voice, "languages");
    if (!more.is_object())
        return true;
    for (const auto& [code, described] : more.items())
    {
        const bool known = std::any_of(languages.begin(), languages.end(), [&](const VoiceLanguage& language) { return language.code == code; });
        if (known || !ReadingOf(code))
            continue;
        if (!described.is_object() || !ReadLanguage(code, described, folder, languages.emplace_back(), error))
        {
            error = std::format("{}: the language {}: {}", path, code, error.empty() ? "is not described" : error);
            return false;
        }
    }
    return true;
}

std::unique_ptr<KokoroModel> KokoroModel::Open(const OnnxRuntime& runtime, const VoicePart& part, bool gpu, std::string& error)
{
    std::unique_ptr<KokoroModel> model(new KokoroModel(runtime));
    if (!model->ReadFiles(part, error))
        return nullptr;
    const OrtApi& api = runtime.Api();
    OrtSessionOptions* options = nullptr;
    if (!runtime.Ok(api.CreateSessionOptions(&options), error))
        return nullptr;
    const unsigned hardware = std::max(1u, std::thread::hardware_concurrency());
    bool ready = runtime.Ok(api.SetIntraOpNumThreads(options, std::clamp(static_cast<int>(hardware / 2), 1, 8)), error) &&
                 runtime.Ok(api.SetInterOpNumThreads(options, 1), error) &&
                 runtime.Ok(api.SetSessionGraphOptimizationLevel(options, ORT_ENABLE_ALL), error) &&
                 // Threads that wait without work sleep rather than spin.
                 runtime.Ok(api.AddSessionConfigEntry(options, "session.intra_op.allow_spinning", "0"), error);
    if (ready && gpu && runtime.Gpu() != nullptr)
    {
        const OrtEpDevice* device = runtime.Gpu();
        ready = runtime.Ok(api.SessionOptionsAppendExecutionProvider_V2(options, runtime.Environment(), &device, 1, nullptr, nullptr, 0), error);
        model->m_OnGpu = true;
    }
#ifdef _WIN32
    const std::wstring path = std::filesystem::path(part.model).wstring();
#else
    const std::string& path = part.model;
#endif
    ready = ready && runtime.Ok(api.CreateSession(runtime.Environment(), path.c_str(), options, &model->m_Session), error) &&
            runtime.Ok(api.CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &model->m_Memory), error);
    api.ReleaseSessionOptions(options);
    return ready ? std::move(model) : nullptr;
}

KokoroModel::~KokoroModel()
{
    if (m_Session != nullptr)
        m_Runtime.Api().ReleaseSession(m_Session);
    if (m_Memory != nullptr)
        m_Runtime.Api().ReleaseMemoryInfo(m_Memory);
}

bool KokoroModel::ReadFiles(const VoicePart& part, std::string& error)
{
    std::ifstream vocabulary(part.vocabulary, std::ios::binary);
    const nlohmann::json read = nlohmann::json::parse(vocabulary, nullptr, /*allow_exceptions=*/false);
    if (!read.is_object())
    {
        error = std::format("{} is not a vocabulary", part.vocabulary);
        return false;
    }
    for (const auto& [symbol, id] : read.items())
        if (const std::u32string points = FromUtf8(symbol); points.size() == 1 && id.is_number_integer())
            m_Vocabulary.emplace(points[0], id.get<std::int64_t>());
    return true;
}

bool KokoroModel::ReadStyle(const std::string& path, std::vector<float>& style, std::string& error)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff bytes = file.tellg();
    if (bytes <= 0 || static_cast<std::size_t>(bytes) % (kStyleSize * sizeof(float)) != 0)
    {
        error = std::format("{} is not a style", path);
        return false;
    }
    style.resize(static_cast<std::size_t>(bytes) / sizeof(float));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(style.data()), bytes);
    return file.good();
}

bool KokoroModel::Make(std::u32string_view phonemes, std::span<const float> style, float speed, MadeSpeech& made, std::string& error)
{
    const OrtApi& api = m_Runtime.Api();
    std::vector<std::int64_t> ids{0};
    made.phonemes.clear();
    for (const char32_t phoneme : phonemes)
    {
        const auto at = m_Vocabulary.find(phoneme);
        if (at == m_Vocabulary.end() || made.phonemes.size() == kMostPhonemes)
            continue;
        ids.push_back(at->second);
        made.phonemes.push_back(phoneme);
    }
    ids.push_back(0);
    made.samples.clear();
    made.frames.clear();
    if (made.phonemes.empty())
        return true;

    // The style's row is the one for so many phonemes.
    const std::size_t rows = style.size() / kStyleSize;
    if (rows == 0)
    {
        error = "the style is empty";
        return false;
    }
    // ONNX Runtime takes the input as writable; it does not write it.
    float* row = const_cast<float*>(style.data()) + std::min(made.phonemes.size() - 1, rows - 1) * kStyleSize;
    const std::array<std::int64_t, 2> idsShape = {1, static_cast<std::int64_t>(ids.size())};
    const std::array<std::int64_t, 2> styleShape = {1, static_cast<std::int64_t>(kStyleSize)};
    const std::array<std::int64_t, 1> speedShape = {1};
    std::array<OrtValue*, 3> inputs{};
    std::array<OrtValue*, 2> outputs{};
    bool ready = m_Runtime.Ok(api.CreateTensorWithDataAsOrtValue(m_Memory, ids.data(), ids.size() * sizeof(std::int64_t), idsShape.data(),
                                                                 idsShape.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &inputs[0]),
                              error) &&
                 m_Runtime.Ok(api.CreateTensorWithDataAsOrtValue(m_Memory, row, kStyleSize * sizeof(float), styleShape.data(), styleShape.size(),
                                                                 ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inputs[1]),
                              error) &&
                 m_Runtime.Ok(api.CreateTensorWithDataAsOrtValue(m_Memory, &speed, sizeof(float), speedShape.data(), speedShape.size(),
                                                                 ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inputs[2]),
                              error);
    constexpr std::array<const char*, 3> kInputs = {"input_ids", "style", "speed"};
    constexpr std::array<const char*, 2> kOutputs = {"waveform", "durations"};
    ready = ready && m_Runtime.Ok(api.Run(m_Session, nullptr, kInputs.data(), inputs.data(), inputs.size(), kOutputs.data(), kOutputs.size(),
                                          outputs.data()),
                                  error);
    const auto count = [&](OrtValue* value, std::size_t& elements)
    {
        OrtTensorTypeAndShapeInfo* shape = nullptr;
        if (!m_Runtime.Ok(api.GetTensorTypeAndShape(value, &shape), error))
            return false;
        const bool counted = m_Runtime.Ok(api.GetTensorShapeElementCount(shape, &elements), error);
        api.ReleaseTensorTypeAndShapeInfo(shape);
        return counted;
    };
    if (ready)
    {
        void* samples = nullptr;
        void* frames = nullptr;
        std::size_t sampleCount = 0, frameCount = 0;
        ready = count(outputs[0], sampleCount) && count(outputs[1], frameCount) &&
                m_Runtime.Ok(api.GetTensorMutableData(outputs[0], &samples), error) &&
                m_Runtime.Ok(api.GetTensorMutableData(outputs[1], &frames), error);
        if (ready && frameCount != ids.size())
        {
            error = "the model's durations are not one for each phoneme";
            ready = false;
        }
        if (ready)
        {
            made.samples.assign(static_cast<const float*>(samples), static_cast<const float*>(samples) + sampleCount);
            made.frames.assign(static_cast<const std::int64_t*>(frames), static_cast<const std::int64_t*>(frames) + frameCount);
        }
    }
    for (OrtValue* value : inputs)
        if (value != nullptr)
            api.ReleaseValue(value);
    for (OrtValue* value : outputs)
        if (value != nullptr)
            api.ReleaseValue(value);
    return ready;
}

} // namespace GameEngine::Speech
