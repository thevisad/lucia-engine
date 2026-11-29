#include "Scene/ModelsScriptApi.h"

#include "AssetCore/GUID.h"
#include "Assets/AssetManager.h"
#include "Assets/AssetRegistry.h"
#include "Assets/ModelAsset.h"
#include "Components/Hierarchy.h"
#include "Components/Rendering/MorphTargetWeights.h"
#include "Core/Engine.h"
#include "ECS/ECSTemplates.h"
#include "ECS/Query.h"
#include "ECS/World.h"
#include "Engine/Rendering/ModelEntityFactory.h"
#include "Engine/Rendering/RenderServices.h"
#include "Logger/Logger.h"
#include "Types/PathUtils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <future>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace GameEngine::Scene::Script
{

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

} // namespace GameEngine::Scene::Script
