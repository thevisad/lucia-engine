#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace GameEngine::Engine::Renderer
{
/// The estimator behind the AmbientOcclusion node.
enum class AmbientOcclusionMethod : uint32_t
{
    Gtao,
    Cortao
};

/// The spatial filter after the CORTAO main pass. Engine is the GTAO denoiser.
enum class CortaoFilter : uint32_t
{
    None,
    Small,
    Large,
    Engine
};

/// The sample counts the build compiles a CORTAO package for.
inline constexpr std::array<uint32_t, 7> kCortaoSampleCounts = {4, 6, 8, 12, 16, 24, 32};

struct CortaoSettings
{
    uint32_t Samples = 16;
    bool BentNormals = true;
    CortaoFilter Filter = CortaoFilter::Large;
    /// The largest sampling radius, as a fraction of the view height.
    float ScreenRadius = 0.2f;
};

inline bool ParseAmbientOcclusionMethod(std::string_view name, AmbientOcclusionMethod& out)
{
    if (name == "gtao")
        out = AmbientOcclusionMethod::Gtao;
    else if (name == "cortao")
        out = AmbientOcclusionMethod::Cortao;
    else
        return false;
    return true;
}

inline bool ParseCortaoFilter(std::string_view name, CortaoFilter& out)
{
    if (name == "none")
        out = CortaoFilter::None;
    else if (name == "small")
        out = CortaoFilter::Small;
    else if (name == "large")
        out = CortaoFilter::Large;
    else if (name == "engine")
        out = CortaoFilter::Engine;
    else
        return false;
    return true;
}

/// The random seed of one frame. CORTAO takes one seed from each 16-bit half, and two
/// equal halves tie its sample rotation to its radius dither, so a constant seed is
/// never zero.
inline uint32_t CortaoRandomSeed(uint64_t frame, bool temporal)
{
    constexpr uint32_t kGolden = 0x9E3779B9u;
    uint32_t h = temporal ? static_cast<uint32_t>(frame) * kGolden + kGolden : kGolden;
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    return h ^ (h >> 16);
}
} // namespace GameEngine::Engine::Renderer
