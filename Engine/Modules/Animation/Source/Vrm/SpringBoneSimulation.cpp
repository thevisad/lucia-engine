#include "Animation/Vrm/SpringBoneSimulation.h"

#include "Animation/PoseToSkinMatrices.h"
#include "Animation/Skeleton/SkeletonData.h"
#include "Animation/Vrm/VrmAvatar.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>

namespace GameEngine::Animation
{

namespace
{

// The step the integration takes at most, and the longest frame it integrates (a longer one counts as this long).
constexpr float kMaxStepSeconds = 1.0f / 60.0f;
constexpr float kMaxFrameSeconds = 1.0f / 15.0f;
// A model that moves farther in one frame, at its scale, jumped: its tips start again at rest.
constexpr float kJumpMetres = 0.5f;
// The tips rest once none moves farther in a step, at the model's scale.
constexpr float kRestMetres = 1.0e-5f;
// How far past a bone without a tail node its tip lies (UniVRM's VRM 0.x rule).
constexpr float kLeafTipMetres = 0.07f;
constexpr float kEpsilon = 1.0e-6f;

glm::vec3 ToGlm(const Mathematics::Vector3& v)
{
    return {v.x, v.y, v.z};
}

glm::vec3 TransformPoint(const glm::mat4& matrix, const glm::vec3& point)
{
    return glm::vec3(matrix * glm::vec4(point, 1.0f));
}

glm::quat RotationOf(const glm::mat4& matrix)
{
    const glm::mat3 basis(matrix);
    const glm::vec3 x = glm::normalize(basis[0]);
    const glm::vec3 y = glm::normalize(basis[1]);
    const glm::vec3 z = glm::normalize(basis[2]);
    return glm::normalize(glm::quat_cast(glm::mat3(x, y, z)));
}

float ScaleOf(const glm::mat4& matrix)
{
    return glm::length(glm::vec3(matrix[0]));
}

glm::mat4 LocalMatrix(const PoseSampleWorkspace::TRS& trs)
{
    return glm::translate(glm::mat4(1.0f), trs.t) * glm::mat4_cast(trs.r) * glm::scale(glm::mat4(1.0f), trs.s);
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

// The point of segment a..b nearest `point`.
glm::vec3 NearestOnSegment(const glm::vec3& a, const glm::vec3& b, const glm::vec3& point)
{
    const glm::vec3 along = b - a;
    const float lengthSquared = glm::dot(along, along);
    if (lengthSquared < kEpsilon)
        return a;
    return a + along * std::clamp(glm::dot(point - a, along) / lengthSquared, 0.0f, 1.0f);
}

// The rest world matrix of every bone of `skeleton`.
std::vector<glm::mat4> RestWorld(const SkeletonData& skeleton)
{
    std::vector<glm::mat4> world(skeleton.BoneCount, glm::mat4(1.0f));
    const bool hasRest = skeleton.RestLocalMatrix.size() >= static_cast<size_t>(skeleton.BoneCount) * 16u;
    for (uint32 bone : skeleton.TopologicalOrder)
    {
        if (bone >= skeleton.BoneCount)
            continue;
        const glm::mat4 local = hasRest ? glm::make_mat4(&skeleton.RestLocalMatrix[bone * 16u]) : glm::mat4(1.0f);
        const int32 parent = skeleton.Parent[bone];
        world[bone] = parent >= 0 ? world[static_cast<uint32>(parent)] * local : local;
    }
    return world;
}

} // namespace

SpringBoneSimulation::SpringBoneSimulation(const VrmAvatar& avatar, const SkeletonData& skeleton)
{
    const uint32 bones = skeleton.BoneCount;
    if (skeleton.Parent.size() < bones || skeleton.RestRotation.size() < static_cast<size_t>(bones) * 4u ||
        skeleton.RestTranslation.size() < static_cast<size_t>(bones) * 3u)
        return;
    m_Children.resize(bones);
    m_Parents.assign(skeleton.Parent.begin(), skeleton.Parent.begin() + bones);
    for (uint32 bone = 0; bone < bones; ++bone)
    {
        if (skeleton.Parent[bone] >= 0 && static_cast<uint32>(skeleton.Parent[bone]) < bones)
            m_Children[static_cast<uint32>(skeleton.Parent[bone])].push_back(bone);
    }
    const std::vector<glm::mat4> rest = RestWorld(skeleton);
    const auto known = [bones](int32 node) { return node >= 0 && static_cast<uint32>(node) < bones; };
    for (const VrmAvatar::Spring& spring : avatar.Springs)
    {
        const uint32 firstCollider = static_cast<uint32>(m_Colliders.size());
        for (uint32 index : spring.Colliders)
        {
            const VrmAvatar::Collider& source = avatar.Colliders[index];
            if (known(source.Node))
                m_Colliders.push_back({static_cast<uint32>(source.Node), source.Capsule, ToGlm(source.Offset),
                                       ToGlm(source.Tail), source.Radius});
        }
        const uint32 colliderCount = static_cast<uint32>(m_Colliders.size()) - firstCollider;
        for (const VrmAvatar::SpringJoint& source : spring.Joints)
        {
            if (!known(source.Node) || skeleton.Parent[static_cast<uint32>(source.Node)] < 0)
                continue;
            Joint joint;
            joint.Node = static_cast<uint32>(source.Node);
            joint.Parent = skeleton.Parent[joint.Node];
            const float* r = &skeleton.RestRotation[joint.Node * 4u];
            joint.RestRotation = glm::normalize(glm::quat(r[3], r[0], r[1], r[2]));
            if (known(source.Tail))
            {
                const float* t = &skeleton.RestTranslation[static_cast<uint32>(source.Tail) * 3u];
                joint.LocalTip = {t[0], t[1], t[2]};
            }
            else
            {
                // Past the node, away from its parent, in the node's axes.
                const glm::vec3 head(rest[joint.Node][3]);
                const glm::vec3 away = head - glm::vec3(rest[static_cast<uint32>(joint.Parent)][3]);
                const glm::vec3 direction = glm::dot(away, away) > kEpsilon ? glm::normalize(away) : glm::vec3(0, 1, 0);
                joint.LocalTip = TransformPoint(glm::inverse(rest[joint.Node]), head + direction * kLeafTipMetres);
            }
            if (glm::dot(joint.LocalTip, joint.LocalTip) < kEpsilon)
                continue;
            joint.HitRadius = std::max(0.0f, source.HitRadius);
            joint.Stiffness = source.Stiffness;
            joint.GravityPower = source.GravityPower;
            joint.GravityDir = glm::dot(ToGlm(source.GravityDir), ToGlm(source.GravityDir)) > kEpsilon
                                   ? glm::normalize(ToGlm(source.GravityDir))
                                   : glm::vec3(0.0f, -1.0f, 0.0f);
            joint.DragForce = std::clamp(source.DragForce, 0.0f, 1.0f);
            joint.Center = known(spring.Center) ? spring.Center : -1;
            joint.FirstCollider = firstCollider;
            joint.ColliderCount = colliderCount;
            m_Joints.push_back(joint);
        }
    }
}

bool SpringBoneSimulation::IsSettledAt(const glm::mat4& modelToWorld) const
{
    return m_Started && m_Settled && modelToWorld == m_LastModelToWorld;
}

void SpringBoneSimulation::BuildWorld(const SkeletonData& skeleton, const PoseSampleWorkspace& pose,
                                      const glm::mat4& modelToWorld)
{
    m_World.assign(skeleton.BoneCount, modelToWorld);
    for (uint32 bone : skeleton.TopologicalOrder)
    {
        if (bone >= skeleton.BoneCount || bone >= pose.Pose.size())
            continue;
        const int32 parent = skeleton.Parent[bone];
        m_World[bone] = (parent >= 0 ? m_World[static_cast<uint32>(parent)] : modelToWorld) * LocalMatrix(pose.Pose[bone]);
    }
}

void SpringBoneSimulation::UpdateSubtree(const PoseSampleWorkspace& pose, uint32 node)
{
    // A bone is pushed after its parent's world is set; m_Children holds only bones with a parent.
    m_Open.assign(m_Children[node].begin(), m_Children[node].end());
    while (!m_Open.empty())
    {
        const uint32 bone = m_Open.back();
        m_Open.pop_back();
        m_World[bone] = m_World[static_cast<uint32>(m_Parents[bone])] * LocalMatrix(pose.Pose[bone]);
        m_Open.insert(m_Open.end(), m_Children[bone].begin(), m_Children[bone].end());
    }
}

glm::vec3 SpringBoneSimulation::Collide(const Joint& joint, glm::vec3 tip, const glm::vec3& head, float length) const
{
    const float hitRadius = joint.HitRadius * ScaleOf(m_World[joint.Node]);
    for (uint32 i = 0; i < joint.ColliderCount; ++i)
    {
        const Collider& collider = m_Colliders[joint.FirstCollider + i];
        const glm::mat4& world = m_World[collider.Node];
        const glm::vec3 start = TransformPoint(world, collider.Offset);
        const glm::vec3 nearest =
            collider.Capsule ? NearestOnSegment(start, TransformPoint(world, collider.Tail), tip) : start;
        const float reach = collider.Radius * ScaleOf(world) + hitRadius;
        const glm::vec3 out = tip - nearest;
        const float distance = glm::length(out);
        if (distance >= reach || distance < kEpsilon)
            continue;
        // Out of the collider, then back to the bone's length.
        tip = nearest + out * (reach / distance);
        const glm::vec3 bone = tip - head;
        if (glm::dot(bone, bone) > kEpsilon)
            tip = head + glm::normalize(bone) * length;
    }
    return tip;
}

void SpringBoneSimulation::SwingJoint(Joint& joint, PoseSampleWorkspace& pose, float seconds, bool reset)
{
    const glm::mat4& parentWorld = m_World[static_cast<uint32>(joint.Parent)];
    const glm::quat parentRotation = RotationOf(parentWorld);
    // The joint at its rest rotation under its parent, where it stands now.
    PoseSampleWorkspace::TRS rest = pose.Pose[joint.Node];
    rest.r = joint.RestRotation;
    const glm::mat4 restWorld = parentWorld * LocalMatrix(rest);
    const glm::vec3 head(restWorld[3]);
    const glm::vec3 restBone = glm::vec3(restWorld * glm::vec4(joint.LocalTip, 0.0f));
    const float length = glm::length(restBone);
    if (length < kEpsilon)
        return;
    const glm::vec3 restDirection = restBone / length;

    const glm::mat4 center = joint.Center >= 0 ? m_World[static_cast<uint32>(joint.Center)] : glm::mat4(1.0f);
    const glm::mat4 toCenter = glm::inverse(center);
    glm::vec3 tip;
    if (reset)
    {
        tip = head + restBone;
        joint.Tip = TransformPoint(toCenter, tip);
        joint.PreviousTip = joint.Tip;
    }
    else
    {
        const glm::vec3 now = TransformPoint(center, joint.Tip);
        const glm::vec3 before = TransformPoint(center, joint.PreviousTip);
        tip = now;
        if (seconds > 0.0f)
        {
            tip += (now - before) * (1.0f - joint.DragForce) + restDirection * (joint.Stiffness * seconds) +
                   joint.GravityDir * (joint.GravityPower * seconds);
        }
        const glm::vec3 bone = tip - head;
        tip = glm::dot(bone, bone) > kEpsilon ? head + glm::normalize(bone) * length : head + restBone;
        tip = Collide(joint, tip, head, length);
        if (seconds > 0.0f)
        {
            if (glm::length(tip - now) > kRestMetres * m_Scale)
                m_Settled = false;
            joint.PreviousTip = joint.Tip;
            joint.Tip = TransformPoint(toCenter, tip);
        }
    }

    // Turn the joint so the bone points at the tip.
    const glm::quat turn = FromTo(restDirection, glm::normalize(tip - head));
    pose.Pose[joint.Node].r = glm::normalize(glm::conjugate(parentRotation) * turn * parentRotation * joint.RestRotation);
    if (joint.Node < pose.ChangedRotation.size())
        pose.ChangedRotation[joint.Node] = 1u;
    m_World[joint.Node] = parentWorld * LocalMatrix(pose.Pose[joint.Node]);
    UpdateSubtree(pose, joint.Node);
}

void SpringBoneSimulation::Step(const SkeletonData& skeleton, PoseSampleWorkspace& pose, float seconds,
                                const glm::mat4& modelToWorld)
{
    if (m_Joints.empty() || pose.Pose.size() < skeleton.BoneCount || m_Children.size() != skeleton.BoneCount)
        return;
    m_Scale = std::max(ScaleOf(modelToWorld), kEpsilon);
    const bool jumped = glm::length(glm::vec3(modelToWorld[3]) - glm::vec3(m_LastModelToWorld[3])) > kJumpMetres * m_Scale;
    const bool reset = !m_Started || jumped;
    const float frame = std::isfinite(seconds) ? std::clamp(seconds, 0.0f, kMaxFrameSeconds) : 0.0f;
    const int steps = reset || frame <= 0.0f ? 1 : static_cast<int>(std::ceil(frame / kMaxStepSeconds));
    const float step = reset ? 0.0f : frame / static_cast<float>(steps);

    BuildWorld(skeleton, pose, modelToWorld);
    if (step > 0.0f)
        m_Settled = true;
    for (int i = 0; i < steps; ++i)
    {
        for (Joint& joint : m_Joints)
            SwingJoint(joint, pose, step, reset);
    }
    m_Started = true;
    m_LastModelToWorld = modelToWorld;
}

} // namespace GameEngine::Animation
