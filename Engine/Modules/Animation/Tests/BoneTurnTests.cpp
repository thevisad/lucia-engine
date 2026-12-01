// ApplyBoneTurns: a turn is about the bone's joint and in the model's axes, whatever way the bone and its parents lie;
// the bones below go with it, the ones above and beside it stay, and turns add up in order.
#include "Animation/PoseToSkinMatrices.h"
#include "Animation/Skeleton/SkeletonData.h"

#include <cmath>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

using namespace GameEngine;
using namespace GameEngine::Animation;

namespace
{
constexpr float kQuarter = std::numbers::pi_v<float> / 2.0f;

glm::quat About(const glm::vec3& axis, float radians)
{
    return glm::angleAxis(radians, axis);
}

// A root, a neck lying on its side, a head above it and a tail beside the neck: 0 <- 1 <- 2, 0 <- 3.
struct Rig
{
    SkeletonData Skeleton;
    PoseSampleWorkspace Workspace;

    Rig()
    {
        Skeleton.BoneCount = 4;
        Skeleton.Parent = {-1, 0, 1, 0};
        Workspace.Pose.resize(4);
        Workspace.ChangedRotation.assign(4, 0u);
        Workspace.Pose[1].t = {0.0f, 1.0f, 0.0f};
        Workspace.Pose[1].r = About({0.0f, 0.0f, 1.0f}, kQuarter);
        Workspace.Pose[2].t = {1.0f, 0.0f, 0.0f};
        Workspace.Pose[2].r = About({1.0f, 0.0f, 0.0f}, 0.3f);
        Workspace.Pose[3].t = {0.0f, -1.0f, 0.0f};
    }

    glm::quat WorldRotation(int32 bone) const
    {
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        for (; bone >= 0; bone = Skeleton.Parent[static_cast<size_t>(bone)])
            rotation = Workspace.Pose[static_cast<size_t>(bone)].r * rotation;
        return rotation;
    }

    glm::vec3 WorldPosition(int32 bone) const
    {
        glm::vec3 position{0.0f};
        for (; bone >= 0; bone = Skeleton.Parent[static_cast<size_t>(bone)])
            position = Workspace.Pose[static_cast<size_t>(bone)].r * position + Workspace.Pose[static_cast<size_t>(bone)].t;
        return position;
    }
};

void ExpectSame(const glm::quat& actual, const glm::quat& expected)
{
    EXPECT_NEAR(std::abs(glm::dot(actual, expected)), 1.0f, 1e-5f);
}

void ExpectNear(const glm::vec3& actual, const glm::vec3& expected)
{
    EXPECT_NEAR(glm::length(actual - expected), 0.0f, 1e-5f);
}
} // namespace

TEST(BoneTurn, TurnsInTheModelsAxesWhateverWayTheParentsLie)
{
    Rig rig;
    const glm::quat turn = About({0.0f, 1.0f, 0.0f}, 0.5f);
    const glm::quat before = rig.WorldRotation(2);
    const glm::vec3 joint = rig.WorldPosition(2);
    ApplyBoneTurns(rig.Skeleton, rig.Workspace, {{2, turn}});
    ExpectSame(rig.WorldRotation(2), turn * before);
    ExpectNear(rig.WorldPosition(2), joint);
    EXPECT_EQ(rig.Workspace.ChangedRotation[2], 1u);
}

TEST(BoneTurn, TheBonesBelowGoWithItAndTheOthersStay)
{
    Rig rig;
    const glm::quat turn = About({0.0f, 1.0f, 0.0f}, kQuarter);
    const glm::quat headBefore = rig.WorldRotation(2);
    const glm::vec3 headAt = rig.WorldPosition(2);
    const glm::vec3 neckAt = rig.WorldPosition(1);
    const glm::quat tail = rig.WorldRotation(3);
    ApplyBoneTurns(rig.Skeleton, rig.Workspace, {{1, turn}});
    ExpectSame(rig.WorldRotation(2), turn * headBefore);
    ExpectNear(rig.WorldPosition(2), neckAt + turn * (headAt - neckAt));
    ExpectNear(rig.WorldPosition(1), neckAt);
    ExpectSame(rig.WorldRotation(3), tail);
    ExpectSame(rig.WorldRotation(0), glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
}

TEST(BoneTurn, TurnsAddUpInOrderAndAMissingBoneIsPassedOver)
{
    Rig rig;
    const glm::quat neck = About({0.0f, 1.0f, 0.0f}, 0.4f);
    const glm::quat head = About({1.0f, 0.0f, 0.0f}, 0.2f);
    const glm::quat before = rig.WorldRotation(2);
    ApplyBoneTurns(rig.Skeleton, rig.Workspace, {{1, neck}, {99, neck}, {2, head}});
    ExpectSame(rig.WorldRotation(2), head * neck * before);
}
