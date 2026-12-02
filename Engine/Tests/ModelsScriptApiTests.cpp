// The Models script API through its generated table, the calls a C# script makes
// (Managed/Scripting.Bindings/Generated/Models.g.cs): a host with a renderer puts glTF models into the world through
// the factory the editor uses, an animated model's root carries its Animator over skinned meshes, a model of several
// meshes gets an entity for each, the call answers no entity until the model has loaded, and ids that are not models,
// and a model that cannot load, are refused; a headless host answers no entity. SetMorphWeight sets a named morph
// target on every mesh under an instance's root, and only there. TurnBone turns a named bone of the instance it was asked
// for, over its clip, until it is let go. SetMaterialColor, SetMaterialFloat and SetMaterialVector write a material
// property by name on the instance's own copy of the material, which the instance's meshes share and which goes with
// them, while other instances keep the model's material; a property the material does not have is refused.
// SetMaterialAsset draws a model's material with a package's .material, its surface and texture read beside it. A VRM
// avatar tells its meta, humanoid bones and expressions (AvatarInfo), an instance of it swings its spring bones and sets
// its expressions (SetExpression), and a VRM animation's clip becomes a clip of the avatar's bones (HumanoidClip).
#include "AssetCore/AssetsScriptApi.h"
#include "AssetCore/GUID.h"
#include "Assets/AnimationClip.h"
#include "Assets/AssetManager.h"
#include "Assets/AssetRegistry.h"
#include "Components/Animation/Animator.h"
#include "Components/Animation/SkeletonRef.h"
#include "Components/Hierarchy.h"
#include "Components/Rendering/MorphTargetWeights.h"
#include "Components/Rendering/MeshRenderer.h"
#include "Components/Rendering/SkinnedMeshRenderer.h"
#include "Core/Application.h"
#include "Core/ApplicationPaths.h"
#include "Core/Engine.h"
#include "ECS/ECS.h"
#include "ECS/ECSTemplates.h"
#include "ECS/Query.h"
#include "ECS/World.h"
#include "ECSModules/Rendering/ClipStore.h"
#include "ECSModules/Rendering/SkeletonStore.h"
#include "Engine/Build/PackagedGameLayout.h"
#include "Engine/Hosting/RuntimeHost.h"
#include "Engine/Rendering/Material.h"
#include "Engine/Rendering/MaterialRegistry.h"
#include "Engine/Rendering/MaterialSystem.h"
#include "Engine/Rendering/RenderServices.h"
#include "Engine/Rendering/TextureService.h"
#include "Mathematics/Vector4.h"
#include "Rendering/Common/Utils.h"
#include "GltfTestFiles.h"
#include "ScopedPlatformCacheRoot.h"
#include "StagedTestPaths.h"
#include "Scripting/ScriptingABI.h"
#include "Scripting/ScriptsConfig.h"
#include "scripting/Models.script.gen.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <utility>
#include <vector>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace GameEngine;
namespace fs = std::filesystem;

namespace
{
constexpr uint32_t kWindowSize = 64;
constexpr int kFrameCap = 600;

class ModelsApplication final : public Application
{
  public:
    using Application::Application;
};

fs::path ResolveBuildShader(const fs::path& path)
{
    const fs::path candidate = fs::path(ENGINE_TEST_BUILD_DIR) / path;
    std::error_code ec;
    return fs::is_regular_file(candidate, ec) ? candidate : fs::path{};
}

void WriteFile(const fs::path& path, std::string_view content)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary | std::ios::trunc) << content;
}

const GE_Models_Table_v1& Table()
{
    const void* table = nullptr;
    uint32_t size = 0;
    EXPECT_EQ(GE_Models_GetInterface(GE_Models_Hash, &table, &size), GE_Result_Ok);
    EXPECT_EQ(size, sizeof(GE_Models_Table_v1));
    return *static_cast<const GE_Models_Table_v1*>(table);
}

// The call's result code and the entity it answered (ECS::kInvalidEntity for none, as Entity.None in C#).
struct Call
{
    int32_t Result = 0;
    uint32_t Entity = ECS::kInvalidEntity;
};

Call ScriptInstantiate(std::string_view model)
{
    Call call;
    call.Result = Table().Instantiate(model.data(), static_cast<int32_t>(model.size()), &call.Entity);
    return call;
}

Call ScriptSetMorphWeight(uint32_t root, std::string_view target, float weight)
{
    Call call;
    int32_t set = -1;
    call.Result = Table().SetMorphWeight(root, target.data(), static_cast<int32_t>(target.size()), weight, &set);
    call.Entity = static_cast<uint32_t>(set);
    return call;
}

Call ScriptSetMaterialColor(uint32_t root, std::string_view material, const Mathematics::Vector4& color)
{
    Call call;
    int32_t set = 0;
    call.Result = Table().SetMaterialColor(root, material.data(), static_cast<int32_t>(material.size()), &color, &set);
    call.Entity = static_cast<uint32_t>(set);
    return call;
}

Call ScriptSetMaterialFloat(uint32_t root, std::string_view material, std::string_view property, float value)
{
    Call call;
    int32_t set = 0;
    call.Result = Table().SetMaterialFloat(root, material.data(), static_cast<int32_t>(material.size()), property.data(),
                                           static_cast<int32_t>(property.size()), value, &set);
    call.Entity = static_cast<uint32_t>(set);
    return call;
}

Call ScriptSetMaterialVector(uint32_t root, std::string_view material, std::string_view property,
                             const Mathematics::Vector4& value)
{
    Call call;
    int32_t set = 0;
    call.Result = Table().SetMaterialVector(root, material.data(), static_cast<int32_t>(material.size()), property.data(),
                                            static_cast<int32_t>(property.size()), &value, &set);
    call.Entity = static_cast<uint32_t>(set);
    return call;
}

Call ScriptSetMaterialAsset(uint32_t root, std::string_view material, std::string_view path)
{
    Call call;
    int32_t set = 0;
    call.Result = Table().SetMaterialAsset(root, material.data(), static_cast<int32_t>(material.size()), path.data(),
                                           static_cast<int32_t>(path.size()), &set);
    call.Entity = static_cast<uint32_t>(set);
    return call;
}

Call ScriptTurnBone(uint32_t root, std::string_view bone, const Mathematics::Quaternion& rotation)
{
    Call call;
    int32_t found = -1;
    call.Result = Table().TurnBone(root, bone.data(), static_cast<int32_t>(bone.size()), &rotation, &found);
    call.Entity = static_cast<uint32_t>(found);
    return call;
}

Call ScriptSetExpression(uint32_t root, std::string_view expression, float weight)
{
    Call call;
    int32_t binds = -1;
    call.Result = Table().SetExpression(root, expression.data(), static_cast<int32_t>(expression.size()), weight, &binds);
    call.Entity = static_cast<uint32_t>(binds);
    return call;
}

// The text a call answers, and its result code.
struct TextCall
{
    int32_t Result = 0;
    std::string Text;
};

TextCall ScriptAvatarInfo(std::string_view model)
{
    TextCall call;
    char text[4096] = {};
    int32_t length = 0;
    call.Result = Table().AvatarInfo(model.data(), static_cast<int32_t>(model.size()), text, sizeof(text), &length);
    call.Text.assign(text, static_cast<size_t>(std::clamp<int32_t>(length, 0, sizeof(text))));
    return call;
}

TextCall ScriptHumanoidClip(std::string_view model, std::string_view clip)
{
    TextCall call;
    char text[128] = {};
    int32_t length = 0;
    call.Result = Table().HumanoidClip(model.data(), static_cast<int32_t>(model.size()), clip.data(),
                                       static_cast<int32_t>(clip.size()), text, sizeof(text), &length);
    call.Text.assign(text, static_cast<size_t>(std::clamp<int32_t>(length, 0, sizeof(text))));
    return call;
}

// A VRM 1.0 avatar of TestFiles::VrmAvatarGlb: its head, a blinking-blocking binary "happy" that bends the face's
// second morph target half way, and a spring from HairRoot to HairTip.
constexpr std::string_view kAvatarExtensions = R"({
  "VRMC_vrm": {"specVersion": "1.0",
    "meta": {"name": "Testa", "authors": ["Ann"], "licenseUrl": "https://vrm.dev/licenses/1.0/",
             "avatarPermission": "onlyAuthor"},
    "humanoid": {"humanBones": {"hips": {"node": 0}, "head": {"node": 1}}},
    "expressions": {"preset": {"happy": {"isBinary": true, "overrideBlink": "block",
                                         "morphTargetBinds": [{"node": 4, "index": 1, "weight": 0.5}]}}}},
  "VRMC_springBone": {"specVersion": "1.0", "springs": [{"joints": [{"node": 2}, {"node": 3}]}]}
})";

std::string LastScriptError()
{
    char text[512] = {};
    int32_t length = 0;
    EXPECT_EQ(GE_GetLastScriptError(text, static_cast<int32_t>(sizeof(text)), &length), GE_Result_Ok);
    return std::string(text, static_cast<std::size_t>(std::min<int32_t>(length, sizeof(text))));
}

template <typename... Components>
int Count()
{
    int count = 0;
    if (ECS::World* world = EngineCore::GetInstance().GetPrimaryWorld())
        world->Query<ECS::Read<Components>...>().Each([&](const Components&...) { ++count; });
    return count;
}

// A project with the Khronos Fox (one skinned, animated mesh) and Lantern (three static meshes), and a host over it.
class ModelsScriptApiTest : public ::testing::Test
{
  protected:
    void Start(bool headless)
    {
        m_PreviousCwd = fs::current_path();
        m_Root = fs::temp_directory_path() / ("models-script-" + GUID::Generate().ToString());
        m_CacheRoot.emplace(m_Root / "cache-root");
        WriteFile(m_Root / "Assets/RenderPipelines/HostTest.rendergraph",
                  R"({"schemaVersion":2,"pipelineName":"HostTest","passes":[],"outputs":{"FinalColor":"View.Color"}})");
        const fs::path models = fs::path(GE_SOURCE_DIR) / "Tests/EditorHarness/rg2-gate1-content/Assets/Models";
        fs::create_directories(m_Root / "Assets/Models");
        fs::copy_file(models / "Fox/Fox.glb", m_Root / "Assets/Models/Fox.glb");
        fs::copy_file(models / "Lantern/Lantern.glb", m_Root / "Assets/Models/Lantern.glb");
        WriteFile(m_Root / "Assets/notes.txt", "not a model");
        WriteFile(m_Root / "Assets/Models/Broken.glb", "not a glTF binary");
        WriteFile(m_Root / "Assets/Models/Face.glb", TestFiles::MorphWeightsGlb(false));
        WriteFile(m_Root / "Assets/Models/Testa.vrm",
                  TestFiles::VrmAvatarGlb(R"(["VRMC_vrm", "VRMC_springBone"])", kAvatarExtensions));
        WriteFile(m_Root / "Assets/Models/Nod.vrma", TestFiles::VrmAnimationGlb());

        ScriptsConfig scripts{};
        scripts.disableClr = true;
        scripts.enableHotReload = false;
        scripts.enableAsyncHotReload = false;
        scripts.enableAutoProjectGeneration = false;
        EngineCore::GetInstance().SetScriptsConfig(scripts);
        ApplicationConfig config{};
        config.Name = "ModelsScriptApiTest";
        config.WindowWidth = kWindowSize;
        config.WindowHeight = kWindowSize;
        config.WorkspaceDirectory = m_Root.string();
        config.AssetDirectory = "Assets";
        config.Headless = headless;
        m_Application = std::make_unique<ModelsApplication>(config);
        ASSERT_TRUE(m_Application->Initialize());
        Rendering::Utils::SetShaderFileLoader(nullptr);
        Rendering::Utils::SetShaderPathResolver(&ResolveBuildShader);
        auto& assetManager = EngineCore::GetInstance().GetAssetManager();
        assetManager.WaitForStartupScan(kAssetSourceAliasProject);
        const auto editorSource = BuildPlayerEditorSourceDesc(EngineCore::GetInstance().GetResolvedAssetRoot(),
                                                              ApplicationPaths::GetInstallAssetsRoot());
        ASSERT_TRUE(editorSource.has_value());
        ASSERT_TRUE(assetManager.RegisterSource(*editorSource));

        RuntimeHostDesc desc;
        desc.Title = "ModelsScriptApiTest";
        desc.WindowWidth = kWindowSize;
        desc.WindowHeight = kWindowSize;
        desc.VSync = false;
        desc.RenderPipeline = "RenderPipelines/HostTest.rendergraph";
        m_Host = std::make_unique<RuntimeHost>(*m_Application, desc, RuntimeHostHooks{});
        if (!m_Host->InitWindow() || !m_Host->InitRendering())
            GTEST_SKIP() << "no window or Vulkan device could be created";
    }

    void TearDown() override
    {
        if (m_Host)
            m_Host->Shutdown();
        m_Host.reset();
        if (m_Application)
            m_Application->Shutdown();
        m_Application.reset();
        m_CacheRoot.reset();
        std::error_code ec;
        fs::current_path(m_PreviousCwd, ec);
        fs::remove_all(m_Root, ec);
    }

    std::string Id(std::string_view relative) const
    {
        const GUID id = EngineCore::GetInstance().GetAssetManager().GetRegistry().GetAssetGUID(
            EngineCore::GetInstance().GetResolvedAssetRoot() / relative);
        EXPECT_FALSE(id.IsNull()) << relative;
        return id.ToString();
    }

    // Calls Instantiate each frame, as a script polls, until it answers an entity; nullopt at the frame cap.
    std::optional<uint32_t> InstantiateWhenLoaded(std::string_view model)
    {
        for (int frame = 0; frame < kFrameCap; ++frame)
        {
            const Call call = ScriptInstantiate(model);
            EXPECT_EQ(call.Result, GE_Result_Ok) << LastScriptError();
            if (call.Entity != ECS::kInvalidEntity)
                return call.Entity;
            m_Application->Tick();
        }
        return std::nullopt;
    }

    // Calls `call` each frame until it answers text; empty at the frame cap.
    template <typename Ask>
    std::string TextWhenLoaded(Ask ask)
    {
        for (int frame = 0; frame < kFrameCap; ++frame)
        {
            const TextCall answer = ask();
            EXPECT_EQ(answer.Result, GE_Result_Ok) << LastScriptError();
            if (!answer.Text.empty() || answer.Result != GE_Result_Ok)
                return answer.Text;
            m_Application->Tick();
        }
        return {};
    }

    fs::path m_PreviousCwd;
    fs::path m_Root;
    std::optional<TestUtils::ScopedPlatformCacheRoot> m_CacheRoot;
    std::unique_ptr<ModelsApplication> m_Application;
    std::unique_ptr<RuntimeHost> m_Host;
};

class ModelsWithRenderer : public ModelsScriptApiTest
{
  protected:
    void SetUp() override { Start(/*headless=*/false); }
};

class ModelsHeadless : public ModelsScriptApiTest
{
  protected:
    void SetUp() override { Start(/*headless=*/true); }
};
} // namespace

TEST_F(ModelsWithRenderer, AnAnimatedModelsRootCarriesItsAnimatorOverSkinnedMeshes)
{
    const std::string fox = Id("Models/Fox.glb");
    EXPECT_EQ(Count<Components::Animator>(), 0);
    const std::optional<uint32_t> root = InstantiateWhenLoaded(fox);
    ASSERT_TRUE(root.has_value()) << "the model never loaded";
    EXPECT_EQ(Count<Components::Animator>(), 1) << "the root's Animator plays the clips";
    EXPECT_GE((Count<Components::SkinnedMeshRenderer, Components::SkeletonRef>()), 1) << "skinned meshes under it";

    const std::optional<uint32_t> second = InstantiateWhenLoaded(fox);
    ASSERT_TRUE(second.has_value());
    EXPECT_NE(*second, *root) << "each call puts another instance in the world";
    EXPECT_EQ(Count<Components::Animator>(), 2);
}

TEST_F(ModelsWithRenderer, AModelOfSeveralMeshesGetsAnEntityForEach)
{
    const int before = Count<Components::MeshRenderer>();
    ASSERT_TRUE(InstantiateWhenLoaded(Id("Models/Lantern.glb")).has_value());
    EXPECT_GE(Count<Components::MeshRenderer>() - before, 2) << "one entity per mesh, not only the first";
    EXPECT_EQ(Count<Components::Animator>(), 0) << "a static model has no Animator";
}

TEST_F(ModelsWithRenderer, IdsThatAreNotModelsAreRefused)
{
    const std::string notes = Id("notes.txt");
    // A text file is an asset too; once it has loaded, it is refused as not a model.
    Call call;
    for (int frame = 0; frame < kFrameCap && call.Result == GE_Result_Ok; ++frame)
    {
        call = ScriptInstantiate(notes);
        m_Application->Tick();
    }
    EXPECT_NE(call.Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("is not a model"), std::string::npos) << LastScriptError();

    EXPECT_NE(ScriptInstantiate(GUID::Generate().ToString()).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("no asset has the id"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptInstantiate("Models/Fox.glb").Result, GE_Result_Ok) << "a path is not an id";
    EXPECT_NE(LastScriptError().find("is not an asset id"), std::string::npos) << LastScriptError();
}

TEST_F(ModelsWithRenderer, AModelThatCannotLoadIsRefusedRatherThanAwaitedForever)
{
    const std::string broken = Id("Models/Broken.glb");
    Call call;
    int frame = 0;
    for (; frame < kFrameCap && call.Result == GE_Result_Ok; ++frame)
    {
        call = ScriptInstantiate(broken);
        EXPECT_EQ(call.Entity, ECS::kInvalidEntity);
        m_Application->Tick();
    }
    ASSERT_NE(call.Result, GE_Result_Ok) << "still waiting after " << frame << " frames";
    EXPECT_NE(LastScriptError().find("could not be loaded"), std::string::npos) << LastScriptError();
}

namespace
{
// The morph weights of the meshes at or under `root`, by entity.
std::vector<std::pair<uint32_t, Components::MorphTargetWeights>> MorphsUnder(uint32_t root)
{
    std::vector<std::pair<uint32_t, Components::MorphTargetWeights>> found;
    ECS::World& world = *EngineCore::GetInstance().GetPrimaryWorld();
    world.Query<ECS::Read<Components::MorphTargetWeights>>().Each(
        [&](ECS::EntityHandle entity, const Components::MorphTargetWeights& weights)
        {
            for (ECS::EntityHandle at = entity; at.IsValid();)
            {
                if (at.id == root)
                {
                    found.emplace_back(entity.id, weights);
                    return;
                }
                const auto* parent = world.GetComponent<Components::Parent>(at);
                at = parent ? parent->Entity : ECS::EntityHandle{};
            }
        });
    return found;
}
} // namespace

namespace
{
// The skeleton runtimes of the meshes at or under `root`, each once.
std::vector<uint32_t> SkeletonsUnder(uint32_t root)
{
    std::vector<uint32_t> found;
    ECS::World& world = *EngineCore::GetInstance().GetPrimaryWorld();
    world.Query<ECS::Read<Components::SkeletonRef>>().Each(
        [&](ECS::EntityHandle entity, const Components::SkeletonRef& reference)
        {
            for (ECS::EntityHandle at = entity; at.IsValid();)
            {
                if (at.id == root)
                {
                    if (std::find(found.begin(), found.end(), reference.runtimeId) == found.end())
                        found.push_back(reference.runtimeId);
                    return;
                }
                const auto* parent = world.GetComponent<Components::Parent>(at);
                at = parent ? parent->Entity : ECS::EntityHandle{};
            }
        });
    return found;
}
} // namespace

TEST_F(ModelsWithRenderer, AMorphWeightIsSetByNameOnTheInstanceItWasAskedFor)
{
    const std::string face = Id("Models/Face.glb");
    const std::optional<uint32_t> first = InstantiateWhenLoaded(face);
    const std::optional<uint32_t> second = InstantiateWhenLoaded(face);
    ASSERT_TRUE(first.has_value() && second.has_value());
    ASSERT_EQ(MorphsUnder(*first).size(), 1u) << "the face mesh carries its morph weights";
    const Components::MorphTargetWeights before = MorphsUnder(*second).at(0).second;
    const uint32_t versionBefore = MorphsUnder(*first).at(0).second.version;

    const Call smile = ScriptSetMorphWeight(*first, "Smile", 0.75f);
    ASSERT_EQ(smile.Result, GE_Result_Ok) << LastScriptError();
    EXPECT_EQ(smile.Entity, 1u) << "one target named Smile";
    const Components::MorphTargetWeights after = MorphsUnder(*first).at(0).second;
    EXPECT_FLOAT_EQ(after.weights[0], 0.75f);
    EXPECT_GT(after.version, versionBefore) << "a changed weight bumps the version the renderer watches";
    EXPECT_FLOAT_EQ(MorphsUnder(*second).at(0).second.weights[0], before.weights[0]) << "the other instance is untouched";

    const Call blink = ScriptSetMorphWeight(*first, "Blink", 1.0f);
    EXPECT_EQ(blink.Entity, 1u);
    EXPECT_FLOAT_EQ(MorphsUnder(*first).at(0).second.weights[1], 1.0f);
    EXPECT_FLOAT_EQ(MorphsUnder(*first).at(0).second.weights[0], 0.75f) << "another target is left as it was";

    const Call none = ScriptSetMorphWeight(*first, "viseme_A", 1.0f);
    EXPECT_EQ(none.Result, GE_Result_Ok);
    EXPECT_EQ(none.Entity, 0u) << "no target of that name: nothing set";
}

TEST_F(ModelsWithRenderer, MorphWeightsRefuseAMissingEntityAnEmptyNameAndANonNumber)
{
    const std::optional<uint32_t> face = InstantiateWhenLoaded(Id("Models/Face.glb"));
    ASSERT_TRUE(face.has_value());
    EXPECT_NE(ScriptSetMorphWeight(ECS::kInvalidEntity, "Smile", 1.0f).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("does not exist"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptSetMorphWeight(*face, "", 1.0f).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("empty"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptSetMorphWeight(*face, "Smile", std::numeric_limits<float>::quiet_NaN()).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("finite"), std::string::npos) << LastScriptError();
}

TEST_F(ModelsWithRenderer, ABoneIsTurnedByNameOnTheInstanceItWasAskedForUntilItIsLetGo)
{
    const std::string fox = Id("Models/Fox.glb");
    const std::optional<uint32_t> first = InstantiateWhenLoaded(fox);
    const std::optional<uint32_t> second = InstantiateWhenLoaded(fox);
    ASSERT_TRUE(first.has_value() && second.has_value());
    ASSERT_EQ(SkeletonsUnder(*first).size(), 1u);
    const auto turns = [&](uint32_t root) { return Engine::Renderer::SkeletonStore::Instance().GetRuntime(SkeletonsUnder(root).at(0))->BoneTurns; };

    const Call head = ScriptTurnBone(*first, "b_Head_05", {0.8660254f, 0.0f, 0.5f, 0.0f});
    ASSERT_EQ(head.Result, GE_Result_Ok) << LastScriptError();
    EXPECT_EQ(head.Entity, 1u) << "one skeleton with a bone named b_Head_05";
    ASSERT_EQ(turns(*first).size(), 1u);
    EXPECT_NEAR(turns(*first)[0].Rotation.y, 0.5f, 1e-5f);
    EXPECT_TRUE(turns(*second).empty()) << "the other instance is untouched";

    EXPECT_EQ(ScriptTurnBone(*first, "b_Head_05", {0.0f, 0.0f, 0.0f, 2.0f}).Entity, 1u);
    ASSERT_EQ(turns(*first).size(), 1u) << "a bone has one turn";
    EXPECT_NEAR(turns(*first)[0].Rotation.z, 1.0f, 1e-5f) << "the rotation is normalized";

    EXPECT_EQ(ScriptTurnBone(*first, "b_Head_05", {1.0f, 0.0f, 0.0f, 0.0f}).Entity, 1u);
    EXPECT_TRUE(turns(*first).empty()) << "the identity lets the bone go";

    const Call none = ScriptTurnBone(*first, "no such bone", {0.8660254f, 0.0f, 0.5f, 0.0f});
    EXPECT_EQ(none.Result, GE_Result_Ok);
    EXPECT_EQ(none.Entity, 0u);
}

namespace
{
// The mesh entities at or under `root`.
std::vector<ECS::EntityHandle> MeshesUnder(uint32_t root)
{
    std::vector<ECS::EntityHandle> found;
    ECS::World& world = *EngineCore::GetInstance().GetPrimaryWorld();
    world.Query<ECS::Read<Components::MeshRenderer>>().Each(
        [&](ECS::EntityHandle entity, const Components::MeshRenderer&)
        {
            for (ECS::EntityHandle at = entity; at.IsValid();)
            {
                if (at.id == root)
                {
                    found.push_back(entity);
                    return;
                }
                const auto* parent = world.GetComponent<Components::Parent>(at);
                at = parent ? parent->Entity : ECS::EntityHandle{};
            }
        });
    return found;
}

// The materials the meshes at or under `root` are drawn with, each once.
std::vector<const Engine::Renderer::Material*> MaterialsUnder(uint32_t root)
{
    std::vector<const Engine::Renderer::Material*> found;
    ECS::World& world = *EngineCore::GetInstance().GetPrimaryWorld();
    const auto& registry = EngineCore::GetInstance().GetRenderServices()->Materials().Registry();
    for (const ECS::EntityHandle mesh : MeshesUnder(root))
    {
        const auto* material = registry.Find(world.GetComponent<Components::MeshRenderer>(mesh)->materialAssetGuid.ToGuid());
        if (std::find(found.begin(), found.end(), material) == found.end())
            found.push_back(material);
    }
    return found;
}

std::array<float, 4> BaseColor(const Engine::Renderer::Material& material)
{
    std::array<float, 4> rgba{};
    material.GetVector(HashStringId("baseColor"), rgba.data(), 4);
    return rgba;
}
} // namespace

TEST_F(ModelsWithRenderer, AMaterialColorIsTheInstancesOwnAndGoesWithItsMeshes)
{
    const std::string lantern = Id("Models/Lantern.glb");
    const std::optional<uint32_t> first = InstantiateWhenLoaded(lantern);
    const std::optional<uint32_t> second = InstantiateWhenLoaded(lantern);
    ASSERT_TRUE(first.has_value() && second.has_value());
    const std::vector<const Engine::Renderer::Material*> shared = MaterialsUnder(*first);
    ASSERT_EQ(shared.size(), 1u) << "the lantern's three meshes share one material";
    ASSERT_NE(shared[0], nullptr);
    EXPECT_EQ(MaterialsUnder(*second), shared) << "instances never written share the model's material";
    const std::array<float, 4> original = BaseColor(*shared[0]);
    const auto& registry = EngineCore::GetInstance().GetRenderServices()->Materials().Registry();
    const size_t before = registry.GetMaterialCount();

    const Call red = ScriptSetMaterialColor(*first, "LanternPost_Mat", {1.0f, 0.0f, 0.0f, 1.0f});
    ASSERT_EQ(red.Result, GE_Result_Ok) << LastScriptError();
    EXPECT_EQ(red.Entity, 1u);
    const std::vector<const Engine::Renderer::Material*> own = MaterialsUnder(*first);
    ASSERT_EQ(own.size(), 1u) << "the instance's meshes share its one copy";
    ASSERT_NE(own[0], nullptr);
    EXPECT_NE(own[0], shared[0]);
    EXPECT_EQ(BaseColor(*own[0]), (std::array<float, 4>{1.0f, 0.0f, 0.0f, 1.0f}));
    EXPECT_EQ(MaterialsUnder(*second), shared) << "the other instance keeps the model's material";
    EXPECT_EQ(BaseColor(*shared[0]), original) << "the model's material is not written";
    EXPECT_EQ(registry.GetMaterialCount(), before + 1);

    EXPECT_EQ(ScriptSetMaterialColor(*first, "LanternPost_Mat", {0.0f, 1.0f, 0.0f, 1.0f}).Entity, 1u);
    EXPECT_EQ(MaterialsUnder(*first), own) << "a later write goes to the same copy";
    EXPECT_EQ(BaseColor(*own[0]), (std::array<float, 4>{0.0f, 1.0f, 0.0f, 1.0f}));
    EXPECT_EQ(registry.GetMaterialCount(), before + 1);
    for (int frame = 0; frame < 3; ++frame)
        m_Application->Tick();

    ECS::World& world = *EngineCore::GetInstance().GetPrimaryWorld();
    for (const ECS::EntityHandle mesh : MeshesUnder(*first))
    {
        world.DestroyEntityImmediate(mesh);
        if (!MeshesUnder(*first).empty())
        {
            EXPECT_EQ(registry.GetMaterialCount(), before + 1) << "the copy stays while a mesh draws with it";
        }
    }
    EXPECT_EQ(registry.GetMaterialCount(), before) << "the copy goes with the last mesh that draws with it";
    for (int frame = 0; frame < 3; ++frame)
        m_Application->Tick();
    EXPECT_EQ(MaterialsUnder(*second), shared);
}

TEST_F(ModelsWithRenderer, AMaterialPropertyIsSetByNameOnTheInstanceAndOneItDoesNotHaveIsRefused)
{
    const std::string lantern = Id("Models/Lantern.glb");
    const std::optional<uint32_t> first = InstantiateWhenLoaded(lantern);
    const std::optional<uint32_t> second = InstantiateWhenLoaded(lantern);
    ASSERT_TRUE(first.has_value() && second.has_value());
    const std::vector<const Engine::Renderer::Material*> shared = MaterialsUnder(*first);
    ASSERT_EQ(shared.size(), 1u);
    ASSERT_NE(shared[0], nullptr);
    const float roughness = shared[0]->GetFloat(HashStringId("roughness"));
    const auto& registry = EngineCore::GetInstance().GetRenderServices()->Materials().Registry();
    const size_t before = registry.GetMaterialCount();

    // Refused before any copy is made.
    EXPECT_NE(ScriptSetMaterialFloat(*first, "LanternPost_Mat", "glow", 1.0f).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("has no property 'glow'"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptSetMaterialFloat(*first, "LanternPost_Mat", "baseColor", 1.0f).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("SetMaterialVector"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptSetMaterialVector(*first, "LanternPost_Mat", "roughness", {1.0f, 1.0f, 1.0f, 1.0f}).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("SetMaterialFloat"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptSetMaterialFloat(*first, "LanternPost_Mat", "", 1.0f).Result, GE_Result_Ok);
    EXPECT_NE(ScriptSetMaterialFloat(*first, "LanternPost_Mat", "roughness", std::numeric_limits<float>::infinity()).Result,
              GE_Result_Ok);
    EXPECT_NE(ScriptSetMaterialFloat(ECS::kInvalidEntity, "LanternPost_Mat", "roughness", 1.0f).Result, GE_Result_Ok);
    EXPECT_EQ(ScriptSetMaterialFloat(*first, "no such material", "roughness", 1.0f).Entity, 0u);
    EXPECT_EQ(registry.GetMaterialCount(), before) << "a refused call makes no copy";
    EXPECT_EQ(MaterialsUnder(*first), shared);

    const Call rough = ScriptSetMaterialFloat(*first, "LanternPost_Mat", "roughness", 0.875f);
    ASSERT_EQ(rough.Result, GE_Result_Ok) << LastScriptError();
    EXPECT_EQ(rough.Entity, 1u);
    const std::vector<const Engine::Renderer::Material*> own = MaterialsUnder(*first);
    ASSERT_EQ(own.size(), 1u);
    ASSERT_NE(own[0], nullptr);
    EXPECT_NE(own[0], shared[0]);
    EXPECT_FLOAT_EQ(own[0]->GetFloat(HashStringId("roughness")), 0.875f);
    EXPECT_FLOAT_EQ(shared[0]->GetFloat(HashStringId("roughness")), roughness);
    EXPECT_EQ(MaterialsUnder(*second), shared);
    // The copy draws as its source does: the same pipeline and textures, on a row of its own.
    EXPECT_EQ(own[0]->GetGraphicsPipelineId().Value, shared[0]->GetGraphicsPipelineId().Value);
    EXPECT_TRUE(std::ranges::equal(own[0]->GetBindlessTextureIndices(), shared[0]->GetBindlessTextureIndices()));
    EXPECT_NE(own[0]->GetGpuSceneMaterialIndex(), shared[0]->GetGpuSceneMaterialIndex());

    const Call tint = ScriptSetMaterialVector(*first, "LanternPost_Mat", "baseColor", {0.25f, 0.5f, 0.75f, 1.0f});
    ASSERT_EQ(tint.Result, GE_Result_Ok) << LastScriptError();
    EXPECT_EQ(tint.Entity, 1u);
    EXPECT_EQ(MaterialsUnder(*first), own) << "every write goes to the instance's one copy";
    EXPECT_EQ(BaseColor(*own[0]), (std::array<float, 4>{0.25f, 0.5f, 0.75f, 1.0f}));
    EXPECT_EQ(registry.GetMaterialCount(), before + 1);
}

namespace
{
// A package's surface shader: two declared properties and a texture of its own.
constexpr std::string_view kPackageSurface = R"(// @property color tint "Tint" default=1,1,1
// @property float stripes "Stripes" default=4 range=0,32
// @texture patternMap srgb
SurfaceOutput EvaluateSurface(SurfaceInput sIn)
{
    SurfaceOutput o = DefaultSurfaceOutput();
    float band = step(0.5, fract(sIn.uv0.y * Props.stripes));
    o.baseColor = Props.tint * mix(0.4, 1.0, band) * texture(GE_USER_TEXTURE(patternMap), sIn.uv0).rgb;
    o.normalWS = normalize(sIn.normalWS);
    return o;
}
)";

// Its .material: the surface and the texture beside it, the texture by its path alone.
constexpr std::string_view kPackageMaterial = R"({
  "schemaVersion": 3,
  "materialName": "Skin",
  "lightingModel": "StandardPBR",
  "surfaceShader": "skin_surface.glsl",
  "alphaMode": "Opaque",
  "properties": {"stripes": 6},
  "textures": {"patternMap": {"path": "textures/pattern.png"}}
})";

// Calls SetMaterialAsset each frame, as a script polls, until it answers meshes; the last call at the frame cap.
Call MaterialAssetWhenReady(Application& application, uint32_t root, std::string_view material, std::string_view path)
{
    Call call;
    for (int frame = 0; frame < kFrameCap; ++frame)
    {
        call = ScriptSetMaterialAsset(root, material, path);
        if (call.Result != GE_Result_Ok || call.Entity != 0)
            return call;
        application.Tick();
    }
    return call;
}
} // namespace

TEST_F(ModelsWithRenderer, AModelsMaterialIsDrawnWithAPackagesMaterialFileWhoseValuesAreTheInstancesOwn)
{
    const fs::path package = m_Root / "package";
    WriteFile(package / "materials/skin_surface.glsl", kPackageSurface);
    WriteFile(package / "materials/skin.material", kPackageMaterial);
    fs::create_directories(package / "materials/textures");
    fs::copy_file(fs::path(GE_SOURCE_DIR) / "Engine/Assets/Textures/GroundGrid.png", package / "materials/textures/pattern.png");
    ASSERT_TRUE(AssetCore::Script::Mount("pkg", package.string()));
    // The adapters a surface composes with, which test executables do not stage beside themselves as a Player does.
    Rendering::MaterialBuildContext context{};
    context.AdapterShaderDir = TestPaths::StagedRenderingShadersDir();
    context.IncludeDirs = {context.AdapterShaderDir};
    context.CacheRoot = m_Root / "shader-cache";
    EngineCore::GetInstance().GetRenderServices()->Materials().SetMaterialBuildContext(context);
    const std::string lantern = Id("Models/Lantern.glb");
    const std::optional<uint32_t> first = InstantiateWhenLoaded(lantern);
    const std::optional<uint32_t> second = InstantiateWhenLoaded(lantern);
    ASSERT_TRUE(first.has_value() && second.has_value());
    const std::vector<const Engine::Renderer::Material*> model = MaterialsUnder(*first);

    EXPECT_NE(ScriptSetMaterialAsset(*first, "no such material", "pkg:materials/skin.material").Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("no mesh of the instance"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptSetMaterialAsset(*first, "LanternPost_Mat", "pkg:materials/none.material").Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("no asset is at"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptSetMaterialAsset(*first, "LanternPost_Mat", "").Result, GE_Result_Ok);
    EXPECT_EQ(MaterialsUnder(*first), model);

    const Call mapped = MaterialAssetWhenReady(*m_Application, *first, "LanternPost_Mat", "pkg:materials/skin.material");
    ASSERT_EQ(mapped.Result, GE_Result_Ok) << LastScriptError();
    EXPECT_EQ(mapped.Entity, 3u) << "the lantern's three meshes";
    const std::vector<const Engine::Renderer::Material*> skin = MaterialsUnder(*first);
    ASSERT_EQ(skin.size(), 1u);
    ASSERT_NE(skin[0], nullptr);
    EXPECT_EQ(skin[0]->GetGuid().ToString(), AssetCore::Script::Find("pkg:materials/skin.material"));
    EXPECT_TRUE(skin[0]->GetGraphicsPipelineId().IsValid()) << "the package's surface shader built";
    EXPECT_FLOAT_EQ(skin[0]->GetFloat(HashStringId("stripes")), 6.0f) << "the .material's value";
    GUID pattern;
    ASSERT_TRUE(EngineCore::GetInstance().GetRenderServices()->Textures().MaterialTextureRefForTesting(
        skin[0]->GetGuid(), HashStringId("patternMap"), pattern))
        << "the texture given by its path is bound";
    EXPECT_EQ(pattern.ToString(), AssetCore::Script::Find("pkg:materials/textures/pattern.png"))
        << "the path is read beside the .material";
    EXPECT_EQ(MaterialsUnder(*second), model) << "the other instance keeps the model's material";

    ASSERT_EQ(MaterialAssetWhenReady(*m_Application, *second, "LanternPost_Mat", "pkg:materials/skin.material").Entity, 3u);
    EXPECT_EQ(MaterialsUnder(*second), skin) << "instances that set no value share the material file";

    const Call stripes = ScriptSetMaterialFloat(*first, "LanternPost_Mat", "stripes", 12.0f);
    ASSERT_EQ(stripes.Result, GE_Result_Ok) << LastScriptError();
    EXPECT_EQ(stripes.Entity, 1u);
    ASSERT_EQ(ScriptSetMaterialVector(*first, "LanternPost_Mat", "tint", {1.0f, 0.25f, 0.0f, 1.0f}).Result, GE_Result_Ok)
        << LastScriptError();
    const std::vector<const Engine::Renderer::Material*> own = MaterialsUnder(*first);
    ASSERT_EQ(own.size(), 1u);
    EXPECT_NE(own[0], skin[0]);
    EXPECT_FLOAT_EQ(own[0]->GetFloat(HashStringId("stripes")), 12.0f);
    float tint[3] = {};
    ASSERT_TRUE(own[0]->GetVector(HashStringId("tint"), tint, 3));
    EXPECT_FLOAT_EQ(tint[1], 0.25f);
    EXPECT_FLOAT_EQ(skin[0]->GetFloat(HashStringId("stripes")), 6.0f) << "the package's material is not written";
    EXPECT_EQ(MaterialsUnder(*second), skin);
    EXPECT_NE(ScriptSetMaterialFloat(*first, "LanternPost_Mat", "roughness", 0.5f).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("its surface declares tint, stripes"), std::string::npos) << LastScriptError();

    EXPECT_EQ(ScriptSetMaterialAsset(*first, "LanternPost_Mat", "pkg:materials/skin.material").Entity, 3u);
    EXPECT_EQ(MaterialsUnder(*first), own) << "the same material file again keeps the instance's values";
}

TEST_F(ModelsWithRenderer, AMaterialOfTheInstancesModelTakesTheColorItIsGiven)
{
    const std::optional<uint32_t> fox = InstantiateWhenLoaded(Id("Models/Fox.glb"));
    ASSERT_TRUE(fox.has_value());
    const auto color = [&] { return BaseColor(*MaterialsUnder(*fox).at(0)); };
    const Call faint = ScriptSetMaterialColor(*fox, "fox_material", {1.0f, 0.5f, 0.5f, 0.25f});
    ASSERT_EQ(faint.Result, GE_Result_Ok) << LastScriptError();
    EXPECT_EQ(faint.Entity, 1u);
    EXPECT_EQ(color(), (std::array<float, 4>{1.0f, 0.5f, 0.5f, 0.25f}));
    EXPECT_EQ(ScriptSetMaterialColor(*fox, "fox_material", {1.0f, 1.0f, 1.0f, 1.0f}).Entity, 1u);
    EXPECT_EQ(color(), (std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f}));
    EXPECT_EQ(ScriptSetMaterialColor(*fox, "no such material", {1.0f, 1.0f, 1.0f, 1.0f}).Entity, 0u);
    EXPECT_NE(ScriptSetMaterialColor(*fox, "", {1.0f, 1.0f, 1.0f, 1.0f}).Result, GE_Result_Ok);
    EXPECT_NE(ScriptSetMaterialColor(*fox, "fox_material", {std::numeric_limits<float>::quiet_NaN(), 1.0f, 1.0f, 1.0f}).Result, GE_Result_Ok);
    EXPECT_NE(ScriptSetMaterialColor(ECS::kInvalidEntity, "fox_material", {1.0f, 1.0f, 1.0f, 1.0f}).Result, GE_Result_Ok);
}

TEST_F(ModelsWithRenderer, BoneTurnsRefuseAMissingEntityAnEmptyNameAndARotationThatIsNone)
{
    const std::optional<uint32_t> fox = InstantiateWhenLoaded(Id("Models/Fox.glb"));
    ASSERT_TRUE(fox.has_value());
    const Mathematics::Quaternion turn{0.8660254f, 0.0f, 0.5f, 0.0f};
    EXPECT_NE(ScriptTurnBone(ECS::kInvalidEntity, "b_Head_05", turn).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("does not exist"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptTurnBone(*fox, "", turn).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("empty"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptTurnBone(*fox, "b_Head_05", {0.0f, 0.0f, 0.0f, 0.0f}).Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("rotation"), std::string::npos) << LastScriptError();
    EXPECT_NE(ScriptTurnBone(*fox, "b_Head_05", {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 1.0f}).Result, GE_Result_Ok);
}

TEST_F(ModelsHeadless, AHostWithoutARendererAnswersNoEntity)
{
    const std::string fox = Id("Models/Fox.glb");
    for (int frame = 0; frame < 30; ++frame)
    {
        const Call call = ScriptInstantiate(fox);
        EXPECT_EQ(call.Result, GE_Result_Ok) << LastScriptError();
        EXPECT_EQ(call.Entity, ECS::kInvalidEntity);
        m_Application->Tick();
    }
    EXPECT_EQ(Count<Components::Animator>(), 0);
}

TEST_F(ModelsHeadless, AVrmAvatarTellsItsMetaBonesAndExpressionsAndAGltfIsNotOne)
{
    const std::string testa = Id("Models/Testa.vrm");
    const std::string text = TextWhenLoaded([&] { return ScriptAvatarInfo(testa); });
    const nlohmann::json info = nlohmann::json::parse(text, nullptr, false);
    ASSERT_TRUE(info.is_object()) << text;
    EXPECT_EQ(info["specVersion"], "1.0");
    EXPECT_EQ(info["front"], "+Z");
    EXPECT_EQ(info["meta"]["name"], "Testa");
    EXPECT_EQ(info["meta"]["avatarPermission"], "onlyAuthor");
    EXPECT_EQ(info["humanBones"]["head"]["node"], "Head");
    EXPECT_FLOAT_EQ(info["humanBones"]["head"]["position"][1].get<float>(), 1.3f);
    EXPECT_EQ(info["expressions"][0]["name"], "happy");
    EXPECT_EQ(info["springs"], 1);

    const std::string face = Id("Models/Face.glb");
    // Loaded, a plain glTF answers no text; it never answers before it has loaded either.
    for (int frame = 0; frame < 30; ++frame)
    {
        const TextCall call = ScriptAvatarInfo(face);
        ASSERT_EQ(call.Result, GE_Result_Ok) << LastScriptError();
        EXPECT_TRUE(call.Text.empty());
        m_Application->Tick();
    }
    // A text file is an asset too; once it has loaded, it is refused as not a model.
    const std::string notes = Id("notes.txt");
    TextCall refused;
    for (int frame = 0; frame < kFrameCap && refused.Result == GE_Result_Ok; ++frame)
    {
        refused = ScriptAvatarInfo(notes);
        m_Application->Tick();
    }
    EXPECT_NE(refused.Result, GE_Result_Ok);
    EXPECT_NE(LastScriptError().find("is not a model"), std::string::npos) << LastScriptError();
}

TEST_F(ModelsHeadless, AVrmAnimationsClipBecomesAClipOfTheAvatarsBones)
{
    const std::string testa = Id("Models/Testa.vrm");
    const std::string nod = Id("Models/Nod.vrma");
    const std::string id = TextWhenLoaded([&] { return ScriptHumanoidClip(testa, nod); });
    ASSERT_FALSE(id.empty()) << LastScriptError();
    EXPECT_EQ(ScriptHumanoidClip(testa, nod).Text, id) << "the same pair gives the same clip";

    auto& clips = Engine::Renderer::ClipStore::Instance();
    const auto clip = clips.Get(clips.GetIndexIfPresent(GUID(id)));
    ASSERT_NE(clip, nullptr);
    EXPECT_FLOAT_EQ(clip->GetDuration(), 1.0f);
    const auto& channels = clip->GetChannels();
    ASSERT_EQ(channels.size(), 1u);
    EXPECT_EQ(channels[0].targetName, "Head");
    EXPECT_EQ(channels[0].boneIndex, 1u);
    // Both rest poses are unturned: the head turns as the file's head does, a quarter about X.
    EXPECT_NEAR(std::fabs(channels[0].keys.back().rotation[0]), 0.70710678f, 1.0e-5f);

    EXPECT_NE(ScriptHumanoidClip(nod, testa).Result, GE_Result_Ok) << "the avatar and the clip swapped";
    EXPECT_NE(LastScriptError().find("is not a VRM avatar"), std::string::npos) << LastScriptError();
}

TEST_F(ModelsWithRenderer, AVrmAvatarsInstanceSwingsItsSpringsAndSetsItsExpressions)
{
    const std::optional<uint32_t> root = InstantiateWhenLoaded(Id("Models/Testa.vrm"));
    ASSERT_TRUE(root.has_value());
    bool springs = false;
    EngineCore::GetInstance().GetPrimaryWorld()->Query<ECS::Read<Components::SkeletonRef>>().Each(
        [&](const Components::SkeletonRef& reference)
        {
            const auto* runtime = Engine::Renderer::SkeletonStore::Instance().GetRuntime(reference.runtimeId);
            springs = springs || (runtime && runtime->Springs);
        });
    EXPECT_TRUE(springs) << "the instance's skeleton has its spring bones";
    // With no clip playing, the instance is posed from its rest with its springs, and a bone turned on it moves its skin.
    const auto palette = [&]
    {
        std::vector<float> matrices;
        EngineCore::GetInstance().GetPrimaryWorld()->Query<ECS::Read<Components::SkeletonRef>>().Each(
            [&](const Components::SkeletonRef& reference)
            {
                if (const auto* runtime = Engine::Renderer::SkeletonStore::Instance().GetRuntime(reference.runtimeId))
                    matrices = runtime->CompactSkinMatrices;
            });
        return matrices;
    };
    for (int frame = 0; frame < 3; ++frame)
        m_Application->Tick();
    const std::vector<float> rest = palette();
    EXPECT_TRUE(std::ranges::any_of(rest, [](float value) { return value != 0.0f; })) << "the rest pose is skinned";
    EXPECT_EQ(ScriptTurnBone(*root, "Head", {0.0f, 0.7071068f, 0.0f, 0.7071068f}).Entity, 1u);
    for (int frame = 0; frame < 3; ++frame)
        m_Application->Tick();
    EXPECT_NE(palette(), rest) << "a bone turned on an avatar with no clip moves its skin";

    const auto faceWeight = [&]
    {
        float weight = -1.0f;
        EngineCore::GetInstance().GetPrimaryWorld()->Query<ECS::Read<Components::MorphTargetWeights>>().Each(
            [&](const Components::MorphTargetWeights& morph) { weight = morph.weights[1]; });
        return weight;
    };
    const Call happy = ScriptSetExpression(*root, "happy", 0.6f);
    ASSERT_EQ(happy.Result, GE_Result_Ok) << LastScriptError();
    EXPECT_EQ(happy.Entity, 1u) << "happy binds one morph target";
    EXPECT_FLOAT_EQ(faceWeight(), 0.5f) << "binary: on from 0.5, at its bind's weight";
    EXPECT_EQ(ScriptSetExpression(*root, "happy", 0.4f).Entity, 1u);
    EXPECT_FLOAT_EQ(faceWeight(), 0.0f);
    EXPECT_EQ(ScriptSetExpression(*root, "surprised", 1.0f).Entity, 0u) << "the avatar has no surprised";
    EXPECT_NE(ScriptSetExpression(*root, "happy", std::numeric_limits<float>::quiet_NaN()).Result, GE_Result_Ok);
    EXPECT_NE(ScriptSetExpression(*root, "", 1.0f).Result, GE_Result_Ok);
}
