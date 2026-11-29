#include "Scene/ModelsScriptApi.h"

#include "AssetCore/GUID.h"
#include "Assets/AssetManager.h"
#include "Assets/AssetRegistry.h"
#include "Assets/ModelAsset.h"
#include "Core/Engine.h"
#include "Engine/Rendering/ModelEntityFactory.h"
#include "Engine/Rendering/RenderServices.h"
#include "Logger/Logger.h"
#include "Types/PathUtils.h"

#include <chrono>
#include <format>
#include <future>
#include <stdexcept>
#include <string>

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

} // namespace GameEngine::Scene::Script
