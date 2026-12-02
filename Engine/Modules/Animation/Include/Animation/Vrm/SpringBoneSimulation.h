#pragma once

#include "Types/Types.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <vector>

namespace GameEngine::Animation
{

struct PoseSampleWorkspace;
struct SkeletonData;
struct VrmAvatar;

/**
 * @brief The spring bones of one instance of a VRM avatar: hair, ears, a tail or a skirt that swing as the body moves
 *        and as the model moves in the world, and come back to rest.
 *
 * Each joint's tip is a point integrated by Verlet: it keeps a part of its speed (1 minus the drag force), springs back
 * toward the direction the bone has at rest under its parent (the stiffness), falls along the gravity direction, stays
 * at the bone's length from the joint, and is pushed out of the spring's sphere and capsule colliders. The joint then
 * turns so that the bone points at its tip. This is VRMC_springBone's model (and VRM 0.x's secondary animation); a
 * frame longer than 1/60 s is stepped in parts of at most 1/60 s, and a frame longer than 1/15 s counts as 1/15 s, so
 * a slow or stalled frame does not throw the bones.
 *
 * Tips are kept in the world, or in the axes of the spring's center node when it has one, so a spring follows the
 * motion of its center (the body) and swings only from the rest. The first step, and a step after the model moved
 * more than half a metre (at its scale) since the last, puts every tip at its rest.
 */
class SpringBoneSimulation
{
public:
    /// The joints and colliders of `avatar` whose nodes `skeleton` has (a glTF node is the bone of the same index).
    SpringBoneSimulation(const VrmAvatar& avatar, const SkeletonData& skeleton);

    /// Whether the avatar has no joint to swing.
    bool IsEmpty() const { return m_Joints.empty(); }

    /// Whether the springs rested after the last step and the model has not moved since: a step would change nothing.
    bool IsSettledAt(const glm::mat4& modelToWorld) const;

    /**
     * @brief Swings the spring bones of `pose` (the local poses of `skeleton`'s bones, sampled from a clip or the rest,
     *        with any turns applied) by `seconds`, and writes the joints' rotations into it.
     *
     * `modelToWorld` places the skeleton in the world. With `seconds` 0 the tips stay where they are and the joints
     * still turn toward them, so a re-sampled pose keeps its swing.
     */
    void Step(const SkeletonData& skeleton, PoseSampleWorkspace& pose, float seconds, const glm::mat4& modelToWorld);

private:
    struct Joint
    {
        uint32 Node = 0;
        int32 Parent = -1;
        // The tip in the node's axes at rest: the tail node's rest translation, or a point past the node.
        glm::vec3 LocalTip{0.0f, 1.0f, 0.0f};
        glm::quat RestRotation{1.0f, 0.0f, 0.0f, 0.0f};
        float HitRadius = 0.0f;
        float Stiffness = 1.0f;
        float GravityPower = 0.0f;
        glm::vec3 GravityDir{0.0f, -1.0f, 0.0f};
        float DragForce = 0.5f;
        int32 Center = -1;
        uint32 FirstCollider = 0;
        uint32 ColliderCount = 0;
        // The tip now and one step before, in the center's axes (the world without a center).
        glm::vec3 Tip{0.0f};
        glm::vec3 PreviousTip{0.0f};
    };

    struct Collider
    {
        uint32 Node = 0;
        bool Capsule = false;
        glm::vec3 Offset{0.0f};
        glm::vec3 Tail{0.0f};
        float Radius = 0.0f;
    };

    void BuildWorld(const SkeletonData& skeleton, const PoseSampleWorkspace& pose, const glm::mat4& modelToWorld);
    void UpdateSubtree(const PoseSampleWorkspace& pose, uint32 node);
    void SwingJoint(Joint& joint, PoseSampleWorkspace& pose, float seconds, bool reset);
    glm::vec3 Collide(const Joint& joint, glm::vec3 tip, const glm::vec3& head, float length) const;

    std::vector<Joint> m_Joints;
    std::vector<Collider> m_Colliders; // each joint's colliders, FirstCollider and on
    std::vector<int32> m_Parents;
    std::vector<std::vector<uint32>> m_Children;
    std::vector<uint32> m_Open; // UpdateSubtree's bones still to place
    std::vector<glm::mat4> m_World;
    float m_Scale = 1.0f; // the model's scale in the world, this step
    glm::mat4 m_LastModelToWorld{1.0f};
    bool m_Started = false;
    bool m_Settled = false;
};

} // namespace GameEngine::Animation
