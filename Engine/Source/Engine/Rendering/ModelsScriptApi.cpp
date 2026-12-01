#include "Scene/ModelsScriptApi.h"

#include "AssetCore/GUID.h"
#include "Assets/AssetManager.h"
#include "Assets/AssetRegistry.h"
#include "Assets/ModelAsset.h"
#include "Components/Animation/SkeletonRef.h"
#include "Components/Hierarchy.h"
#include "Components/Rendering/MeshRenderer.h"
#include "Components/Rendering/MorphTargetWeights.h"
#include "Core/Engine.h"
#include "ECS/ECSTemplates.h"
#include "ECS/Query.h"
#include "ECS/World.h"
#include "ECSModules/Rendering/SkeletonStore.h"
#include "Engine/Rendering/Material.h"
#include "Engine/Rendering/MaterialRegistry.h"
#include "Engine/Rendering/MaterialSystem.h"
#include "Engine/Rendering/ModelEntityFactory.h"
#include "Engine/Rendering/RenderServices.h"
#include "Engine/Rendering/TextureService.h"
#include "Logger/Logger.h"
#include "SceneDrawWarm.h"
#include "Types/PathUtils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <future>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace GameEngine::Scene::Script
{

namespace
{

// A model whose first instance waits for its draws to warm, from the call that found it loaded.
struct WarmingModel
{
    std::vector<Engine::Renderer::ModelDraw> Draws;
    std::chrono::steady_clock::time_point Since;
    uint32_t Calls = 0;
};

// Main thread only, as Instantiate is.
std::unordered_map<GUID, WarmingModel>& WarmingModels()
{
    static std::unordered_map<GUID, WarmingModel> models;
    return models;
}

std::unordered_set<GUID>& WarmModels()
{
    static std::unordered_set<GUID> models;
    return models;
}

// How long a first instance waits for its model's draws at most; after it, the instance is created
// and a part whose pipeline still builds is drawn once it is ready, as before the warm.
constexpr double kWarmLimitMs = 30000.0;

// The calls (a script calls once a frame) after which a host none of whose views has declared a world
// pass is taken to have none: a view declares it as it renders its first frame.
constexpr uint32_t kCallsBeforeNoWorldPass = 3;

// Whether the first instance of the loaded `model` may be created: once every draw of the model (each
// submesh with the material the model draws it with) is warm, so no part of it, such as a face cover
// that a clip shows only later, is skipped while its pipeline builds at its first draw. The first call
// registers the model's meshes and materials and notes its draws with the scene warm
// (SceneDrawWarm), which builds them over the next frames; the calls after it ask whether they are done.
bool DrawsWarm(Engine::Renderer::RenderServices& renderServices, const ModelAsset& model, const GUID& guid)
{
    if (WarmModels().contains(guid))
        return true;
    Engine::Renderer::SceneDrawWarm& warm = renderServices.Materials().SceneWarm();
    auto [found, first] = WarmingModels().try_emplace(guid);
    WarmingModel& warming = found->second;
    if (first)
    {
        const Engine::Renderer::ModelRenderResources resources =
            Engine::Renderer::ModelEntityFactory::RegisterModelResources(renderServices, model, guid);
        warming.Draws = Engine::Renderer::NoteModelDraws(warm, resources, /*watch=*/true);
        warming.Since = std::chrono::steady_clock::now();
        return false;
    }
    ++warming.Calls;
    // A host whose views declare no world pass (none has rendered yet after a couple of calls, or its
    // render graph has none) has nothing to warm, and waits no longer.
    const bool nothingToWarm = warming.Calls >= kCallsBeforeNoWorldPass && !Engine::Renderer::SceneDrawWarm::HasWorldView(renderServices);
    // A draw is ready once its pipelines are built and its material's textures are bound: an
    // alpha-tested material's prepass waits for its textures, and its colour draw would cut its shape
    // out of the default texture until then.
    const bool ready = nothingToWarm || std::ranges::all_of(warming.Draws, [&](const Engine::Renderer::ModelDraw& draw) {
        return warm.IsWarm(draw.Mesh, draw.Material, renderServices) &&
               renderServices.Textures().IsMaterialTextureBindingComplete(draw.Material);
    });
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - warming.Since).count();
    if (!ready && ms < kWarmLimitMs)
        return false;
    if (nothingToWarm)
        Logger::Log::Debug("Models.Instantiate: no view declares a world pass, so model {} has no draws to warm",
                           guid.ToString());
    else if (ready)
        Logger::Log::Info("Models.Instantiate: the {} draw(s) of model {} are warm {:.0f} ms after it loaded ({} calls); "
                          "its first instance is created",
                          warming.Draws.size(), guid.ToString(), ms, warming.Calls);
    else
        Logger::Log::Warning("Models.Instantiate: the draws of model {} are not all warm after {:.0f} ms; its first instance "
                             "is created anyway, and a part whose pipeline still builds is drawn once it is ready",
                             guid.ToString(), ms);
    WarmModels().insert(guid);
    WarmingModels().erase(found);
    return true;
}

} // namespace

ECS::EntityHandle Instantiate(ECS::World& world, std::string_view model)
{
    const GUID guid{String(model)};
    if (guid.IsNull())
        throw std::invalid_argument(std::format("'{}' is not an asset id: pass the id Assets.Find gives", model));

    EngineCore& engine = EngineCore::GetInstance();
    AssetManager& assets = engine.GetAssetManager();
    if (!assets.GetRegistry().IsAssetRegistered(guid))
        throw std::invalid_argument(std::format("no asset has the id {}", guid.ToString()));

    Engine::Renderer::RenderServices* renderServices = engine.GetRenderServices();
    if (!renderServices)
    {
        // Main thread only (the binding refuses other threads), so the flag needs no lock.
        static bool reported = false;
        if (!reported)
            Logger::Log::Warning("Models.Instantiate: this host has no renderer (a headless run), so no model is put into "
                                 "the world");
        reported = true;
        return {};
    }

    SharedPtr<Asset> asset = assets.GetAsset(guid);
    if (!asset)
    {
        // The first call starts the load; a call while it runs joins it rather than starting another.
        AssetFuture load = assets.LoadAssetAsync(guid);
        if (!load.Valid() || load.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
            return {};
        asset = load.get();
        if (!asset)
            throw std::runtime_error(
                std::format("model {} could not be loaded; the log has why", guid.ToString()));
    }
    if (asset->GetType() != AssetType::Model)
        throw std::invalid_argument(std::format("asset {} ('{}') is not a model: only glTF and GLB files instantiate",
                                                guid.ToString(), PathToUtf8(asset->GetPath())));
    const auto& loaded = static_cast<const ModelAsset&>(*asset);
    if (!loaded.IsLoaded())
        return {};
    // The model's draws are warmed before its first instance (DrawsWarm): no entity until they are.
    if (!DrawsWarm(*renderServices, loaded, guid))
        return {};

    const Engine::Renderer::ModelEntityResult created = Engine::Renderer::ModelEntityFactory::CreateFromModel(
        *renderServices, world, loaded, guid, PathToUtf8(asset->GetPath().stem()));
    if (!created.IsValid())
        throw std::runtime_error(std::format("the engine could not create the entities of model {}; the log has why",
                                             guid.ToString()));
    return created.rootEntity;
}

namespace
{

// Whether `entity` is `root` or under it, following Parent links (at most 64, so a broken cycle cannot hang).
bool IsUnder(ECS::World& world, ECS::EntityHandle entity, ECS::EntityHandle root)
{
    for (int depth = 0; depth < 64 && entity.IsValid(); ++depth)
    {
        if (entity == root)
            return true;
        const auto* parent = world.GetComponent<Components::Parent>(entity);
        if (parent == nullptr)
            return false;
        entity = parent->Entity;
    }
    return false;
}

} // namespace

std::int32_t SetMorphWeight(ECS::World& world, ECS::EntityHandle root, std::string_view target, float weight)
{
    if (!root.IsValid() || !world.IsValid(root))
        throw std::invalid_argument("the entity does not exist");
    if (target.empty())
        throw std::invalid_argument("the target name is empty");
    if (!std::isfinite(weight))
        throw std::invalid_argument("the weight is not a finite number");
    AssetManager* assets = EngineCore::GetInstance().TryGetAssetManager();
    if (assets == nullptr)
        return 0;

    std::int32_t set = 0;
    std::vector<std::pair<ECS::EntityHandle, Components::MorphTargetWeights>> changed;
    world.Query<ECS::Read<Components::MorphTargetWeights>>().Each(
        [&](ECS::EntityHandle entity, const Components::MorphTargetWeights& morph)
        {
            if (morph.weightCount == 0 || !IsUnder(world, entity, root))
                return;
            const SharedPtr<Asset> asset = assets->GetAsset(GUID::FromBytes(morph.sourceModelGuid));
            const auto* model = asset ? dynamic_cast<const ModelAsset*>(asset.get()) : nullptr;
            if (model == nullptr || !model->IsLoaded() || morph.sourceMeshId >= model->GetMeshCount())
                return;
            const Mesh& mesh = model->GetMesh(morph.sourceMeshId);
            const uint32 count = std::min<uint32>(morph.weightCount, static_cast<uint32>(mesh.MorphTargets.size()));
            Components::MorphTargetWeights updated = morph;
            bool differs = false;
            for (uint32 index = 0; index < count; ++index)
            {
                if (mesh.MorphTargets[index].Name != target)
                    continue;
                ++set;
                if (updated.weights[index] != weight)
                {
                    updated.weights[index] = weight;
                    differs = true;
                }
            }
            if (differs)
            {
                ++updated.version;
                changed.emplace_back(entity, updated);
            }
        });
    // Written after the query, as the animation system writes the weights it samples.
    for (const auto& [entity, weights] : changed)
        world.AddComponentImmediate(entity, weights);
    return set;
}

std::int32_t TurnBone(ECS::World& world, ECS::EntityHandle root, std::string_view bone, Mathematics::Quaternion rotation)
{
    if (!root.IsValid() || !world.IsValid(root))
        throw std::invalid_argument("the entity does not exist");
    if (bone.empty())
        throw std::invalid_argument("the bone name is empty");
    glm::quat turn = rotation.GetGLM();
    const float length = glm::length(turn);
    if (!std::isfinite(length) || length < 1e-6f)
        throw std::invalid_argument("the rotation is not one");
    turn = turn / length;
    const bool letGo = std::abs(turn.w) > 1.0f - 1e-7f;

    auto& skeletons = Engine::Renderer::SkeletonStore::Instance();
    const StringId name = HashStringId(bone);
    std::unordered_set<std::uint32_t> done;
    std::int32_t found = 0;
    world.Query<ECS::Read<Components::SkeletonRef>>().Each(
        [&](ECS::EntityHandle entity, const Components::SkeletonRef& reference)
        {
            if (reference.runtimeId == 0 || done.contains(reference.runtimeId) || !IsUnder(world, entity, root))
                return;
            done.insert(reference.runtimeId);
            const auto* skeleton = skeletons.Get(reference.skeletonId);
            auto* runtime = skeletons.GetRuntime(reference.runtimeId);
            if (skeleton == nullptr || runtime == nullptr || skeletons.GetRuntimeSkeletonId(reference.runtimeId) != reference.skeletonId)
                return;
            constexpr std::uint32_t kNone = 0xFFFFFFFFu;
            const std::uint32_t index = skeleton->ResolveBoneIndex(name, kNone);
            if (index == kNone || index >= skeleton->BoneCount)
                return;
            ++found;
            auto& turns = runtime->BoneTurns;
            const auto at = std::find_if(turns.begin(), turns.end(), [&](const Animation::BoneTurn& one) { return one.Bone == index; });
            if (at != turns.end() && !letGo && at->Rotation == turn)
                return;
            if (letGo && at == turns.end())
                return;
            if (letGo)
                turns.erase(at);
            else if (at != turns.end())
                at->Rotation = turn;
            else
                turns.push_back({index, turn});
            ++runtime->BoneTurnVersion;
        });
    return found;
}

std::int32_t SetMaterialColor(ECS::World& world, ECS::EntityHandle root, std::string_view material, Mathematics::Vector4 color)
{
    if (!root.IsValid() || !world.IsValid(root))
        throw std::invalid_argument("the entity does not exist");
    if (material.empty())
        throw std::invalid_argument("the material name is empty");
    const float rgba[4] = {color.x, color.y, color.z, color.w};
    if (!std::ranges::all_of(rgba, [](float value) { return std::isfinite(value); }))
        throw std::invalid_argument("the color is not finite");
    Engine::Renderer::RenderServices* renderServices = EngineCore::GetInstance().GetRenderServices();
    if (renderServices == nullptr)
        return 0;

    Engine::Renderer::MaterialRegistry& registry = renderServices->Materials().Registry();
    std::unordered_set<GUID> done;
    std::int32_t set = 0;
    // A skinned mesh has its material in a MeshRenderer too.
    world.Query<ECS::Read<Components::MeshRenderer>>().Each(
        [&](ECS::EntityHandle entity, const Components::MeshRenderer& renderer)
        {
            const GUID guid = renderer.materialAssetGuid.ToGuid();
            if (guid.IsNull() || done.contains(guid) || !IsUnder(world, entity, root))
                return;
            done.insert(guid);
            Engine::Renderer::Material* found = registry.Find(guid);
            if (found == nullptr || found->GetName() != material)
                return;
            ++set;
            float current[4] = {};
            if (!found->GetVector(HashStringId("baseColor"), current, 4) || !std::ranges::equal(current, rgba))
                found->SetColor(HashStringId("baseColor"), rgba);
        });
    return set;
}

} // namespace GameEngine::Scene::Script
