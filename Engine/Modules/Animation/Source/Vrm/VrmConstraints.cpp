#include "Animation/Vrm/VrmConstraints.h"

#include "Animation/PoseToSkinMatrices.h"
#include "Animation/Skeleton/SkeletonData.h"
#include "Animation/Vrm/VrmAvatar.h"

#include <glm/gtc/matrix_transform.hpp>

namespace GameEngine::Animation
{

namespace
{

constexpr float kEpsilon = 1.0e-6f;

glm::quat RestRotation(const SkeletonData& skeleton, uint32 bone)
{
    const float* r = &skeleton.RestRotation[bone * 4u];
    return glm::normalize(glm::quat(r[3], r[0], r[1], r[2]));
}

// The rotation that turns unit vector `from` onto unit vector `to`.
glm::quat FromTo(const glm::vec3& from, const glm::vec3& to)
{
    const float cosine = glm::dot(from, to);
    if (cosine > 1.0f - kEpsilon)
        return {1.0f, 0.0f, 0.0f, 0.0f};
    if (cosine < -1.0f + kEpsilon)
    {
        glm::vec3 axis = glm::cross(glm::vec3(1.0f, 0.0f, 0.0f), from);
        if (glm::dot(axis, axis) < kEpsilon)
            axis = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), from);
        return glm::angleAxis(glm::pi<float>(), glm::normalize(axis));
    }
    const glm::vec3 axis = glm::cross(from, to);
    return glm::normalize(glm::quat(1.0f + cosine, axis.x, axis.y, axis.z));
}

// Where `bone` is in the model now, and how its parent is turned. (At most 4096 parents, so a broken hierarchy
// cannot hang.)
struct Placed
{
    glm::vec3 Position{0.0f};
    glm::quat ParentRotation{1.0f, 0.0f, 0.0f, 0.0f};
};

Placed PlaceOf(const SkeletonData& skeleton, const PoseSampleWorkspace& pose, uint32 bone)
{
    glm::mat4 world(1.0f);
    glm::quat parentRotation{1.0f, 0.0f, 0.0f, 0.0f};
    int32 at = static_cast<int32>(bone);
    for (int depth = 0; depth < 4096 && at >= 0 && static_cast<uint32>(at) < pose.Pose.size(); ++depth)
    {
        const PoseSampleWorkspace::TRS& trs = pose.Pose[static_cast<uint32>(at)];
        world = glm::translate(glm::mat4(1.0f), trs.t) * glm::mat4_cast(trs.r) * glm::scale(glm::mat4(1.0f), trs.s) * world;
        if (at != static_cast<int32>(bone))
            parentRotation = glm::normalize(trs.r) * parentRotation;
        at = skeleton.Parent[static_cast<uint32>(at)];
    }
    return {glm::vec3(world[3]), parentRotation};
}

} // namespace

VrmConstraints::VrmConstraints(const VrmAvatar& avatar, const SkeletonData& skeleton)
{
    const uint32 bones = skeleton.BoneCount;
    if (skeleton.Parent.size() < bones || skeleton.RestRotation.size() < static_cast<size_t>(bones) * 4u)
        return;
    for (const VrmAvatar::Constraint& source : avatar.Constraints)
    {
        if (source.Node < 0 || source.Source < 0 || static_cast<uint32>(source.Node) >= bones ||
            static_cast<uint32>(source.Source) >= bones)
            continue;
        Constraint constraint;
        constraint.Type = source.Type;
        constraint.Node = static_cast<uint32>(source.Node);
        constraint.Source = static_cast<uint32>(source.Source);
        const glm::vec3 axis(source.Axis.x, source.Axis.y, source.Axis.z);
        constraint.Axis = glm::dot(axis, axis) > kEpsilon ? glm::normalize(axis) : glm::vec3(1.0f, 0.0f, 0.0f);
        constraint.Weight = source.Weight;
        constraint.NodeRest = RestRotation(skeleton, constraint.Node);
        constraint.SourceRestInverse = glm::inverse(RestRotation(skeleton, constraint.Source));
        m_Constraints.push_back(constraint);
    }
}

void VrmConstraints::Apply(const SkeletonData& skeleton, PoseSampleWorkspace& pose) const
{
    for (const Constraint& constraint : m_Constraints)
    {
        if (constraint.Node >= pose.Pose.size() || constraint.Source >= pose.Pose.size())
            continue;
        glm::quat target = constraint.NodeRest;
        switch (constraint.Type)
        {
            case VrmAvatar::Constraint::Kind::Rotation:
                // The source's turn from its rest, in the parents' axes, on the node's rest.
                target = glm::normalize(pose.Pose[constraint.Source].r) * constraint.SourceRestInverse * constraint.NodeRest;
                break;
            case VrmAvatar::Constraint::Kind::Roll:
            {
                // That turn in the node's axes, less its swing: the part about the roll axis.
                const glm::quat turned =
                    glm::normalize(pose.Pose[constraint.Source].r) * constraint.SourceRestInverse * constraint.NodeRest;
                const glm::quat delta = glm::inverse(constraint.NodeRest) * turned;
                target = constraint.NodeRest * FromTo(delta * constraint.Axis, constraint.Axis) * delta;
                break;
            }
            case VrmAvatar::Constraint::Kind::Aim:
            {
                const Placed node = PlaceOf(skeleton, pose, constraint.Node);
                const glm::vec3 toSource = PlaceOf(skeleton, pose, constraint.Source).Position - node.Position;
                if (glm::dot(toSource, toSource) < kEpsilon)
                    continue;
                const glm::vec3 aim = node.ParentRotation * constraint.NodeRest * constraint.Axis;
                target = glm::inverse(node.ParentRotation) * FromTo(glm::normalize(aim), glm::normalize(toSource)) *
                         node.ParentRotation * constraint.NodeRest;
                break;
            }
        }
        pose.Pose[constraint.Node].r = glm::normalize(glm::slerp(constraint.NodeRest, glm::normalize(target), constraint.Weight));
        if (constraint.Node < pose.ChangedRotation.size())
            pose.ChangedRotation[constraint.Node] = 1u;
    }
}

} // namespace GameEngine::Animation
