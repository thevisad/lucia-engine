#pragma once

#include "Animation/AnimationClip.h"

#include <span>
#include <vector>

namespace GameEngine::Animation
{

struct SkeletonData;
struct VrmAnimationHumanoid;
struct VrmAvatar;

/**
 * @brief The channels that play a humanoid clip of a VRM animation (.vrma) on a VRM avatar's skeleton.
 *
 * The clip moves the animation file's humanoid nodes from the file's rest pose. Each rotation key is taken out of the
 * file's bone axes into the humanoid's (the rotation of the bone in the world, from its rest, under a parent at rest:
 * parent's world rest times key times the inverse of the bone's world rest) and put into the avatar's bone axes the
 * same way, so a bone turns as far and the same way whatever the two skeletons' bone axes are. A VRM 0.x avatar faces
 * -Z, so its rotations and the hips' motion are turned half round about Y. The hips' translation is taken into the
 * model's axes and scaled by the ratio of the avatar's hips height to the file's. Channels of bones the avatar does
 * not have, translations of other bones, scales and morph weights are left out.
 *
 * @param sourceChannels The clip's channels, keyed on the animation file's nodes (the bones of `source`).
 * @param source         The animation file's skeleton: its nodes at rest.
 * @param sourceHumanoid Which of the file's nodes is which humanoid bone.
 * @param target         The avatar's skeleton.
 * @param targetAvatar   The avatar: its humanoid bones and its VRM version.
 * @return The channels, keyed on the avatar's bones by index and name.
 */
std::vector<AnimChannel> RetargetHumanoidClip(std::span<const AnimChannel> sourceChannels, const SkeletonData& source,
                                              const VrmAnimationHumanoid& sourceHumanoid, const SkeletonData& target,
                                              const VrmAvatar& targetAvatar);

} // namespace GameEngine::Animation
