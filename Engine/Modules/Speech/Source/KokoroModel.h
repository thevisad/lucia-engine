#pragma once

#include "OnnxRuntime.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace GameEngine::Speech
{

/// What a voice part's description names, with its folder's paths made whole.
struct VoicePart
{
    std::string id;
    std::string model;
    std::string style;
    std::string vocabulary;
    std::vector<std::string> lexicons;
    std::uint32_t sampleRate = 24000;
    std::uint32_t frameHop = 600;
    float speed = 1.0f;

    /// Reads a voice_part.json and checks that its files are there with the sizes it names.
    bool Read(const std::string& path, std::string& error);
};

/// Speech made from phonemes: its samples, and how many frames each phoneme lasts (the pads before and after included).
struct MadeSpeech
{
    std::vector<float> samples;
    std::vector<std::int64_t> frames;
    std::u32string phonemes;
};

/// A Kokoro model in its ONNX form (input_ids, style, speed; waveform, durations). Used by one thread at a time.
class KokoroModel
{
  public:
    static std::unique_ptr<KokoroModel> Open(const OnnxRuntime& runtime, const VoicePart& part, bool gpu, std::string& error);
    ~KokoroModel();
    KokoroModel(const KokoroModel&) = delete;
    KokoroModel& operator=(const KokoroModel&) = delete;

    /// Makes the speech of some phonemes; symbols the model does not know are passed over.
    bool Make(std::u32string_view phonemes, float speed, MadeSpeech& made, std::string& error);
    bool OnGpu() const { return m_OnGpu; }

    /// The phonemes the model reads at once.
    static constexpr std::size_t kMostPhonemes = 510;

  private:
    explicit KokoroModel(const OnnxRuntime& runtime) : m_Runtime(runtime) {}
    bool ReadFiles(const VoicePart& part, std::string& error);

    const OnnxRuntime& m_Runtime;
    OrtSession* m_Session = nullptr;
    OrtMemoryInfo* m_Memory = nullptr;
    std::unordered_map<char32_t, std::int64_t> m_Vocabulary;
    std::vector<float> m_Style;
    bool m_OnGpu = false;
};

} // namespace GameEngine::Speech
