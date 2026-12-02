#include "Animation/Vrm/HumanoidClipRetarget.h"

#include "Animation/Skeleton/SkeletonData.h"
#include "Animation/Vrm/VrmAvatar.h"
#include "Types/StringId.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <cmath>
#include <unordered_map>

namespace GameEngine::Animation
{

namespace
{

constexpr float kMinimumHipsHeight = 1.0e-3f;

glm::quat RestRotation(const SkeletonData& skeleton, uint32 bone)
{
    const float* r = &skeleton.RestRotation[bone * 4u];
    return glm::normalize(glm::quat(r[3], r[0], r[1], r[2]));
}

// The rotation of `bone` in the model at rest; the identity for -1, the model itself. (At most 4096 parents, so a
// broken hierarchy cannot hang.)
glm::quat WorldRestRotation(const SkeletonData& skeleton, int32 bone)
{
    glm::quat world{1.0f, 0.0f, 0.0f, 0.0f};
    for (int depth = 0; depth < 4096 && bone >= 0 && static_cast<uint32>(bone) < skeleton.BoneCount; ++depth)
    {
        world = RestRotation(skeleton, static_cast<uint32>(bone)) * world;
        bone = skeleton.Parent[static_cast<uint32>(bone)];
    }
    return world;
}

// The matrix of `bone` in the model at rest; the identity for -1.
glm::mat4 WorldRestMatrix(const SkeletonData& skeleton, int32 bone)
{
    glm::mat4 world(1.0f);
    for (int depth = 0; depth < 4096 && bone >= 0 && static_cast<uint32>(bone) < skeleton.BoneCount; ++depth)
    {
        world = glm::make_mat4(&skeleton.RestLocalMatrix[static_cast<uint32>(bone) * 16u]) * world;
        bone = skeleton.Parent[static_cast<uint32>(bone)];
    }
    return world;
}

glm::quat ToQuat(const float value[4])
{
    return {value[3], value[0], value[1], value[2]};
}

void Store(const glm::quat& value, float out[4])
{
    out[0] = value.x;
    out[1] = value.y;
    out[2] = value.z;
    out[3] = value.w;
}

// Half a turn about Y, the way a VRM 0.x avatar faces against a VRM 1.0 one: x and z change sign. Linear, so a
// cubic spline's tangents turn the same way.
glm::quat TurnedHalfRound(const glm::quat& value)
{
    return {value.w, -value.x, value.y, -value.z};
}

// How one humanoid bone's keys go from the animation file's bone axes to the avatar's: before * key * after.
struct BoneMapping
{
    uint32 Target = 0;
    glm::quat SourceParent{1.0f, 0.0f, 0.0f, 0.0f};
    glm::quat SourceBoneInverse{1.0f, 0.0f, 0.0f, 0.0f};
    glm::quat TargetParentInverse{1.0f, 0.0f, 0.0f, 0.0f};
    glm::quat TargetParentTimesRest{1.0f, 0.0f, 0.0f, 0.0f};
};

glm::quat MapRotation(const BoneMapping& mapping, const glm::quat& value, bool halfRound)
{
    glm::quat humanoid = mapping.SourceParent * value * mapping.SourceBoneInverse;
    if (halfRound)
        humanoid = TurnedHalfRound(humanoid);
    return mapping.TargetParentInverse * humanoid * mapping.TargetParentTimesRest;
}

// How the hips' translation keys go from under the file's hips' parent to under the avatar's.
struct HipsMapping
{
    glm::mat4 SourceParent{1.0f};
    glm::mat4 TargetParentInverse{1.0f};
    float Scale = 1.0f;
};

// Maps a point (w 1) or a tangent (w 0).
void MapHips(const HipsMapping& mapping, float value[3], float w, bool halfRound)
{
    glm::vec3 model = glm::vec3(mapping.SourceParent * glm::vec4(value[0], value[1], value[2], w)) * mapping.Scale;
    if (halfRound)
        model = {-model.x, model.y, -model.z};
    const glm::vec3 local(mapping.TargetParentInverse * glm::vec4(model, w));
    value[0] = local.x;
    value[1] = local.y;
    value[2] = local.z;
}

bool HasRest(const SkeletonData& skeleton)
{
    return skeleton.RestRotation.size() >= skeleton.BoneCount * 4u &&
           skeleton.RestLocalMatrix.size() >= skeleton.BoneCount * 16u && skeleton.Parent.size() >= skeleton.BoneCount;
}

AnimChannel MappedChannel(const AnimChannel& source, const SkeletonData& target, uint32 bone)
{
    AnimChannel channel;
    channel.boneIndex = bone;
    channel.targetName = bone < target.BoneNames.size() ? String(target.BoneNames[bone]) : String();
    channel.targetNameId = channel.targetName.empty() ? 0u : HashStringId(channel.targetName);
    channel.path = source.path;
    channel.interp = source.interp;
    channel.preInfinity = source.preInfinity;
    channel.postInfinity = source.postInfinity;
    channel.keys = source.keys;
    return channel;
}

} // namespace

std::vector<AnimChannel> RetargetHumanoidClip(std::span<const AnimChannel> sourceChannels, const SkeletonData& source,
                                              const VrmAnimationHumanoid& sourceHumanoid, const SkeletonData& target,
                                              const VrmAvatar& targetAvatar)
{
    std::vector<AnimChannel> result;
    if (!HasRest(source) || !HasRest(target))
        return result;

    // The avatar's bone of each of the file's humanoid nodes.
    std::unordered_map<uint32, BoneMapping> mappings;
    for (const VrmAvatar::HumanBone& bone : sourceHumanoid.HumanBones)
    {
        const int32 targetNode = targetAvatar.HumanBoneNode(bone.Name);
        if (bone.Node < 0 || static_cast<uint32>(bone.Node) >= source.BoneCount || targetNode < 0 ||
            static_cast<uint32>(targetNode) >= target.BoneCount)
            continue;
        const uint32 sourceNode = static_cast<uint32>(bone.Node);
        const uint32 targetBone = static_cast<uint32>(targetNode);
        const glm::quat targetParent = WorldRestRotation(target, target.Parent[targetBone]);
        mappings[sourceNode] = {targetBone,
                                WorldRestRotation(source, source.Parent[sourceNode]),
                                glm::inverse(WorldRestRotation(source, static_cast<int32>(sourceNode))),
                                glm::inverse(targetParent),
                                targetParent * RestRotation(target, targetBone)};
    }

    const bool halfRound = targetAvatar.Version == VrmAvatar::SpecVersion::Vrm0;
    const int32 sourceHips = sourceHumanoid.HumanBoneNode("hips");
    const int32 targetHips = targetAvatar.HumanBoneNode("hips");
    for (const AnimChannel& channel : sourceChannels)
    {
        const auto found = mappings.find(channel.boneIndex);
        if (found == mappings.end())
            continue;
        const BoneMapping& mapping = found->second;
        if (channel.path == AnimPath::Rotation)
        {
            AnimChannel mapped = MappedChannel(channel, target, mapping.Target);
            for (AnimKeyframe& key : mapped.keys)
            {
                Store(glm::normalize(MapRotation(mapping, ToQuat(key.rotation), halfRound)), key.rotation);
                if (channel.interp == AnimInterp::CubicSpline)
                {
                    Store(MapRotation(mapping, ToQuat(key.inTangent), halfRound), key.inTangent);
                    Store(MapRotation(mapping, ToQuat(key.outTangent), halfRound), key.outTangent);
                }
            }
            result.push_back(std::move(mapped));
        }
        else if (channel.path == AnimPath::Translation && static_cast<int32>(channel.boneIndex) == sourceHips)
        {
            // Into the model's axes, scaled from the file's hips height to the avatar's, then under the avatar's hips'
            // parent.
            const float sourceHeight = WorldRestMatrix(source, sourceHips)[3].y;
            const float targetHeight = WorldRestMatrix(target, targetHips)[3].y;
            const HipsMapping hips{WorldRestMatrix(source, source.Parent[channel.boneIndex]),
                                   glm::inverse(WorldRestMatrix(target, target.Parent[mapping.Target])),
                                   std::fabs(sourceHeight) > kMinimumHipsHeight ? targetHeight / sourceHeight : 1.0f};
            AnimChannel mapped = MappedChannel(channel, target, mapping.Target);
            for (AnimKeyframe& key : mapped.keys)
            {
                MapHips(hips, key.translation, 1.0f, halfRound);
                if (channel.interp == AnimInterp::CubicSpline)
                {
                    MapHips(hips, key.inTangent, 0.0f, halfRound);
                    MapHips(hips, key.outTangent, 0.0f, halfRound);
                }
            }
            result.push_back(std::move(mapped));
        }
    }
    return result;
}

} // namespace GameEngine::Animation
