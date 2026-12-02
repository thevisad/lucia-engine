#pragma once

#include "Mathematics/Vector4.h"
#include "Types/FlatMap.h"
#include "Types/Types.h"

#include <span>

namespace GameEngine::Animation
{

struct VrmAvatar;

/**
 * @brief What a VRM avatar's expressions at their weights do to its morph targets and material colors.
 *
 * VRM's rules: a binary expression counts 0 below a weight of 0.5 and 1 from it; while an expression that overrides
 * blink (or look-at, or the mouth) is on, the blink expressions (blink, blinkLeft, blinkRight; the look-at ones lookUp,
 * lookDown, lookLeft, lookRight; the mouth ones aa, ih, ou, ee, oh) count 0 when it blocks and are scaled by 1 minus its
 * weight when it blends; a morph target's weight is the sum of its binds' weights times their expressions' weights, at
 * most 1.
 */
struct VrmExpressionMix
{
    /// A material color the expressions move: the color is the material's own times (1 - Weight) plus Colors.
    struct ColorMix
    {
        Mathematics::Vector4 Colors{0.0f, 0.0f, 0.0f, 0.0f};
        float Weight = 0.0f;
    };

    /// The weight of every morph target any expression binds, keyed by Key(node, target), 0 for those of expressions
    /// that are off.
    FlatMap<uint64, float> Morphs;
    /// The base colors ("color" binds) the expressions move, by glTF material index.
    FlatMap<int32, ColorMix> BaseColors;

    static uint64 Key(int32 node, uint32 target)
    {
        return (static_cast<uint64>(static_cast<uint32>(node)) << 32u) | target;
    }

    /// Mixes the expressions of `avatar` at `weights` (by index in VrmAvatar::Expressions; a missing weight is 0).
    void Mix(const VrmAvatar& avatar, std::span<const float> weights);
};

} // namespace GameEngine::Animation
