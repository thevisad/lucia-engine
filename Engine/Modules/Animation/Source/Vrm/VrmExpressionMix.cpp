#include "Animation/Vrm/VrmExpressionMix.h"

#include "Animation/Vrm/VrmAvatar.h"

#include <algorithm>
#include <string_view>

namespace GameEngine::Animation
{

namespace
{

enum class OverrideGroup : uint8
{
    None,
    Blink,
    LookAt,
    Mouth,
};

OverrideGroup GroupOf(const VrmAvatar::Expression& expression)
{
    if (!expression.IsPreset)
        return OverrideGroup::None;
    const std::string_view name = expression.Name;
    if (name == "blink" || name == "blinkLeft" || name == "blinkRight")
        return OverrideGroup::Blink;
    if (name == "lookUp" || name == "lookDown" || name == "lookLeft" || name == "lookRight")
        return OverrideGroup::LookAt;
    if (name == "aa" || name == "ih" || name == "ou" || name == "ee" || name == "oh")
        return OverrideGroup::Mouth;
    return OverrideGroup::None;
}

float Effective(const VrmAvatar::Expression& expression, float weight)
{
    const float clamped = std::clamp(weight, 0.0f, 1.0f);
    return expression.IsBinary ? (clamped >= 0.5f ? 1.0f : 0.0f) : clamped;
}

// How much of a group is left by one expression that overrides it at `weight`.
float Left(VrmAvatar::Override override, float weight)
{
    switch (override)
    {
        case VrmAvatar::Override::Block: return weight > 0.0f ? 0.0f : 1.0f;
        case VrmAvatar::Override::Blend: return 1.0f - weight;
        case VrmAvatar::Override::None: break;
    }
    return 1.0f;
}

} // namespace

void VrmExpressionMix::Mix(const VrmAvatar& avatar, std::span<const float> weights)
{
    Morphs.Clear();
    BaseColors.Clear();
    const size_t count = avatar.Expressions.size();
    float blink = 1.0f;
    float lookAt = 1.0f;
    float mouth = 1.0f;
    for (size_t i = 0; i < count; ++i)
    {
        const VrmAvatar::Expression& expression = avatar.Expressions[i];
        const float weight = Effective(expression, i < weights.size() ? weights[i] : 0.0f);
        blink *= Left(expression.OverrideBlink, weight);
        lookAt *= Left(expression.OverrideLookAt, weight);
        mouth *= Left(expression.OverrideMouth, weight);
    }
    for (size_t i = 0; i < count; ++i)
    {
        const VrmAvatar::Expression& expression = avatar.Expressions[i];
        float weight = Effective(expression, i < weights.size() ? weights[i] : 0.0f);
        switch (GroupOf(expression))
        {
            case OverrideGroup::Blink: weight *= blink; break;
            case OverrideGroup::LookAt: weight *= lookAt; break;
            case OverrideGroup::Mouth: weight *= mouth; break;
            case OverrideGroup::None: break;
        }
        for (const VrmAvatar::MorphBind& bind : expression.MorphBinds)
        {
            float& morph = Morphs.GetOrInsert(Key(bind.Node, bind.Target));
            morph = std::min(1.0f, morph + weight * bind.Weight);
        }
        for (const VrmAvatar::ColorBind& bind : expression.ColorBinds)
        {
            if (bind.Type != "color")
                continue;
            ColorMix& color = BaseColors.GetOrInsert(bind.Material);
            color.Colors = color.Colors + bind.Target * weight;
            color.Weight += weight;
        }
    }
}

} // namespace GameEngine::Animation
