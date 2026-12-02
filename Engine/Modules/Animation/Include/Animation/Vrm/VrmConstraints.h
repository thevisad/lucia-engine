#pragma once

#include "Animation/Vrm/VrmAvatar.h"
#include "Types/Types.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <vector>

namespace GameEngine::Animation
{

struct PoseSampleWorkspace;
struct SkeletonData;

/**
 * @brief The node constraints of a VRM avatar (VRMC_node_constraint): helper bones that follow the humanoid, such as a
 *        sleeve that aims at the elbow, a forearm twist that takes part of the hand's roll, or an accessory that turns
 *        with the arm it is fixed to.
 *
 * A rotation constraint turns its node from its rest as its source turns from the source's rest; a roll constraint
 * takes only the part of that turn about its axis; an aim constraint turns its node so that its axis points at its
 * source. Each blends from its node's rest by its weight. They read the pose a clip and the bone turns made, and run
 * before the spring bones, so the springs hang from where the constraints put them. Without constraints the pose is left
 * as it is.
 */
class VrmConstraints
{
public:
    /// The constraints of `avatar` whose node and source `skeleton` has.
    VrmConstraints(const VrmAvatar& avatar, const SkeletonData& skeleton);

    /// Whether the avatar has none.
    bool IsEmpty() const { return m_Constraints.empty(); }

    /// Turns the constrained bones of `pose` (the local poses of `skeleton`'s bones), parents before children.
    void Apply(const SkeletonData& skeleton, PoseSampleWorkspace& pose) const;

private:
    struct Constraint
    {
        VrmAvatar::Constraint::Kind Type = VrmAvatar::Constraint::Kind::Rotation;
        uint32 Node = 0;
        uint32 Source = 0;
        glm::vec3 Axis{1.0f, 0.0f, 0.0f};
        float Weight = 1.0f;
        glm::quat NodeRest{1.0f, 0.0f, 0.0f, 0.0f};
        glm::quat SourceRestInverse{1.0f, 0.0f, 0.0f, 0.0f};
    };

    std::vector<Constraint> m_Constraints;
};

} // namespace GameEngine::Animation
