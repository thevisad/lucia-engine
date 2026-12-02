// VRM files through the glTF loader: a .vrm and a .vrma are glTF binaries; the meshes of a file whose meshes have
// skins of their own are skinned by one palette; a VRM 1.0 avatar and a VRM 0.x one read into the same terms; a
// toon material imports matte. Every document is built in the test.
#include <gtest/gtest.h>

#include "Animation/Vrm/VrmAvatar.h"
#include "AssetCore/AssetTypes.h"
#include "AssetCore/GUID.h"
#include "Assets/FbxLoaderOptions.h"
#include "Assets/ModelAsset.h"
#include "ECSModules/Rendering/SkeletonStore.h"
#include "EngineLogCapture.h"
#include "GltfTestFiles.h"
#include "ModelAssetFbxTestAccess.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using namespace GameEngine;

namespace
{

using Animation::VrmAvatar;

Vector<uint8> Bytes(std::string_view bytes)
{
    return Vector<uint8>(bytes.begin(), bytes.end());
}

template <typename T>
void Append(std::string& bin, std::initializer_list<T> values)
{
    for (const T& value : values)
        bin.append(reinterpret_cast<const char*>(&value), sizeof(T));
}

// Two meshes over three nodes Root > A > B: "Body" skinned by skin 0 (joint A) and "Hair" by skin 1 (joints B, A),
// whose vertices are half on B and half on A. Skin 1 binds A one metre lower than skin 0 does.
std::string TwoSkinsGlb()
{
    std::string bin;
    Append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});                   // 0: positions, 36 bytes
    Append<uint16_t>(bin, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});       // 36: body joints, 24 bytes
    Append<float>(bin, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0});          // 60: body weights, 48 bytes
    Append<uint16_t>(bin, {0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0});       // 108: hair joints, 24 bytes
    Append<float>(bin, {0.5f, 0.5f, 0, 0, 0.5f, 0.5f, 0, 0, 0.5f, 0.5f, 0, 0}); // 132: hair weights, 48 bytes
    Append<float>(bin, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}); // 180: skin 0, 64 bytes
    Append<float>(bin, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1,   // 244: skin 1, 128 bytes
                        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1});
    const std::string json = R"({
  "asset": {"version": "2.0"},
  "scene": 0, "scenes": [{"nodes": [0, 3, 4]}],
  "nodes": [{"name": "Root", "children": [1]}, {"name": "A", "children": [2], "translation": [0, 1, 0]},
            {"name": "B", "translation": [0, 1, 0]},
            {"name": "Body", "mesh": 0, "skin": 0}, {"name": "Hair", "mesh": 1, "skin": 1}],
  "skins": [{"joints": [1], "inverseBindMatrices": 5}, {"joints": [2, 1], "inverseBindMatrices": 6}],
  "meshes": [{"name": "Body", "primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2}}]},
             {"name": "Hair", "primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 3, "WEIGHTS_0": 4}}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
    {"bufferView": 1, "componentType": 5123, "count": 3, "type": "VEC4"},
    {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"},
    {"bufferView": 3, "componentType": 5123, "count": 3, "type": "VEC4"},
    {"bufferView": 4, "componentType": 5126, "count": 3, "type": "VEC4"},
    {"bufferView": 5, "componentType": 5126, "count": 1, "type": "MAT4"},
    {"bufferView": 6, "componentType": 5126, "count": 2, "type": "MAT4"}],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 24},
                  {"buffer": 0, "byteOffset": 60, "byteLength": 48}, {"buffer": 0, "byteOffset": 108, "byteLength": 24},
                  {"buffer": 0, "byteOffset": 132, "byteLength": 48}, {"buffer": 0, "byteOffset": 180, "byteLength": 64},
                  {"buffer": 0, "byteOffset": 244, "byteLength": 128}],
  "buffers": [{"byteLength": 372}]
})";
    return TestFiles::BinaryGltf(json, bin);
}

constexpr std::string_view kVrm1Extensions = R"({
  "VRMC_vrm": {"specVersion": "1.0",
    "meta": {"name": "Testa", "version": "1", "authors": ["Ann", "Bo"], "licenseUrl": "https://vrm.dev/licenses/1.0/",
             "avatarPermission": "onlyAuthor", "commercialUsage": "personalProfit", "allowExcessivelySexualUsage": false},
    "humanoid": {"humanBones": {"hips": {"node": 0}, "head": {"node": 1}, "leftEye": {"node": 99}}},
    "expressions": {
      "preset": {"happy": {"isBinary": true, "overrideBlink": "block",
                           "morphTargetBinds": [{"node": 4, "index": 1, "weight": 0.5}, {"node": 4, "index": 7}]}},
      "custom": {"wink": {"morphTargetBinds": [{"node": 4, "index": 0}]}}},
    "lookAt": {"type": "expression", "offsetFromHeadBone": [0.1, 0.05, 0.02]}},
  "VRMC_springBone": {"specVersion": "1.0",
    "colliders": [{"node": 1, "shape": {"sphere": {"offset": [0.1, 0.2, 0.3], "radius": 0.08}}}],
    "colliderGroups": [{"colliders": [0]}],
    "springs": [{"name": "hair", "joints": [{"node": 2, "stiffness": 2}, {"node": 3}], "colliderGroups": [0]}]}
})";

constexpr std::string_view kVrm0Extensions = R"({
  "VRM": {
    "meta": {"title": "Oldie", "author": "Cy", "allowedUserName": "ExplicitlyLicensedPerson",
             "sexualUssageName": "Allow", "commercialUssageName": "Allow", "licenseName": "CC_BY"},
    "humanoid": {"humanBones": [{"bone": "hips", "node": 0}, {"bone": "head", "node": 1},
                                {"bone": "leftThumbProximal", "node": 2}, {"bone": "leftThumbIntermediate", "node": 3}]},
    "blendShapeMaster": {"blendShapeGroups": [
      {"name": "Joy", "presetName": "joy", "binds": [{"mesh": 0, "index": 1, "weight": 100}]},
      {"name": "Wink", "presetName": "unknown", "binds": [{"mesh": 0, "index": 0, "weight": 50}]}]},
    "firstPerson": {"firstPersonBoneOffset": {"x": 0, "y": 0.06, "z": 0.1}, "lookAtTypeName": "BlendShape"},
    "secondaryAnimation": {
      "boneGroups": [{"stiffiness": 1.5, "gravityPower": 0.2, "dragForce": 0.3, "hitRadius": 0.03, "center": -1,
                      "bones": [2], "colliderGroups": [0]}],
      "colliderGroups": [{"node": 1, "colliders": [{"offset": {"x": 0.1, "y": 0.2, "z": 0.3}, "radius": 0.05}]}]}}
})";

const VrmAvatar* LoadAvatar(ModelAsset& asset, std::string_view glb, std::vector<std::string>* lines = nullptr)
{
    std::vector<std::string> captured;
    {
        TestLog::ScopedEngineLogCapture capture(lines ? lines : &captured, Logger::LogLevel::Warning);
        EXPECT_TRUE(ModelAssetFbxTestAccess::LoadGltf(asset, Bytes(glb), FbxLoaderOptions{}));
        Logger::Log::Flush();
    }
    return asset.GetVrmAvatar().get();
}

} // namespace

TEST(VrmImport, VrmAndVrmaFilesAreGltfBinaryModels)
{
    EXPECT_EQ(ModelAsset::FormatFromPath("avatar.vrm"), ModelFormat::GLB);
    EXPECT_EQ(ModelAsset::FormatFromPath("Wave.VRMA"), ModelFormat::GLB);
    EXPECT_EQ(GetAssetTypeFromExtension(".vrm"), AssetType::Model);
    EXPECT_EQ(GetAssetTypeFromExtension(".vrma"), AssetType::Model);
}

TEST(VrmImport, MeshesOfSeveralSkinsAreSkinnedByTheUnionOfTheirJoints)
{
    ModelAsset asset(GUID::Generate(), "two_skins.glb");
    std::vector<std::string> lines;
    {
        TestLog::ScopedEngineLogCapture capture(&lines, Logger::LogLevel::Warning);
        Logger::Log::Warning("VrmImportTests sink is live");
        ASSERT_TRUE(ModelAssetFbxTestAccess::LoadGltf(asset, Bytes(TwoSkinsGlb()), FbxLoaderOptions{}));
        Logger::Log::Flush();
    }
    const auto* skeleton = Engine::Renderer::SkeletonStore::Instance().Get(asset.GetSkeletonId());
    ASSERT_NE(skeleton, nullptr);
    EXPECT_EQ(skeleton->SkinJointCount, 2u);
    EXPECT_EQ(skeleton->JointNodes, (std::vector<uint32>{1u, 2u}));
    ASSERT_EQ(asset.GetMeshCount(), 2u);
    EXPECT_EQ(asset.GetMesh(0).Joints0[0], 0u);
    // Hair's joint 0 is B, the union's 1; its joint 1 is A, the union's 0.
    EXPECT_EQ(asset.GetMesh(1).Joints0[0], 1u);
    EXPECT_EQ(asset.GetMesh(1).Joints0[1], 0u);
    // A keeps skin 0's bind; Hair binds it a metre lower, so its three vertices are named once.
    EXPECT_FLOAT_EQ(skeleton->InverseBind[1u * 16u + 13u], 0.0f);
    ASSERT_EQ(TestLog::CountLinesContaining(lines, "sink is live"), 1u);
    ASSERT_EQ(TestLog::CountLinesContaining(lines, "binds 3 vertices"), 1u);
    EXPECT_NE(TestLog::FirstLineContaining(lines, "binds 3 vertices").find("'Hair'"), std::string::npos);
}

TEST(VrmImport, AVrm1AvatarReadsItsMetaBonesExpressionsLookAtAndSprings)
{
    ModelAsset asset(GUID::Generate(), "avatar.vrm");
    std::vector<std::string> lines;
    const VrmAvatar* avatar =
        LoadAvatar(asset, TestFiles::VrmAvatarGlb(R"(["VRMC_vrm", "VRMC_springBone"])", kVrm1Extensions), &lines);
    ASSERT_NE(avatar, nullptr);
    EXPECT_EQ(avatar->Version, VrmAvatar::SpecVersion::Vrm1);
    EXPECT_EQ(avatar->AvatarMeta.Name, "Testa");
    EXPECT_EQ(avatar->AvatarMeta.Authors, (std::vector<std::string>{"Ann", "Bo"}));
    EXPECT_EQ(avatar->AvatarMeta.LicenseUrl, "https://vrm.dev/licenses/1.0/");
    EXPECT_EQ(avatar->AvatarMeta.AvatarPermission, "onlyAuthor");
    EXPECT_EQ(avatar->AvatarMeta.CommercialUsage, "personalProfit");
    EXPECT_FALSE(avatar->AvatarMeta.AllowExcessivelySexualUsage);
    EXPECT_EQ(avatar->HumanBoneNode("hips"), 0);
    EXPECT_EQ(avatar->HumanBoneNode("head"), 1);
    EXPECT_EQ(avatar->HumanBoneNode("leftEye"), -1);

    const int32 happy = avatar->FindExpression("happy");
    ASSERT_GE(happy, 0);
    const VrmAvatar::Expression& expression = avatar->Expressions[static_cast<size_t>(happy)];
    EXPECT_TRUE(expression.IsPreset);
    EXPECT_TRUE(expression.IsBinary);
    EXPECT_EQ(expression.OverrideBlink, VrmAvatar::Override::Block);
    // The bind to target 7, which the mesh does not have, is left out.
    ASSERT_EQ(expression.MorphBinds.size(), 1u);
    EXPECT_EQ(expression.MorphBinds[0].Node, 4);
    EXPECT_EQ(expression.MorphBinds[0].Target, 1u);
    EXPECT_FLOAT_EQ(expression.MorphBinds[0].Weight, 0.5f);
    ASSERT_GE(avatar->FindExpression("wink"), 0);
    EXPECT_FALSE(avatar->Expressions[static_cast<size_t>(avatar->FindExpression("wink"))].IsPreset);

    // The default import mirrors X.
    EXPECT_EQ(avatar->Look.Type, "expression");
    EXPECT_FLOAT_EQ(avatar->Look.OffsetFromHead.x, -0.1f);
    EXPECT_FLOAT_EQ(avatar->Look.OffsetFromHead.y, 0.05f);
    ASSERT_EQ(avatar->Colliders.size(), 1u);
    EXPECT_FLOAT_EQ(avatar->Colliders[0].Offset.x, -0.1f);
    EXPECT_FLOAT_EQ(avatar->Colliders[0].Offset.z, 0.3f);
    // The last joint is only the tip of the one before it.
    ASSERT_EQ(avatar->Springs.size(), 1u);
    ASSERT_EQ(avatar->Springs[0].Joints.size(), 1u);
    EXPECT_EQ(avatar->Springs[0].Joints[0].Node, 2);
    EXPECT_EQ(avatar->Springs[0].Joints[0].Tail, 3);
    EXPECT_FLOAT_EQ(avatar->Springs[0].Joints[0].Stiffness, 2.0f);
    EXPECT_EQ(avatar->Springs[0].Colliders, (std::vector<uint32>{0u}));
    EXPECT_EQ(TestLog::CountLinesContaining(lines, "2 entries name a node"), 1u);
}

TEST(VrmImport, AVrm0AvatarReadsInVrm1Terms)
{
    ModelAsset asset(GUID::Generate(), "old.vrm");
    const VrmAvatar* avatar = LoadAvatar(asset, TestFiles::VrmAvatarGlb(R"(["VRM"])", kVrm0Extensions));
    ASSERT_NE(avatar, nullptr);
    EXPECT_EQ(avatar->Version, VrmAvatar::SpecVersion::Vrm0);
    EXPECT_EQ(avatar->AvatarMeta.Name, "Oldie");
    EXPECT_EQ(avatar->AvatarMeta.Authors, (std::vector<std::string>{"Cy"}));
    EXPECT_EQ(avatar->AvatarMeta.AvatarPermission, "onlySeparatelyLicensedPerson");
    EXPECT_TRUE(avatar->AvatarMeta.AllowExcessivelySexualUsage);
    EXPECT_EQ(avatar->AvatarMeta.CommercialUsage, "corporation");
    EXPECT_EQ(avatar->AvatarMeta.LicenseName, "CC_BY");
    EXPECT_EQ(avatar->HumanBoneNode("leftThumbMetacarpal"), 2);
    EXPECT_EQ(avatar->HumanBoneNode("leftThumbProximal"), 3);

    const int32 happy = avatar->FindExpression("happy");
    ASSERT_GE(happy, 0);
    ASSERT_EQ(avatar->Expressions[static_cast<size_t>(happy)].MorphBinds.size(), 1u);
    EXPECT_EQ(avatar->Expressions[static_cast<size_t>(happy)].MorphBinds[0].Node, 4);
    EXPECT_FLOAT_EQ(avatar->Expressions[static_cast<size_t>(happy)].MorphBinds[0].Weight, 1.0f);
    const int32 wink = avatar->FindExpression("Wink");
    ASSERT_GE(wink, 0);
    EXPECT_FALSE(avatar->Expressions[static_cast<size_t>(wink)].IsPreset);
    EXPECT_FLOAT_EQ(avatar->Expressions[static_cast<size_t>(wink)].MorphBinds[0].Weight, 0.5f);

    // VRM 0.x reverses Z against the nodes, and the default import mirrors X.
    EXPECT_EQ(avatar->Look.Type, "expression");
    EXPECT_FLOAT_EQ(avatar->Look.OffsetFromHead.z, -0.1f);
    ASSERT_EQ(avatar->Colliders.size(), 1u);
    EXPECT_FLOAT_EQ(avatar->Colliders[0].Offset.x, -0.1f);
    EXPECT_FLOAT_EQ(avatar->Colliders[0].Offset.z, -0.3f);
    // Every node under a root bone swings: HairRoot toward HairTip, and HairTip toward a tip past it.
    ASSERT_EQ(avatar->Springs.size(), 1u);
    ASSERT_EQ(avatar->Springs[0].Joints.size(), 2u);
    EXPECT_EQ(avatar->Springs[0].Joints[0].Node, 2);
    EXPECT_EQ(avatar->Springs[0].Joints[0].Tail, 3);
    EXPECT_EQ(avatar->Springs[0].Joints[1].Node, 3);
    EXPECT_EQ(avatar->Springs[0].Joints[1].Tail, -1);
    EXPECT_FLOAT_EQ(avatar->Springs[0].Joints[1].Stiffness, 1.5f);
}

TEST(VrmImport, AGltfWithoutVrmHasNoAvatar)
{
    ModelAsset asset(GUID::Generate(), "plain.glb");
    EXPECT_EQ(LoadAvatar(asset, TestFiles::VrmAvatarGlb("[]", "{}")), nullptr);
}

TEST(VrmImport, AVrmToonMaterialImportsMatteAndOtherMaterialsAsTheyAre)
{
    // Toon has no metallic-roughness block, so glTF makes it metal; Shiny is a PBR material of the avatar.
    const std::string json = R"({
  "asset": {"version": "2.0"},
  "extensionsUsed": ["VRMC_materials_mtoon", "VRMC_vrm"],
  "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "materials": [{"name": "Toon", "alphaMode": "MASK", "doubleSided": true,
                 "extensions": {"VRMC_materials_mtoon": {"specVersion": "1.0"}}},
                {"name": "Shiny", "pbrMetallicRoughness": {"metallicFactor": 0.8, "roughnessFactor": 0.2}}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                 "min": [0, 0, 0], "max": [1, 1, 1]}],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": "data:application/octet-stream;base64,AACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/"}],
  "extensions": {"VRMC_vrm": {"specVersion": "1.0", "meta": {"name": "M", "licenseUrl": "u"},
                              "humanoid": {"humanBones": {}}}}
})";
    ModelAsset asset(GUID::Generate(), "toon.vrm");
    ASSERT_TRUE(ModelAssetFbxTestAccess::LoadGltf(asset, Bytes(json), FbxLoaderOptions{}));
    ASSERT_EQ(asset.GetMaterials().size(), 2u);
    const ImportedMaterialData& toon = asset.GetMaterials()[0];
    EXPECT_FLOAT_EQ(toon.Metallic, 0.0f);
    EXPECT_FLOAT_EQ(toon.Roughness, 1.0f);
    EXPECT_EQ(toon.AlphaMode, AlphaMode::Mask);
    EXPECT_TRUE(toon.DoubleSided);
    EXPECT_FLOAT_EQ(asset.GetMaterials()[1].Metallic, 0.8f);
    EXPECT_FLOAT_EQ(asset.GetMaterials()[1].Roughness, 0.2f);
}
