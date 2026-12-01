// BuildCortaoOccluderTable is a port of OccluderLookupTableGenerator.py of CORTAO,
// Copyright (c) 2026 Daniel Isheden, MIT License (ThirdParty/CORTAO/LICENSE.txt).
#include "Engine/Rendering/AmbientOcclusion/CortaoTables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace GameEngine::Engine::Renderer
{
namespace
{
struct Direction
{
    double X, Y, Z;
};

// CORTAO's cosine-weighted ray set (cortao_rayDirection).
std::array<Direction, kCortaoRays> RayDirections()
{
    const double goldenAngle = std::numbers::pi * (3.0 - std::sqrt(5.0));
    std::array<Direction, kCortaoRays> rays{};
    for (uint32_t i = 0; i < kCortaoRays; ++i)
    {
        const double angle = i * goldenAngle;
        const double radius = std::sqrt((i + 0.5) / kCortaoRays);
        rays[i].X = std::cos(angle) * radius;
        rays[i].Y = std::sin(angle) * radius;
        rays[i].Z = std::sqrt(1.0 - rays[i].X * rays[i].X - rays[i].Y * rays[i].Y);
    }
    return rays;
}

Direction DecodeSphereMap(double x, double y)
{
    const double ex = x * 2.0 - 1.0;
    const double ey = y * 2.0 - 1.0;
    const double z = std::max(1.0 - ex * ex - ey * ey, 0.0);
    const double scale = 2.0 * std::sqrt(z);
    return {ex * scale, ey * scale, z * 2.0 - 1.0};
}

int8_t SignedNormalizedByte(double value)
{
    return static_cast<int8_t>(std::lround(std::clamp(value, -1.0, 1.0) * 127.0));
}
} // namespace

std::vector<uint16_t> BuildCortaoOccluderTable()
{
    constexpr uint32_t kSize = kCortaoOccluderDirections;
    const auto rays = RayDirections();
    std::vector<uint16_t> table(size_t(kSize) * kSize * kCortaoOccluderRadii, 0);
    for (uint32_t layer = 0; layer < kCortaoOccluderRadii; ++layer)
    {
        const double occluderRadius = std::numbers::sqrt2 * (layer + 0.5) / kCortaoOccluderRadii;
        const double occluderCosAngle = 1.0 - occluderRadius * occluderRadius * 0.5;
        uint16_t* texels = table.data() + size_t(layer) * kSize * kSize;
        // Every ray is blocked by at least the texel closest to it.
        std::array<double, kCortaoRays> closestCosAngle;
        closestCosAngle.fill(-1.0);
        std::array<uint32_t, kCortaoRays> closestTexel{};
        for (uint32_t y = 0; y < kSize; ++y)
            for (uint32_t x = 0; x < kSize; ++x)
            {
                const Direction d = DecodeSphereMap((x + 0.5) / kSize, (y + 0.5) / kSize);
                if (d.Z == -1.0)
                    continue;
                for (uint32_t i = 0; i < kCortaoRays; ++i)
                {
                    const double cosAngle = d.X * rays[i].X + d.Y * rays[i].Y + d.Z * rays[i].Z;
                    if (cosAngle > closestCosAngle[i])
                    {
                        closestCosAngle[i] = cosAngle;
                        closestTexel[i] = y * kSize + x;
                    }
                    if (cosAngle > occluderCosAngle)
                        texels[y * kSize + x] |= static_cast<uint16_t>(1u << i);
                }
            }
        for (uint32_t i = 0; i < kCortaoRays; ++i)
            texels[closestTexel[i]] |= static_cast<uint16_t>(1u << i);
    }
    return table;
}

std::vector<uint32_t> BuildCortaoBentNormalTable()
{
    const auto rays = RayDirections();
    std::vector<uint32_t> table(kCortaoBentNormals / 2, 0);
    for (uint32_t mask = 0; mask < kCortaoBentNormals; ++mask)
    {
        Direction sum{0.0, 0.0, 0.0};
        for (uint32_t i = 0; i < kCortaoRays; ++i)
            if ((mask & (1u << i)) == 0)
            {
                sum.X += rays[i].X;
                sum.Y += rays[i].Y;
                sum.Z += rays[i].Z;
            }
        const double length = std::sqrt(sum.X * sum.X + sum.Y * sum.Y + sum.Z * sum.Z);
        const double scale = length > 0.0 ? 1.0 / length : 0.0;
        const uint32_t x = static_cast<uint8_t>(SignedNormalizedByte(sum.X * scale));
        const uint32_t y = static_cast<uint8_t>(SignedNormalizedByte(sum.Y * scale));
        table[mask >> 1] |= (x | (y << 8)) << ((mask & 1u) * 16u);
    }
    return table;
}
} // namespace GameEngine::Engine::Renderer
