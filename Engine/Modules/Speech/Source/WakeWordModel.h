#pragma once

#include "OnnxRuntime.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace GameEngine::Speech
{

/// What a wake word part's description (wake_word.json) names, with its folder's paths made whole.
struct WakeWordPart
{
    std::string id;
    std::vector<std::string> words;
    float threshold = 0.5f;
    std::string melSpectrogram;
    std::string embedding;
    std::string classifier;
    /// How many 80 ms steps apart the embeddings that the classifier reads are.
    std::int32_t embeddingSteps = 1;

    /// Reads a wake_word.json and checks that its files are there with the sizes it names.
    bool Read(const std::string& path, std::string& error);
};

/// The models of a wake word, in openWakeWord's design: a mel spectrogram of the audio, Google's speech embedding of the
/// last 0.775 s of it, and a classifier of the last embeddings that scores the word from 0 to 1. Each runs on one
/// processor thread. Used by one thread at a time.
class WakeWordModel
{
  public:
    /// The audio it listens to at once: 80 ms at 16 kHz.
    static constexpr std::size_t kStepSamples = 1280;

    static std::unique_ptr<WakeWordModel> Open(const OnnxRuntime& runtime, const WakeWordPart& part, std::string& error);
    ~WakeWordModel();
    WakeWordModel(const WakeWordModel&) = delete;
    WakeWordModel& operator=(const WakeWordModel&) = delete;

    /// Listens to the next kStepSamples samples. `score` is the classifier's, or negative where it did not run: between
    /// embeddings, and while all the audio it would read is quiet.
    bool Step(std::span<const std::int16_t> samples, float& score, std::string& error);

    /// Forgets what it heard: the next audio comes after silence.
    void Reset();

  private:
    struct Session
    {
        OrtSession* session = nullptr;
        std::string input;
        std::string output;
    };

    explicit WakeWordModel(const OnnxRuntime& runtime) : m_Runtime(runtime) {}
    bool OpenSession(const std::string& path, Session& session, std::string& error);
    bool Run(const Session& session, std::span<float> input, std::span<const std::int64_t> shape, std::vector<float>& output,
             std::string& error);
    bool Embed(std::string& error);

    const OnnxRuntime& m_Runtime;
    OrtMemoryInfo* m_Memory = nullptr;
    Session m_Mel;
    Session m_Embedding;
    Session m_Classifier;
    std::int32_t m_Embeddings = 0;
    std::int32_t m_EmbeddingSteps = 1;

    // The last samples (the mel spectrogram's context and the new step), the mel frames the embeddings read, and the
    // embeddings the classifier reads, oldest first; an embedding is made when the classifier first needs it.
    std::vector<float> m_Audio;
    std::vector<float> m_Frames;
    std::vector<float> m_Silence;
    std::vector<float> m_Vectors;
    std::vector<bool> m_Made;
    std::vector<float> m_Batch;
    std::vector<float> m_Output;
    std::int64_t m_Steps = 0;
    std::int32_t m_QuietSteps = 0;
};

} // namespace GameEngine::Speech
