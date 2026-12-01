#pragma once

#include <cstdint>
#include <vector>

namespace GameEngine::Engine::Renderer
{
// CORTAO's two lookup tables for sixteen rays. The occluder table is the
// 24x24x16 R16_UINT volume of ThirdParty/CORTAO's generator script.
inline constexpr uint32_t kCortaoRays = 16;
inline constexpr uint32_t kCortaoOccluderDirections = 24;
inline constexpr uint32_t kCortaoOccluderRadii = 16;
inline constexpr uint32_t kCortaoBentNormals = 1u << kCortaoRays;

/// One ray mask for each occluder direction (sphere map) and radius, x first.
std::vector<uint16_t> BuildCortaoOccluderTable();

/// The mean unoccluded direction for each ray mask: X and Y as two signed normalized
/// bytes, two masks to a word.
std::vector<uint32_t> BuildCortaoBentNormalTable();
} // namespace GameEngine::Engine::Renderer
