#include "Scene/ModelsScriptApi.h"

#include "Animation/Compression/AnimationClipData.h"
#include "Animation/Vrm/HumanoidClipRetarget.h"
#include "Animation/Vrm/VrmAvatar.h"
#include "Animation/Vrm/VrmExpressionMix.h"
#include "AssetCore/AssetsScriptApi.h"
#include "AssetCore/GUID.h"
#include "AssetCore/PathNormalization.h"
#include "Assets/AnimationClip.h"
#include "Assets/AssetManager.h"
#include "Assets/AssetRegistry.h"
#include "Assets/MaterialAsset.h"
#include "Assets/ModelAsset.h"
#include "Components/Animation/SkeletonRef.h"
#include "Components/Hierarchy.h"
#include "Components/Rendering/InstanceMaterial.h"
#include "Components/Rendering/MeshRenderer.h"
#include "Components/Rendering/MorphTargetWeights.h"
#include "Core/Engine.h"
#include "ECS/ECSTemplates.h"
#include "ECS/Query.h"
#include "ECS/World.h"
#include "ECSModules/Rendering/ClipStore.h"
#include "ECSModules/Rendering/SkeletonStore.h"
#include "Engine/Rendering/Material.h"
#include "Engine/Rendering/MaterialRegistry.h"
#include "Engine/Rendering/MaterialSystem.h"
#include "Engine/Rendering/ModelEntityFactory.h"
#include "Engine/Rendering/RenderServices.h"
#include "Engine/Rendering/ShaderCompileErrorLog.h"
#include "Engine/Rendering/TextureService.h"
#include "Logger/Logger.h"
#include "Rendering/Materials/LegacyMaterialLanes.h"
#include "Rendering/Materials/Shader/ShaderPropertyTable.h"
#include "SceneDrawWarm.h"
#include "Types/FlatMap.h"
#include "Types/FlatSet.h"
#include "Types/PathUtils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <future>
#include <iterator>
#include <nlohmann/json.hpp>
#include <span>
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

// The registered asset `model` names. An id that is not one, and one that names no asset, are refused.
GUID FindModelAsset(std::string_view model)
{
    const GUID guid{String(model)};
    if (guid.IsNull())
        throw std::invalid_argument(std::format("'{}' is not an asset id: pass the id Assets.Find gives", model));
    if (!EngineCore::GetInstance().GetAssetManager().GetRegistry().IsAssetRegistered(guid))
        throw std::invalid_argument(std::format("no asset has the id {}", guid.ToString()));
    return guid;
}

// The model `model` names once it has loaded, else null: the first call starts the load, and a call while it runs
// joins it. An asset that is not a model, and a model that could not be loaded, are refused.
SharedPtr<const ModelAsset> LoadedModel(std::string_view model)
{
    const GUID guid = FindModelAsset(model);
    AssetManager& assets = EngineCore::GetInstance().GetAssetManager();
    SharedPtr<Asset> asset = assets.GetAsset(guid);
    if (!asset)
    {
        AssetFuture load = assets.LoadAssetAsync(guid);
        if (!load.Valid() || load.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
            return nullptr;
        asset = load.get();
        if (!asset)
            throw std::runtime_error(std::format("model {} could not be loaded; the log has why", guid.ToString()));
    }
    if (asset->GetType() != AssetType::Model)
        throw std::invalid_argument(std::format("asset {} ('{}') is not a model: only glTF, GLB and VRM files are models",
                                                guid.ToString(), PathToUtf8(asset->GetPath())));
    if (!asset->IsLoaded())
        return nullptr;
    return std::static_pointer_cast<const ModelAsset>(asset);
}

} // namespace

ECS::EntityHandle Instantiate(ECS::World& world, std::string_view model)
{
    EngineCore& engine = EngineCore::GetInstance();
    Engine::Renderer::RenderServices* renderServices = engine.GetRenderServices();
    if (!renderServices)
    {
        // Refuse a bad id first, as a host with a renderer does.
        (void)FindModelAsset(model);
        // Main thread only (the binding refuses other threads), so the flag needs no lock.
        static bool reported = false;
        if (!reported)
            Logger::Log::Warning("Models.Instantiate: this host has no renderer (a headless run), so no model is put into "
                                 "the world");
        reported = true;
        return {};
    }

    const SharedPtr<const ModelAsset> found = LoadedModel(model);
    if (!found)
        return {};
    const ModelAsset& loaded = *found;
    const GUID guid = loaded.GetGUID();
    // The model's draws are warmed before its first instance (DrawsWarm): no entity until they are.
    if (!DrawsWarm(*renderServices, loaded, guid))
        return {};

    const Engine::Renderer::ModelEntityResult created = Engine::Renderer::ModelEntityFactory::CreateFromModel(
        *renderServices, world, loaded, guid, PathToUtf8(loaded.GetPath().stem()));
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

namespace
{

// One mesh of a model instance: the material its model's file gives it and the material it draws with.
struct InstanceMesh
{
    ECS::EntityHandle Entity;
    uint32 ModelMaterial = 0; // the index of the material in the model's file
    std::string ModelMaterialName;
    GUID Drawn;      // MeshRenderer.materialAssetGuid
    GUID OwnCopy;    // the InstanceMaterial copy the mesh holds, null when it holds none
    GUID CopySource; // the material that copy was made from
};

// The meshes at or under `root` whose model's file gives them a material.
std::vector<InstanceMesh> InstanceMeshes(ECS::World& world, ECS::EntityHandle root)
{
    std::vector<InstanceMesh> meshes;
    AssetManager* assets = EngineCore::GetInstance().TryGetAssetManager();
    if (assets == nullptr)
        return meshes;
    SharedPtr<Asset> asset; // the model of the last mesh: the meshes of an instance are of one model
    world.Query<ECS::Read<Components::MeshRenderer>>().Each(
        [&](ECS::EntityHandle entity, const Components::MeshRenderer& renderer)
        {
            if (!IsUnder(world, entity, root))
                return;
            const GUID modelGuid = renderer.modelAssetGuid.ToGuid();
            if (!asset || asset->GetGUID() != modelGuid)
                asset = assets->GetAsset(modelGuid);
            const auto* model = asset ? dynamic_cast<const ModelAsset*>(asset.get()) : nullptr;
            if (model == nullptr || !model->IsLoaded() || renderer.meshId >= model->GetMeshCount())
                return;
            const uint32 index = model->GetMesh(renderer.meshId).MaterialIndex;
            if (index >= model->GetMaterials().size())
                return;
            const auto* own = world.GetComponent<Components::InstanceMaterial>(entity);
            meshes.push_back({entity, index, model->GetMaterials()[index].Name, renderer.materialAssetGuid.ToGuid(),
                              own ? own->Copy.ToGuid() : GUID{}, own ? own->Source.ToGuid() : GUID{}});
        });
    return meshes;
}

// Moves `mesh` to the material copy `copy` of `source`, which the caller has acquired for it, and releases the copy it
// held.
void DrawWithCopy(ECS::World& world, const InstanceMesh& mesh, const GUID& copy, const GUID& source)
{
    world.GetComponentForWrite<Components::MeshRenderer>(mesh.Entity)->materialAssetGuid.Set(copy);
    if (!mesh.OwnCopy.IsNull())
        world.RemoveComponentImmediate<Components::InstanceMaterial>(mesh.Entity);
    Components::InstanceMaterial own{};
    own.Copy.Set(copy);
    own.Source.Set(source);
    world.AddComponentImmediate(mesh.Entity, own);
}

// The materials `meshes` draw with, each the instance's own: a mesh that draws a material it does not own moves to the
// instance's copy of it first, one copy of each material for all of `meshes`. A value written to them reaches this
// instance alone. A mesh whose material is not registered is left out.
std::vector<Engine::Renderer::Material*> OwnMaterials(ECS::World& world, Engine::Renderer::MaterialSystem& materials,
                                                      std::span<const InstanceMesh> meshes)
{
    Engine::Renderer::MaterialRegistry& registry = materials.Registry();
    FlatMap<GUID, GUID> copies; // a material the meshes shared -> the copy this call made of it
    std::vector<Engine::Renderer::Material*> own;
    for (const InstanceMesh& mesh : meshes)
    {
        GUID drawn = mesh.Drawn;
        if (drawn.IsNull() || registry.Find(drawn) == nullptr)
            continue;
        if (drawn != mesh.OwnCopy)
        {
            const GUID* made = copies.Find(drawn);
            const GUID copy = made ? *made : GUID::Generate();
            if (materials.AcquireMaterialCopy(drawn, copy) == nullptr)
                continue;
            copies.InsertOrAssign(drawn, copy);
            DrawWithCopy(world, mesh, copy, drawn);
            drawn = copy;
        }
        Engine::Renderer::Material* material = registry.Find(drawn);
        if (material != nullptr && std::ranges::find(own, material) == own.end())
            own.push_back(material);
    }
    return own;
}

// The property names a script may set on `material`, for an error message.
std::string ScriptPropertyNames(const Engine::Renderer::Material& material)
{
    std::string names;
    const Rendering::ShaderPropertyTable* declared = material.GetDeclaredProperties();
    if (declared == nullptr || !declared->HasSurfaceDeclarations)
        return "its surface declares no // @property, so it has the fixed ones (baseColor, metallic, roughness and the like)";
    for (const Rendering::ShaderProperty& property : declared->Properties)
    {
        if (!property.HasLane || property.Type == Rendering::ShaderPropertyType::Bool ||
            property.Type == Rendering::ShaderPropertyType::Int || property.Type == Rendering::ShaderPropertyType::Enum)
            continue;
        names += names.empty() ? "its surface declares " : ", ";
        names += property.Name;
    }
    return names.empty() ? "its surface declares no float, vector or color property" : names;
}

// How many floats the property `property` of `material` holds, checked to be a float (`vector` false) or a vector or a
// color (`vector` true). A property the material does not have, and one of another type, are refused.
uint32_t ScriptPropertyComponents(const Engine::Renderer::Material& material, std::string_view property, bool vector)
{
    const Rendering::ShaderPropertyTable* declared = material.GetDeclaredProperties();
    const bool declares = declared != nullptr && declared->HasSurfaceDeclarations;
    uint32_t components = 0;
    std::string_view type = "float";
    if (const Rendering::ShaderProperty* found = declares ? declared->Find(property) : nullptr; found && found->HasLane)
    {
        type = Rendering::ShaderPropertyTypeName(found->Type);
        if (found->Type == Rendering::ShaderPropertyType::Bool || found->Type == Rendering::ShaderPropertyType::Int ||
            found->Type == Rendering::ShaderPropertyType::Enum)
            throw std::invalid_argument(std::format("the property '{}' of material '{}' is a {}: a script sets float, "
                                                    "vector and color properties",
                                                    property, material.GetName(), type));
        components = found->ComponentCount();
    }
    else if (!declares || declared->UsesLegacySurfaceLanes)
    {
        const auto lane = std::ranges::find(Rendering::kLegacyMaterialLanes, property, &Rendering::LegacyMaterialLane::Name);
        if (lane != Rendering::kLegacyMaterialLanes.end())
        {
            components = lane->Components;
            type = components == 1 ? "float" : "vector";
        }
    }
    if (components == 0)
        throw std::invalid_argument(std::format("material '{}' has no property '{}': {}", material.GetName(), property,
                                                ScriptPropertyNames(material)));
    if (vector != (components > 1))
        throw std::invalid_argument(std::format("the property '{}' of material '{}' is a {}: set it with {}", property,
                                                material.GetName(), type,
                                                vector ? "SetMaterialFloat" : "SetMaterialVector"));
    return components;
}

// Writes `values` (one float, or the x, y, z and w of a vector) to the property `property` of the instance's own copy
// of each material named `material` that `root` or a mesh under it draws with, and returns how many it wrote.
std::int32_t SetInstanceProperty(ECS::World& world, ECS::EntityHandle root, std::string_view material,
                                 std::string_view property, std::span<const float> values)
{
    if (!root.IsValid() || !world.IsValid(root))
        throw std::invalid_argument("the entity does not exist");
    if (material.empty())
        throw std::invalid_argument("the material name is empty");
    if (property.empty())
        throw std::invalid_argument("the property name is empty");
    if (!std::ranges::all_of(values, [](float value) { return std::isfinite(value); }))
        throw std::invalid_argument("the value is not finite");
    Engine::Renderer::RenderServices* renderServices = EngineCore::GetInstance().GetRenderServices();
    if (renderServices == nullptr)
        return 0;

    Engine::Renderer::MaterialSystem& materials = renderServices->Materials();
    std::vector<InstanceMesh> meshes = InstanceMeshes(world, root);
    std::erase_if(meshes, [&](const InstanceMesh& mesh) { return mesh.ModelMaterialName != material; });
    const bool vector = values.size() > 1;
    // Refused before any copy is made.
    for (const InstanceMesh& mesh : meshes)
    {
        if (const Engine::Renderer::Material* drawn = materials.Registry().Find(mesh.Drawn))
            ScriptPropertyComponents(*drawn, property, vector);
    }
    const StringId name = HashStringId(property);
    std::int32_t set = 0;
    for (Engine::Renderer::Material* own : OwnMaterials(world, materials, meshes))
    {
        const uint32_t components = ScriptPropertyComponents(*own, property, vector);
        own->SetVector(name, values.data(), std::min<uint32_t>(components, static_cast<uint32_t>(values.size())));
        ++set;
    }
    return set;
}

} // namespace

std::int32_t SetMaterialColor(ECS::World& world, ECS::EntityHandle root, std::string_view material, Mathematics::Vector4 color)
{
    const float rgba[4] = {color.x, color.y, color.z, color.w};
    return SetInstanceProperty(world, root, material, "baseColor", rgba);
}

std::int32_t SetMaterialFloat(ECS::World& world, ECS::EntityHandle root, std::string_view material, std::string_view property,
                              float value)
{
    return SetInstanceProperty(world, root, material, property, std::span<const float>(&value, 1));
}

std::int32_t SetMaterialVector(ECS::World& world, ECS::EntityHandle root, std::string_view material, std::string_view property,
                               Mathematics::Vector4 value)
{
    const float xyzw[4] = {value.x, value.y, value.z, value.w};
    return SetInstanceProperty(world, root, material, property, xyzw);
}

namespace
{

// A material file whose draws on an instance's meshes are warming, from the call that registered it.
struct WarmingMaterial
{
    FlatSet<uint64> Watched; // the meshes whose draws with the material are watched
    std::chrono::steady_clock::time_point Since;
    uint32_t Calls = 0;
};

// Main thread only, as SetMaterialAsset is.
std::unordered_map<GUID, WarmingMaterial>& WarmingMaterials()
{
    static std::unordered_map<GUID, WarmingMaterial> materials;
    return materials;
}

// The material file `path` names, as Assets.Find reads a path, once it has loaded; null while it loads (the first call
// starts the load). A path that names no asset, an asset that is not a material and one that could not be loaded are
// refused.
SharedPtr<const MaterialAsset> LoadedMaterial(std::string_view path)
{
    const std::string id = AssetCore::Script::Find(path);
    if (id.empty())
        throw std::invalid_argument(std::format("no asset is at '{}': give a path in the project's assets, or \"alias:path\" "
                                                "in a folder Assets.Mount mounted",
                                                path));
    const GUID guid{id};
    AssetManager& assets = EngineCore::GetInstance().GetAssetManager();
    SharedPtr<Asset> asset = assets.GetAsset(guid);
    if (!asset)
    {
        AssetFuture load = assets.LoadAssetAsync(guid);
        if (!load.Valid() || load.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
            return nullptr;
        asset = load.get();
        if (!asset)
            throw std::runtime_error(std::format("the material '{}' could not be loaded; the log has why", path));
    }
    if (asset->GetType() != AssetType::Material)
        throw std::invalid_argument(std::format("'{}' is not a material: give a .material file", path));
    if (!asset->IsLoaded())
        return nullptr;
    return std::static_pointer_cast<const MaterialAsset>(asset);
}

// The first line a failed build of `material` (registered from a material file) logged, empty when none is recorded.
std::string ShaderBuildError(Engine::Renderer::MaterialSystem& materials, const Engine::Renderer::Material& material)
{
    const std::string path = AssetPaths::NormalizeForRegistryKey(material.GetMaterialAssetPath());
    for (const Engine::Renderer::ShaderCompileErrorLog::Entry& entry : materials.ShaderErrors().Snapshot())
    {
        if (entry.MaterialName == material.GetName() && !entry.Errors.empty() &&
            AssetPaths::NormalizeForRegistryKey(entry.MaterialAssetPath) == path)
            return entry.Errors.front();
    }
    return {};
}

// Whether the meshes of `meshes` can draw with the material file `guid` from the next frame on: its shaders are built
// for them and its textures are bound. The first call registers the material and watches its draws with the scene warm
// (SceneDrawWarm), which builds them over the next frames; the calls after it ask whether they are done. A material
// whose shader did not build is refused.
bool MaterialDrawsWarm(Engine::Renderer::RenderServices& renderServices, ECS::World& world, const GUID& guid,
                       const MaterialAsset& asset, std::string_view path, std::span<const InstanceMesh> meshes)
{
    Engine::Renderer::MaterialSystem& materials = renderServices.Materials();
    auto [found, first] = WarmingMaterials().try_emplace(guid);
    WarmingMaterial& warming = found->second;
    if (first)
        warming.Since = std::chrono::steady_clock::now();
    ++warming.Calls;
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - warming.Since).count();

    const Engine::Renderer::Material* registered = materials.Registry().Find(guid);
    if (registered == nullptr)
        registered = renderServices.RegisterAndPrewarmMaterial(guid, asset.GetDocument());
    if (registered == nullptr)
    {
        WarmingMaterials().erase(found);
        throw std::runtime_error(std::format("the material '{}' could not be registered; the log has why", path));
    }
    if (!registered->GetGraphicsPipelineId().IsValid() && !materials.IsBaseCompileInFlight(guid))
    {
        if (const std::string error = ShaderBuildError(materials, *registered); !error.empty() || ms >= kWarmLimitMs)
        {
            WarmingMaterials().erase(found);
            throw std::runtime_error(std::format("the shader of the material '{}' did not build: {}", path,
                                                 error.empty() ? "the log has why" : error));
        }
        // Registered before the engine could build shaders: registering it again builds it.
        renderServices.RegisterAndPrewarmMaterial(guid, asset.GetDocument());
        return false;
    }

    Engine::Renderer::SceneDrawWarm& warm = materials.SceneWarm();
    // A host whose views declare no world pass (none has rendered yet after a few calls, or its render graph has none)
    // has no draws to warm.
    const bool nothingToWarm =
        warming.Calls > kCallsBeforeNoWorldPass && !Engine::Renderer::SceneDrawWarm::HasWorldView(renderServices);
    bool warmDraws = true;
    for (const InstanceMesh& mesh : meshes)
    {
        const Rendering::MeshGPUHandle handle(world.GetComponent<Components::MeshRenderer>(mesh.Entity)->meshGpuHandleId);
        if (warming.Watched.Insert(static_cast<uint64>(handle)))
            warm.Watch(handle, guid);
        warmDraws = warmDraws && warm.IsWarm(handle, guid, renderServices);
    }
    const bool ready = registered->GetGraphicsPipelineId().IsValid() &&
                       renderServices.Textures().IsMaterialTextureBindingComplete(guid) && (nothingToWarm || warmDraws);
    if (!ready && (ms < kWarmLimitMs || !registered->GetGraphicsPipelineId().IsValid()))
        return false;
    if (!ready)
        Logger::Log::Warning("Models.SetMaterialAsset: the draws of '{}' are not all warm after {:.0f} ms; the meshes take it "
                             "anyway, and a draw whose pipeline still builds is drawn once it is ready",
                             path, ms);
    else
        Logger::Log::Info("Models.SetMaterialAsset: '{}' draws on {} mesh(es), warm {:.0f} ms after the first call", path,
                          meshes.size(), ms);
    WarmingMaterials().erase(found);
    return true;
}

} // namespace

std::int32_t SetMaterialAsset(ECS::World& world, ECS::EntityHandle root, std::string_view material, std::string_view path)
{
    if (!root.IsValid() || !world.IsValid(root))
        throw std::invalid_argument("the entity does not exist");
    if (material.empty())
        throw std::invalid_argument("the material name is empty");
    if (path.empty())
        throw std::invalid_argument("the path is empty");
    Engine::Renderer::RenderServices* renderServices = EngineCore::GetInstance().GetRenderServices();
    if (renderServices == nullptr)
        return 0;

    std::vector<InstanceMesh> meshes = InstanceMeshes(world, root);
    std::erase_if(meshes, [&](const InstanceMesh& mesh) { return mesh.ModelMaterialName != material; });
    if (meshes.empty())
        throw std::invalid_argument(std::format("no mesh of the instance is drawn with a material named '{}' in its model's "
                                                "file",
                                                material));
    const SharedPtr<const MaterialAsset> loaded = LoadedMaterial(path);
    if (!loaded)
        return 0;
    const GUID guid = loaded->GetGUID();
    // A mesh already on the material, or on the instance's copy of it, keeps what it draws.
    std::vector<InstanceMesh> moving;
    std::ranges::copy_if(meshes, std::back_inserter(moving), [&](const InstanceMesh& mesh)
                         { return mesh.Drawn != guid && (mesh.Drawn != mesh.OwnCopy || mesh.CopySource != guid); });
    if (!moving.empty() && !MaterialDrawsWarm(*renderServices, world, guid, *loaded, path, moving))
        return 0;
    for (const InstanceMesh& mesh : moving)
    {
        world.GetComponentForWrite<Components::MeshRenderer>(mesh.Entity)->materialAssetGuid.Set(guid);
        if (!mesh.OwnCopy.IsNull())
            world.RemoveComponentImmediate<Components::InstanceMaterial>(mesh.Entity);
    }
    return static_cast<std::int32_t>(meshes.size());
}

namespace
{

nlohmann::json MetaJson(const Animation::VrmAvatar::Meta& meta)
{
    return {
        {"name", meta.Name},
        {"version", meta.Version},
        {"authors", meta.Authors},
        {"copyrightInformation", meta.CopyrightInformation},
        {"contactInformation", meta.ContactInformation},
        {"references", meta.References},
        {"licenseUrl", meta.LicenseUrl},
        {"licenseName", meta.LicenseName},
        {"otherLicenseUrl", meta.OtherLicenseUrl},
        {"avatarPermission", meta.AvatarPermission},
        {"commercialUsage", meta.CommercialUsage},
        {"allowExcessivelyViolentUsage", meta.AllowExcessivelyViolentUsage},
        {"allowExcessivelySexualUsage", meta.AllowExcessivelySexualUsage},
        {"allowPoliticalOrReligiousUsage", meta.AllowPoliticalOrReligiousUsage},
        {"allowAntisocialOrHateUsage", meta.AllowAntisocialOrHateUsage},
        {"creditNotation", meta.CreditNotation},
        {"allowRedistribution", meta.AllowRedistribution},
        {"modification", meta.Modification},
    };
}

// Where `bone` of `skeleton` is at rest, in the model's axes. (At most 4096 parents, so a broken hierarchy cannot hang.)
nlohmann::json RestPosition(const Engine::Renderer::SkeletonData& skeleton, int32 bone)
{
    float position[3] = {0.0f, 0.0f, 0.0f};
    for (int depth = 0; depth < 4096 && bone >= 0 && static_cast<uint32>(bone) < skeleton.BoneCount &&
                        skeleton.RestLocalMatrix.size() >= (static_cast<size_t>(bone) + 1u) * 16u;
         ++depth)
    {
        const float* m = &skeleton.RestLocalMatrix[static_cast<size_t>(bone) * 16u];
        const float local[3] = {position[0], position[1], position[2]};
        for (int row = 0; row < 3; ++row)
            position[row] = m[row] * local[0] + m[4 + row] * local[1] + m[8 + row] * local[2] + m[12 + row];
        bone = skeleton.Parent[static_cast<uint32>(bone)];
    }
    return {position[0], position[1], position[2]};
}

// The VRM avatar instance under `root`: its skeleton runtime and the loaded model it is of; empty for an instance
// that is not of a loaded VRM avatar.
struct AvatarInstance
{
    Engine::Renderer::SkeletonRuntimeState* Runtime = nullptr;
    SharedPtr<const ModelAsset> Model;
};

AvatarInstance FindAvatarInstance(ECS::World& world, ECS::EntityHandle root)
{
    auto& skeletons = Engine::Renderer::SkeletonStore::Instance();
    uint32 runtimeId = 0;
    world.Query<ECS::Read<Components::SkeletonRef>>().Each(
        [&](ECS::EntityHandle entity, const Components::SkeletonRef& reference)
        {
            if (runtimeId == 0 && reference.runtimeId != 0 && IsUnder(world, entity, root))
                runtimeId = reference.runtimeId;
        });
    AvatarInstance instance;
    instance.Runtime = skeletons.GetRuntime(runtimeId);
    AssetManager* assets = EngineCore::GetInstance().TryGetAssetManager();
    if (!instance.Runtime || !assets)
        return {};
    const SharedPtr<Asset> asset = assets->GetAsset(instance.Runtime->Source.ModelGuid);
    const auto* model = asset ? dynamic_cast<const ModelAsset*>(asset.get()) : nullptr;
    if (!model || !model->IsLoaded() || !model->GetVrmAvatar())
        return {};
    instance.Model = std::static_pointer_cast<const ModelAsset>(asset);
    return instance;
}

// Writes the morph target weights of `mix` into the meshes of the instance under `root`.
void ApplyMorphs(ECS::World& world, ECS::EntityHandle root, const ModelAsset& model, const Animation::VrmExpressionMix& mix)
{
    const GUID modelGuid = model.GetGUID();
    std::vector<std::pair<ECS::EntityHandle, Components::MorphTargetWeights>> changed;
    world.Query<ECS::Read<Components::MorphTargetWeights>>().Each(
        [&](ECS::EntityHandle entity, const Components::MorphTargetWeights& morph)
        {
            if (morph.weightCount == 0 || morph.sourceMeshId >= model.GetMeshCount() ||
                GUID::FromBytes(morph.sourceModelGuid) != modelGuid || !IsUnder(world, entity, root))
                return;
            const int32 node = model.GetMesh(morph.sourceMeshId).SourceNodeIndex;
            Components::MorphTargetWeights updated = morph;
            bool differs = false;
            for (uint32 target = 0; target < morph.weightCount; ++target)
            {
                const float* weight = mix.Morphs.Find(Animation::VrmExpressionMix::Key(node, target));
                if (weight && updated.weights[target] != *weight)
                {
                    updated.weights[target] = *weight;
                    differs = true;
                }
            }
            if (differs)
            {
                ++updated.version;
                changed.emplace_back(entity, updated);
            }
        });
    for (const auto& [entity, weights] : changed)
        world.AddComponentImmediate(entity, weights);
}

// Writes the base colors of `mix` into the instance's own copies of the materials they bind: each material's own color
// mixed toward its binds' targets.
void ApplyBaseColors(ECS::World& world, ECS::EntityHandle root, const ModelAsset& model,
                     const Animation::VrmExpressionMix& mix)
{
    Engine::Renderer::RenderServices* renderServices = EngineCore::GetInstance().GetRenderServices();
    if (renderServices == nullptr || mix.BaseColors.Empty())
        return;
    const auto& materials = model.GetMaterials();
    const std::vector<InstanceMesh> meshes = InstanceMeshes(world, root);
    for (const auto& [index, color] : mix.BaseColors)
    {
        if (index < 0 || static_cast<size_t>(index) >= materials.size())
            continue;
        std::vector<InstanceMesh> bound;
        std::ranges::copy_if(meshes, std::back_inserter(bound),
                             [&](const InstanceMesh& mesh) { return mesh.ModelMaterial == static_cast<uint32>(index); });
        const float* base = materials[static_cast<size_t>(index)].DiffuseColor;
        const float keep = std::max(0.0f, 1.0f - color.Weight);
        const float rgba[4] = {base[0] * keep + color.Colors.x, base[1] * keep + color.Colors.y,
                               base[2] * keep + color.Colors.z, base[3] * keep + color.Colors.w};
        for (Engine::Renderer::Material* own : OwnMaterials(world, renderServices->Materials(), bound))
            own->SetColor(HashStringId("baseColor"), rgba);
    }
}

} // namespace

std::string AvatarInfo(std::string_view model)
{
    const SharedPtr<const ModelAsset> loaded = LoadedModel(model);
    if (!loaded || !loaded->GetVrmAvatar())
        return {};
    const Animation::VrmAvatar& avatar = *loaded->GetVrmAvatar();
    const auto* skeleton = Engine::Renderer::SkeletonStore::Instance().Get(loaded->GetSkeletonId());
    nlohmann::json bones = nlohmann::json::object();
    for (const Animation::VrmAvatar::HumanBone& bone : avatar.HumanBones)
    {
        if (skeleton && static_cast<uint32>(bone.Node) < skeleton->BoneNames.size())
            bones[bone.Name] = {{"node", skeleton->BoneNames[static_cast<uint32>(bone.Node)]},
                                {"position", RestPosition(*skeleton, bone.Node)}};
    }
    float lowest[3];
    float highest[3];
    loaded->GetBoundingBox(lowest, highest);
    nlohmann::json expressions = nlohmann::json::array();
    for (const Animation::VrmAvatar::Expression& expression : avatar.Expressions)
        expressions.push_back({{"name", expression.Name}, {"preset", expression.IsPreset}, {"binary", expression.IsBinary}});
    size_t springs = 0;
    for (const Animation::VrmAvatar::Spring& spring : avatar.Springs)
        springs += spring.Joints.size();
    const bool vrm0 = avatar.Version == Animation::VrmAvatar::SpecVersion::Vrm0;
    const nlohmann::json info = {
        {"specVersion", vrm0 ? "0.x" : "1.0"},
        {"front", vrm0 ? "-Z" : "+Z"},
        {"meta", MetaJson(avatar.AvatarMeta)},
        {"humanBones", std::move(bones)},
        {"expressions", std::move(expressions)},
        {"lookAt",
         {{"type", avatar.Look.Type},
          {"offsetFromHead", {avatar.Look.OffsetFromHead.x, avatar.Look.OffsetFromHead.y, avatar.Look.OffsetFromHead.z}}}},
        {"springs", springs},
        {"bounds", {{"min", {lowest[0], lowest[1], lowest[2]}}, {"max", {highest[0], highest[1], highest[2]}}}},
    };
    // A file's text need not be valid UTF-8: such bytes read as U+FFFD.
    return info.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::int32_t SetExpression(ECS::World& world, ECS::EntityHandle root, std::string_view expression, float weight)
{
    if (!root.IsValid() || !world.IsValid(root))
        throw std::invalid_argument("the entity does not exist");
    if (expression.empty())
        throw std::invalid_argument("the expression name is empty");
    if (!std::isfinite(weight))
        throw std::invalid_argument("the weight is not a finite number");
    const AvatarInstance instance = FindAvatarInstance(world, root);
    if (!instance.Model)
        return 0;
    const Animation::VrmAvatar& avatar = *instance.Model->GetVrmAvatar();
    const int32 index = avatar.FindExpression(expression);
    if (index < 0)
        return 0;
    std::vector<float>& weights = instance.Runtime->ExpressionWeights;
    weights.resize(avatar.Expressions.size(), 0.0f);
    weights[static_cast<size_t>(index)] = std::clamp(weight, 0.0f, 1.0f);

    Animation::VrmExpressionMix mix;
    mix.Mix(avatar, weights);
    ApplyMorphs(world, root, *instance.Model, mix);
    ApplyBaseColors(world, root, *instance.Model, mix);
    const Animation::VrmAvatar::Expression& set = avatar.Expressions[static_cast<size_t>(index)];
    return static_cast<std::int32_t>(set.MorphBinds.size() + set.ColorBinds.size());
}

std::string HumanoidClip(std::string_view model, std::string_view clip)
{
    const SharedPtr<const ModelAsset> avatarModel = LoadedModel(model);
    const SharedPtr<const ModelAsset> clipModel = LoadedModel(clip);
    if (!avatarModel || !clipModel)
        return {};
    const std::shared_ptr<const Animation::VrmAvatar>& avatar = avatarModel->GetVrmAvatar();
    if (!avatar)
        throw std::invalid_argument(std::format("model {} is not a VRM avatar: pass a .vrm file's id",
                                                avatarModel->GetGUID().ToString()));
    const std::shared_ptr<const Animation::VrmAnimationHumanoid>& humanoid = clipModel->GetVrmAnimationHumanoid();
    if (!humanoid || clipModel->GetEmbeddedClipGuids().empty())
        throw std::invalid_argument(std::format("clip {} is not a VRM animation with a clip: pass a .vrma file's id",
                                                clipModel->GetGUID().ToString()));

    const GUID id = GUID::Derive(avatarModel->GetGUID(), "humanoidClip:" + clipModel->GetGUID().ToString());
    auto& clips = Engine::Renderer::ClipStore::Instance();
    if (clips.GetIndexIfPresent(id) != 0)
        return id.ToString();
    // The animation's clip is published to the store on the main thread after the load: wait for it.
    const uint32 sourceIndex = clips.GetIndexIfPresent(clipModel->GetEmbeddedClipGuids().front());
    const SharedPtr<AnimationClip> source = sourceIndex != 0 ? clips.Get(sourceIndex) : nullptr;
    const auto data = source ? source->GetRuntimeData() : nullptr;
    auto& skeletons = Engine::Renderer::SkeletonStore::Instance();
    const auto* sourceSkeleton = skeletons.Get(clipModel->GetSkeletonId());
    const auto* targetSkeleton = skeletons.Get(avatarModel->GetSkeletonId());
    if (!data || !sourceSkeleton || !targetSkeleton)
        return {};
    std::vector<Animation::AnimChannel> channels;
    if (!data->DecodeChannels(channels))
        throw std::runtime_error(std::format("the clip of {} could not be read", clipModel->GetGUID().ToString()));
    const std::vector<Animation::AnimChannel> retargeted =
        Animation::RetargetHumanoidClip(channels, *sourceSkeleton, *humanoid, *targetSkeleton, *avatar);
    if (retargeted.empty())
        throw std::invalid_argument(std::format("no bone the clip of {} moves is a humanoid bone of model {}",
                                                clipModel->GetGUID().ToString(), avatarModel->GetGUID().ToString()));
    auto made = std::make_shared<AnimationClip>(id, avatarModel->GetPath());
    made->SetChannelsAndDuration(retargeted, source->GetDuration());
    clips.RegisterRuntimeClip(id, std::move(made));
    Logger::Log::Info("Models.HumanoidClip: '{}' plays on '{}' with {} of its {} channels", PathToUtf8(clipModel->GetPath().filename()),
                      PathToUtf8(avatarModel->GetPath().filename()), retargeted.size(), channels.size());
    return id.ToString();
}

} // namespace GameEngine::Scene::Script
