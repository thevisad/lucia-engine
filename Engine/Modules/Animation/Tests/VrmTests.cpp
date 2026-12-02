// The VRM avatar pieces of the Animation module: the expression mix (VRM's override and binary rules), the spring
// bones (they fall under gravity, spring back to rest, stay out of colliders and follow the model), the node
// constraints (rotation, roll and aim) and the humanoid clip retarget (a bone turns the same way in the world whatever its rest axes; a VRM 0.x avatar turns half round; the
// hips' motion scales with the hips' height).
#include "Animation/PoseToSkinMatrices.h"
#include "Animation/Skeleton/SkeletonData.h"
#include "Animation/Vrm/HumanoidClipRetarget.h"
#include "Animation/Vrm/SpringBoneSimulation.h"
#include "Animation/Vrm/VrmAvatar.h"
#include "Animation/Vrm/VrmConstraints.h"
#include "Animation/Vrm/VrmExpressionMix.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <cmath>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

using namespace GameEngine;
using namespace GameEngine::Animation;

namespace
{

constexpr float kQuarter = std::numbers::pi_v<float> / 2.0f;

VrmAvatar::Expression Expression(std::string name, int32 node, uint32 target)
{
    VrmAvatar::Expression expression;
    expression.Name = std::move(name);
    expression.IsPreset = true;
    expression.MorphBinds.push_back({node, target, 1.0f});
    return expression;
}

float MorphOf(const VrmExpressionMix& mix, int32 node, uint32 target)
{
    const float* weight = mix.Morphs.Find(VrmExpressionMix::Key(node, target));
    return weight ? *weight : -1.0f;
}

// A skeleton of `parents` with rest translations `translations` and rest rotations `rotations`, in bone order.
SkeletonData Skeleton(const std::vector<int32>& parents, const std::vector<glm::vec3>& translations,
                      const std::vector<glm::quat>& rotations)
{
    SkeletonData skeleton;
    skeleton.BoneCount = static_cast<uint32>(parents.size());
    skeleton.Parent = parents;
    for (uint32 bone = 0; bone < skeleton.BoneCount; ++bone)
    {
        const glm::vec3 t = translations[bone];
        const glm::quat r = rotations[bone];
        skeleton.RestTranslation.insert(skeleton.RestTranslation.end(), {t.x, t.y, t.z});
        skeleton.RestRotation.insert(skeleton.RestRotation.end(), {r.x, r.y, r.z, r.w});
        skeleton.RestScale.insert(skeleton.RestScale.end(), {1.0f, 1.0f, 1.0f});
        const glm::mat4 local = glm::translate(glm::mat4(1.0f), t) * glm::mat4_cast(r);
        skeleton.RestLocalMatrix.insert(skeleton.RestLocalMatrix.end(), glm::value_ptr(local), glm::value_ptr(local) + 16);
        skeleton.BoneNames.push_back("bone" + std::to_string(bone));
    }
    skeleton.BuildBoneNameLookup();
    skeleton.ComputeTopologicalSort();
    return skeleton;
}

PoseSampleWorkspace RestPose(const SkeletonData& skeleton)
{
    PoseSampleWorkspace pose;
    pose.Pose.resize(skeleton.BoneCount);
    pose.ChangedRotation.assign(skeleton.BoneCount, 0u);
    for (uint32 bone = 0; bone < skeleton.BoneCount; ++bone)
    {
        const float* t = &skeleton.RestTranslation[bone * 3u];
        const float* r = &skeleton.RestRotation[bone * 4u];
        pose.Pose[bone].t = {t[0], t[1], t[2]};
        pose.Pose[bone].r = glm::quat(r[3], r[0], r[1], r[2]);
    }
    return pose;
}

glm::quat WorldRotation(const SkeletonData& skeleton, const PoseSampleWorkspace& pose, int32 bone)
{
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    for (; bone >= 0; bone = skeleton.Parent[static_cast<size_t>(bone)])
        rotation = pose.Pose[static_cast<size_t>(bone)].r * rotation;
    return rotation;
}

// A hair strand: a root at the origin, a head bone 1 m up, and a strand from it that lies 0.5 m along +Z at rest.
struct Strand
{
    SkeletonData Bones = Skeleton({-1, 0, 1, 2}, {{0, 0, 0}, {0, 1, 0}, {0, 0, 0}, {0, 0, 0.5f}},
                                  {glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0)});
    VrmAvatar Avatar;

    Strand(float stiffness, float gravity)
    {
        VrmAvatar::Spring spring;
        VrmAvatar::SpringJoint joint;
        joint.Node = 2;
        joint.Tail = 3;
        joint.Stiffness = stiffness;
        joint.GravityPower = gravity;
        joint.DragForce = 0.4f;
        spring.Joints.push_back(joint);
        Avatar.Springs.push_back(spring);
    }

    // The strand's direction in the world after `seconds` of steps of 1/60 s, the model at `modelToWorld`.
    glm::vec3 DirectionAfter(SpringBoneSimulation& springs, float seconds, const glm::mat4& modelToWorld = glm::mat4(1.0f))
    {
        PoseSampleWorkspace pose = RestPose(Bones);
        for (float time = 0.0f; time < seconds; time += 1.0f / 60.0f)
        {
            pose = RestPose(Bones);
            springs.Step(Bones, pose, 1.0f / 60.0f, modelToWorld);
        }
        return glm::normalize(WorldRotation(Bones, pose, 2) * glm::vec3(0.0f, 0.0f, 1.0f));
    }
};

} // namespace

TEST(VrmExpressionMix, BindsAddUpToOneAndABinaryExpressionSnapsAtHalf)
{
    VrmAvatar avatar;
    avatar.Expressions.push_back(Expression("happy", 4, 2));
    avatar.Expressions.push_back(Expression("relaxed", 4, 2));
    avatar.Expressions.push_back(Expression("angry", 4, 3));
    avatar.Expressions[2].IsBinary = true;
    VrmExpressionMix mix;

    const std::vector<float> weights = {0.75f, 0.5f, 0.49f};
    mix.Mix(avatar, weights);
    EXPECT_FLOAT_EQ(MorphOf(mix, 4, 2), 1.0f);
    EXPECT_FLOAT_EQ(MorphOf(mix, 4, 3), 0.0f);

    const std::vector<float> on = {0.25f, 0.0f, 0.5f};
    mix.Mix(avatar, on);
    EXPECT_FLOAT_EQ(MorphOf(mix, 4, 2), 0.25f);
    EXPECT_FLOAT_EQ(MorphOf(mix, 4, 3), 1.0f);
}

TEST(VrmExpressionMix, AnExpressionThatBlocksBlinkShutsItAndOneThatBlendsScalesIt)
{
    VrmAvatar avatar;
    avatar.Expressions.push_back(Expression("blink", 1, 0));
    avatar.Expressions.push_back(Expression("happy", 1, 1));
    avatar.Expressions.push_back(Expression("aa", 1, 2));
    avatar.Expressions.push_back(Expression("surprised", 1, 3));
    avatar.Expressions[1].OverrideBlink = VrmAvatar::Override::Block;
    avatar.Expressions[3].OverrideMouth = VrmAvatar::Override::Blend;
    VrmExpressionMix mix;

    const std::vector<float> weights = {1.0f, 0.1f, 1.0f, 0.25f};
    mix.Mix(avatar, weights);
    EXPECT_FLOAT_EQ(MorphOf(mix, 1, 0), 0.0f);
    EXPECT_FLOAT_EQ(MorphOf(mix, 1, 1), 0.1f);
    EXPECT_FLOAT_EQ(MorphOf(mix, 1, 2), 0.75f);

    const std::vector<float> happyOff = {1.0f, 0.0f, 1.0f, 0.0f};
    mix.Mix(avatar, happyOff);
    EXPECT_FLOAT_EQ(MorphOf(mix, 1, 0), 1.0f);
    EXPECT_FLOAT_EQ(MorphOf(mix, 1, 2), 1.0f);
}

TEST(VrmExpressionMix, AColorBindMixesTowardItsTargetAndOtherColorTypesAreLeft)
{
    VrmAvatar avatar;
    VrmAvatar::Expression blush;
    blush.Name = "blush";
    blush.ColorBinds.push_back({3, "color", {1.0f, 0.0f, 0.0f, 1.0f}});
    blush.ColorBinds.push_back({5, "rimColor", {0.0f, 1.0f, 0.0f, 1.0f}});
    avatar.Expressions.push_back(blush);
    VrmExpressionMix mix;
    const std::vector<float> weights = {0.5f};
    mix.Mix(avatar, weights);
    ASSERT_NE(mix.BaseColors.Find(3), nullptr);
    EXPECT_FLOAT_EQ(mix.BaseColors.Find(3)->Weight, 0.5f);
    EXPECT_FLOAT_EQ(mix.BaseColors.Find(3)->Colors.x, 0.5f);
    EXPECT_EQ(mix.BaseColors.Find(5), nullptr);
}

TEST(SpringBoneSimulation, AStrandFallsUnderGravity)
{
    Strand strand(0.0f, 1.0f);
    SpringBoneSimulation springs(strand.Avatar, strand.Bones);
    ASSERT_FALSE(springs.IsEmpty());
    const glm::vec3 direction = strand.DirectionAfter(springs, 3.0f);
    EXPECT_LT(direction.y, -0.95f) << direction.x << ", " << direction.y << ", " << direction.z;
}

TEST(SpringBoneSimulation, AStiffStrandSpringsBackToRestAndSettles)
{
    Strand strand(4.0f, 0.0f);
    SpringBoneSimulation springs(strand.Avatar, strand.Bones);
    // The model moves sideways for a while: the strand trails, then comes back to +Z once the model stops.
    PoseSampleWorkspace pose = RestPose(strand.Bones);
    for (int frame = 0; frame < 30; ++frame)
    {
        pose = RestPose(strand.Bones);
        springs.Step(strand.Bones, pose, 1.0f / 60.0f, glm::translate(glm::mat4(1.0f), {0.03f * frame, 0.0f, 0.0f}));
    }
    const glm::vec3 trailing = glm::normalize(WorldRotation(strand.Bones, pose, 2) * glm::vec3(0, 0, 1));
    EXPECT_LT(trailing.x, -0.05f);
    const glm::mat4 stopped = glm::translate(glm::mat4(1.0f), {0.87f, 0.0f, 0.0f});
    const glm::vec3 rested = strand.DirectionAfter(springs, 4.0f, stopped);
    EXPECT_GT(rested.z, 0.999f);
    EXPECT_TRUE(springs.IsSettledAt(stopped));
    EXPECT_FALSE(springs.IsSettledAt(glm::translate(glm::mat4(1.0f), {0.9f, 0.0f, 0.0f})));
}

TEST(SpringBoneSimulation, AStrandStaysOutOfACollider)
{
    Strand strand(0.0f, 1.0f);
    // A ball below the head, a little forward, on the head bone: the falling strand comes to rest on it.
    VrmAvatar::Collider ball;
    ball.Node = 1;
    ball.Offset = {0.0f, -0.5f, 0.15f};
    ball.Radius = 0.25f;
    strand.Avatar.Colliders.push_back(ball);
    strand.Avatar.Springs[0].Colliders.push_back(0);
    SpringBoneSimulation springs(strand.Avatar, strand.Bones);
    const glm::vec3 direction = strand.DirectionAfter(springs, 3.0f);
    const glm::vec3 tip = glm::vec3(0.0f, 1.0f, 0.0f) + direction * 0.5f;
    EXPECT_GE(glm::length(tip - glm::vec3(0.0f, 0.5f, 0.15f)), 0.25f - 0.01f);
    EXPECT_GT(direction.z, 0.5f);
}

TEST(HumanoidClipRetarget, ABoneTurnsTheSameWayInTheWorldWhateverItsRestAxes)
{
    // The clip's file: hips lying on their side (a quarter about X), and a spine under them turned a quarter about Z.
    const glm::quat side = glm::angleAxis(kQuarter, glm::vec3(1, 0, 0));
    const glm::quat twist = glm::angleAxis(kQuarter, glm::vec3(0, 0, 1));
    const SkeletonData source = Skeleton({-1, 0}, {{0, 1, 0}, {0, 0.2f, 0}}, {side, twist});
    VrmAnimationHumanoid humanoid;
    humanoid.HumanBones = {{"hips", 0}, {"spine", 1}};
    // The avatar: a root node, hips and spine with no rest turn.
    const SkeletonData target = Skeleton({-1, 0, 1}, {{0, 0, 0}, {0, 2, 0}, {0, 0.4f, 0}},
                                         {glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0)});
    VrmAvatar avatar;
    avatar.HumanBones = {{"hips", 1}, {"spine", 2}};

    // The clip bends the spine 0.5 rad about the world's X: in the file's axes that is
    // parent^-1 * bend * parent * rest.
    const glm::quat bend = glm::angleAxis(0.5f, glm::vec3(1, 0, 0));
    const glm::quat key = glm::inverse(side) * bend * side * twist;
    AnimChannel channel;
    channel.boneIndex = 1;
    channel.path = AnimPath::Rotation;
    AnimKeyframe keyframe{};
    keyframe.rotation[0] = key.x;
    keyframe.rotation[1] = key.y;
    keyframe.rotation[2] = key.z;
    keyframe.rotation[3] = key.w;
    channel.keys.push_back(keyframe);

    const std::vector<AnimChannel> mapped = RetargetHumanoidClip(std::span(&channel, 1), source, humanoid, target, avatar);
    ASSERT_EQ(mapped.size(), 1u);
    EXPECT_EQ(mapped[0].boneIndex, 2u);
    EXPECT_EQ(mapped[0].targetName, "bone2");
    const float* r = mapped[0].keys[0].rotation;
    const glm::quat result(r[3], r[0], r[1], r[2]);
    EXPECT_NEAR(std::fabs(glm::dot(result, bend)), 1.0f, 1.0e-5f);

    // A VRM 0.x avatar faces the other way: the same bend is about -X for it.
    avatar.Version = VrmAvatar::SpecVersion::Vrm0;
    const std::vector<AnimChannel> turned = RetargetHumanoidClip(std::span(&channel, 1), source, humanoid, target, avatar);
    ASSERT_EQ(turned.size(), 1u);
    const float* t = turned[0].keys[0].rotation;
    EXPECT_NEAR(std::fabs(glm::dot(glm::quat(t[3], t[0], t[1], t[2]), glm::angleAxis(-0.5f, glm::vec3(1, 0, 0)))), 1.0f,
                1.0e-5f);
}

TEST(HumanoidClipRetarget, TheHipsMoveScaledByTheirHeightAndOtherBonesKeepTheirPlace)
{
    const SkeletonData source = Skeleton({-1, 0}, {{0, 1, 0}, {0, 0.2f, 0}}, {glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0)});
    VrmAnimationHumanoid humanoid;
    humanoid.HumanBones = {{"hips", 0}, {"spine", 1}};
    const SkeletonData target = Skeleton({-1, 0, 1}, {{0, 0.5f, 0}, {0, 1.5f, 0}, {0, 0.4f, 0}},
                                         {glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0)});
    VrmAvatar avatar;
    avatar.HumanBones = {{"hips", 1}, {"spine", 2}};

    std::vector<AnimChannel> channels(2);
    channels[0].boneIndex = 0;
    channels[0].path = AnimPath::Translation;
    AnimKeyframe raised{};
    raised.translation[0] = 0.1f;
    raised.translation[1] = 1.1f;
    channels[0].keys.push_back(raised);
    channels[1].boneIndex = 1;
    channels[1].path = AnimPath::Translation;
    channels[1].keys.push_back(raised);

    const std::vector<AnimChannel> mapped = RetargetHumanoidClip(channels, source, humanoid, target, avatar);
    ASSERT_EQ(mapped.size(), 1u);
    EXPECT_EQ(mapped[0].boneIndex, 1u);
    // The avatar's hips stand at 2 m, the file's at 1 m: the key's (0.1, 1.1) is (0.2, 2.2) in the avatar's model, and
    // 0.5 m less under its root.
    EXPECT_NEAR(mapped[0].keys[0].translation[0], 0.2f, 1.0e-5f);
    EXPECT_NEAR(mapped[0].keys[0].translation[1], 1.7f, 1.0e-5f);
}

namespace
{

// A root and three bones under it: 1 the source, 2 the constrained node, 3 a point to aim at.
struct Constrained
{
    SkeletonData Bones = Skeleton({-1, 0, 0, 0}, {{0, 0, 0}, {0, 1, 0}, {0, 1, 0}, {1, 1, 0}},
                                  {glm::quat(1, 0, 0, 0), glm::angleAxis(0.3f, glm::vec3(0, 0, 1)), glm::quat(1, 0, 0, 0),
                                   glm::quat(1, 0, 0, 0)});

    glm::quat Apply(VrmAvatar::Constraint::Kind kind, const glm::quat& sourceTurn, glm::vec3 axis = {1, 0, 0},
                    float weight = 1.0f, int32 source = 1)
    {
        VrmAvatar avatar;
        VrmAvatar::Constraint constraint;
        constraint.Type = kind;
        constraint.Node = 2;
        constraint.Source = source;
        constraint.Axis = {axis.x, axis.y, axis.z};
        constraint.Weight = weight;
        avatar.Constraints.push_back(constraint);
        PoseSampleWorkspace pose = RestPose(Bones);
        pose.Pose[1].r = sourceTurn * pose.Pose[1].r;
        VrmConstraints(avatar, Bones).Apply(Bones, pose);
        EXPECT_EQ(pose.ChangedRotation[2], 1u);
        return pose.Pose[2].r;
    }
};

void ExpectSameTurn(const glm::quat& actual, const glm::quat& expected)
{
    EXPECT_NEAR(std::fabs(glm::dot(glm::normalize(actual), glm::normalize(expected))), 1.0f, 1.0e-5f)
        << actual.w << " " << actual.x << " " << actual.y << " " << actual.z;
}

} // namespace

TEST(VrmConstraints, ARotationConstraintTurnsItsNodeAsItsSourceTurns)
{
    Constrained rig;
    const glm::quat turn = glm::angleAxis(0.5f, glm::vec3(1, 0, 0));
    ExpectSameTurn(rig.Apply(VrmAvatar::Constraint::Kind::Rotation, turn), turn);
    ExpectSameTurn(rig.Apply(VrmAvatar::Constraint::Kind::Rotation, turn, {1, 0, 0}, 0.5f),
                   glm::angleAxis(0.25f, glm::vec3(1, 0, 0)));
}

TEST(VrmConstraints, ARollConstraintTakesOnlyTheTurnAboutItsAxis)
{
    Constrained rig;
    // The source swings about Y and twists about X; the node, at rest like it would be, takes only the twist.
    rig.Bones.RestRotation[4] = 0.0f;
    rig.Bones.RestRotation[5] = 0.0f;
    rig.Bones.RestRotation[6] = 0.0f;
    rig.Bones.RestRotation[7] = 1.0f;
    const glm::quat turn = glm::angleAxis(0.7f, glm::vec3(0, 1, 0)) * glm::angleAxis(0.6f, glm::vec3(1, 0, 0));
    ExpectSameTurn(rig.Apply(VrmAvatar::Constraint::Kind::Roll, turn, {1, 0, 0}, 1.0f),
                   glm::angleAxis(0.6f, glm::vec3(1, 0, 0)));
    ExpectSameTurn(rig.Apply(VrmAvatar::Constraint::Kind::Roll, turn, {1, 0, 0}, 0.5f),
                   glm::angleAxis(0.3f, glm::vec3(1, 0, 0)));
}

TEST(VrmConstraints, AnAimConstraintPointsItsAxisAtItsSource)
{
    Constrained rig;
    // The node at (0, 1, 0) aims its +Y at bone 3, at (1, 1, 0): +Y turns to +X.
    const glm::quat aimed = rig.Apply(VrmAvatar::Constraint::Kind::Aim, glm::quat(1, 0, 0, 0), {0, 1, 0}, 1.0f, 3);
    const glm::vec3 pointed = aimed * glm::vec3(0, 1, 0);
    EXPECT_NEAR(pointed.x, 1.0f, 1.0e-5f);
    EXPECT_NEAR(pointed.y, 0.0f, 1.0e-5f);
}

