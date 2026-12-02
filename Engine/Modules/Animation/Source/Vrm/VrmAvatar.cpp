#include "Animation/Vrm/VrmAvatar.h"

#include <algorithm>

namespace GameEngine::Animation
{

namespace
{

int32 FindHumanBoneNode(const std::vector<VrmAvatar::HumanBone>& bones, std::string_view name)
{
    const auto found = std::find_if(bones.begin(), bones.end(),
                                    [&](const VrmAvatar::HumanBone& bone) { return bone.Name == name; });
    return found == bones.end() ? -1 : found->Node;
}

} // namespace

int32 VrmAvatar::HumanBoneNode(std::string_view name) const
{
    return FindHumanBoneNode(HumanBones, name);
}

int32 VrmAvatar::FindExpression(std::string_view name) const
{
    const auto found = std::find_if(Expressions.begin(), Expressions.end(),
                                    [&](const Expression& expression) { return expression.Name == name; });
    return found == Expressions.end() ? -1 : static_cast<int32>(found - Expressions.begin());
}

int32 VrmAnimationHumanoid::HumanBoneNode(std::string_view name) const
{
    return FindHumanBoneNode(HumanBones, name);
}

} // namespace GameEngine::Animation
