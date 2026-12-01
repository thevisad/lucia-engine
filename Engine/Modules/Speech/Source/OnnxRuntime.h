#pragma once

#include "onnxruntime_c_api.h"

#include <string>
#include <vector>

namespace GameEngine::Speech
{

/// ONNX Runtime (libonnxruntime, beside the executable), loaded when a voice first opens, so a game without one carries
/// none of its cost. Its WebGPU provider, when it is there too, runs models on any vendor's GPU.
class OnnxRuntime
{
  public:
    /// The runtime, or null with the reason in `error`.
    static const OnnxRuntime* Load(std::string& error);

    const OrtApi& Api() const { return *m_Api; }
    OrtEnv* Environment() const { return m_Environment; }
    /// The dedicated GPU to run on; null when there is none.
    const OrtEpDevice* Gpu() const { return m_Gpu; }

    /// Frees a status, and returns whether it was a success; its reason goes to `error`.
    bool Ok(OrtStatus* status, std::string& error) const;

  private:
    bool LoadFrom(std::string& error);
    void FindGpu();

    const OrtApi* m_Api = nullptr;
    OrtEnv* m_Environment = nullptr;
    const OrtEpDevice* m_Gpu = nullptr;
};

} // namespace GameEngine::Speech
