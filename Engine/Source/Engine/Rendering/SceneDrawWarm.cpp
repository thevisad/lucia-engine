#include "SceneDrawWarm.h"

#include "Engine/Rendering/Material.h"
#include "Engine/Rendering/DepthDrawRecorder.h"
#include "Engine/Rendering/MaterialSystem.h"
#include "Engine/Rendering/ModelRenderSetup.h"
#include "Assets/ModelAsset.h"
#include "Engine/Rendering/PipelineVariantCache.h"
#include "Engine/Rendering/RenderServices.h"
#include "Engine/Rendering/ViewRegistry.h"
#include "Logger/Logger.h"

#include <algorithm>

namespace GameEngine::Engine::Renderer
{
std::vector<SceneColorDrawKey> EnumerateSceneColorDrawKeys(const Material& material,
                                                           Rendering::VertexAttributeFlags boundVertexFlags,
                                                           uint32_t lodCount,
                                                           Rendering::MaterialKeyword worldPassKeywords,
                                                           ReliefDepthSource relief)
{
    const Rendering::MaterialKeyword head = WorldEntityColorKeywords(
        worldPassKeywords, material.GetVariantKey().materialKeywords, material.GetAlphaMode(), relief);
    std::vector<SceneColorDrawKey> keys{{boundVertexFlags, head}};
    if (lodCount > 1)
        keys.push_back({boundVertexFlags, head | Rendering::MaterialKeyword::LodCrossfade});
    return keys;
}

namespace
{

// The camera prepass heads `material` draws `entry` with when they are its own rather than the shared
// depth pipeline's (an alpha-tested or vertex-modified material, or one that writes relief depth), and
// its crossfading tail's (every material's), chosen as the depth recorder chooses them (ChooseDepthHeadPipeline,
// DepthHeadVertexFlags): requested, and true once each can draw in a prepass of `prepassFormats`. A view
// whose prepass has not drawn yet (no depth format) and a material that draws no prepass have none.
bool WarmPrepassHeads(const Material& material, const Rendering::MeshGPUEntry& entry,
                      const Rendering::MeshGPUEntryBindings& bindings, Rendering::VertexAttributeFlags colorFlags,
                      Rendering::MaterialKeyword worldPassKeywords, const Rendering::PipelineFormatKey& prepassFormats,
                      RenderServices& renderServices)
{
    using Rendering::MaterialKeyword;
    using Rendering::VertexAttributeFlags;
    if (prepassFormats.DepthFormat == Rendering::TextureFormat{})
        return true;
    constexpr DepthPassType pass = DepthPassType::Prepass;
    const MaterialAlphaMode alphaMode = material.GetAlphaMode();
    const MaterialKeyword materialKeywords = material.GetVariantKey().materialKeywords;
    if (FilterDepthPassMaterial(pass, alphaMode, Rendering::HasKeyword(materialKeywords, MaterialKeyword::Transmission)) !=
        DepthPassMaterialFilter::Draws)
        return true;
    const VertexAttributeFlags depthFlags = EffectiveVertexFlagsForDepthPass(entry, bindings);
    const bool skinned8 = Rendering::HasFlag(depthFlags, VertexAttributeFlags::HasJoints1) ||
                          Rendering::HasFlag(depthFlags, VertexAttributeFlags::HasWeights1);
    const bool sharedDepthOffered = !Rendering::IsCompatShaderProfile() && PrepassSharedDepthEnabled() && !skinned8;
    const bool vertexModified = Rendering::HasKeyword(materialKeywords, MaterialKeyword::HasVertexMod) ||
                                Rendering::HasKeyword(materialKeywords, MaterialKeyword::HasVertexOutputMod);
    const DepthSegmentPipelineChoice head =
        ChooseDepthHeadPipeline(DepthPassKeywords(worldPassKeywords), pass, alphaMode == MaterialAlphaMode::Mask,
                                vertexModified, sharedDepthOffered, WritesReliefDepth(materialKeywords));
    const bool drawsTails = DepthPassDrawsCrossfadeTails(pass);
    if (head.UseSharedDepth && !drawsTails)
        return true;
    const VertexAttributeFlags drawn = DepthHeadVertexFlags(depthFlags, colorFlags, vertexModified,
                                                            DepthPassReadsVertexColor(pass, alphaMode), head.Keywords);
    PipelineVariantCache& variants = renderServices.Materials().Variants();
    bool warm = true;
    const auto request = [&](MaterialKeyword keywords) {
        const PipelineVariantCache::VariantServeUnit* unit = variants.FindOrRequestPrepassVariant(
            material, drawn, entry.topology, keywords, renderServices.GetFrontFace());
        warm = unit && variants.EnsureConcreteWarm(material, unit->PipelineId, prepassFormats) && warm;
    };
    // A head on the shared depth pipeline has no variant of its own; its crossfading tail does (it dithers).
    if (!head.UseSharedDepth)
        request(head.Keywords);
    if (drawsTails)
        request(ChooseDepthSegmentPipeline(head.Keywords, head.UseSharedDepth, head.ComposesFragment, true).Keywords);
    return warm;
}

} // namespace

std::vector<ModelDraw> NoteModelDraws(SceneDrawWarm& warm, const ModelRenderResources& resources, bool watch)
{
    std::vector<ModelDraw> draws;
    if (!resources.modelAsset)
        return draws;
    const uint32 meshCount = static_cast<uint32>(resources.meshHandles.size());
    for (uint32 submesh = 0; submesh < meshCount && submesh < resources.modelAsset->GetMeshCount(); ++submesh)
    {
        const uint32 materialIndex = resources.modelAsset->GetMesh(submesh).MaterialIndex;
        if (resources.materials && materialIndex < resources.materials->size())
        {
            const ModelDraw draw{resources.meshHandles[submesh], (*resources.materials)[materialIndex].derivedGuid};
            if (watch)
                warm.Watch(draw.Mesh, draw.Material);
            else
                warm.Note(draw.Mesh, draw.Material);
            draws.push_back(draw);
        }
    }
    return draws;
}

bool SceneDrawWarm::IsWarm(Rendering::MeshGPUHandle mesh, const GUID& materialGuid, RenderServices& renderServices) const
{
    if (m_Noted.contains({static_cast<uint64_t>(mesh), materialGuid}))
        return false; // its colour variants are not requested yet
    const Material* material = renderServices.Materials().Registry().Find(materialGuid);
    return !material || !renderServices.Materials().Variants().HasPipelineBuildsInFlight(*material);
}

bool SceneDrawWarm::HasWorldView(RenderServices& renderServices)
{
    for (const Rendering::ViewDesc& view : renderServices.Views().GetViews())
        if (renderServices.Views().GetViewDeclaredWorldPassKeywords(view.id) &&
            renderServices.Views().GetViewWorldColorFormatKey(view.id).ColorCount != 0)
            return true;
    return false;
}

size_t SceneDrawWarm::NotedDrawHash::operator()(const std::pair<uint64_t, GUID>& draw) const noexcept
{
    const size_t h = std::hash<uint64_t>{}(draw.first);
    return h ^ (std::hash<GUID>{}(draw.second) + 0x9e3779b9 + (h << 6) + (h >> 2));
}

void SceneDrawWarm::Note(Rendering::MeshGPUHandle mesh, const GUID& materialGuid)
{
    Add(mesh, materialGuid, /*watched=*/false);
}

void SceneDrawWarm::Watch(Rendering::MeshGPUHandle mesh, const GUID& materialGuid)
{
    Add(mesh, materialGuid, /*watched=*/true);
}

void SceneDrawWarm::Add(Rendering::MeshGPUHandle mesh, const GUID& materialGuid, bool watched)
{
    if (!mesh.IsValid() || materialGuid.IsNull())
        return;
    if (!m_Noted.insert({static_cast<uint64_t>(mesh), materialGuid}).second)
    {
        // Noted already: a watch keeps the waiting draw until it is warm.
        if (watched)
            for (NotedDraw& draw : m_Pending)
                if (draw.Mesh == mesh && draw.Material == materialGuid)
                    draw.Watched = true;
        return;
    }
    m_Pending.push_back({mesh, materialGuid, watched});
    if (m_EpisodeOpen)
        return;
    m_EpisodeOpen = true;
    m_EpisodeStart = std::chrono::steady_clock::now();
    m_EpisodeFrames = 0;
    m_EpisodeDraws = 0;
}

size_t SceneDrawWarm::Step(RenderServices& renderServices)
{
    if (!m_EpisodeOpen)
        return 0;
    ++m_EpisodeFrames;
    if (m_Pending.empty())
    {
        SettleEpisode(renderServices);
        return 0;
    }
    // A view that has declared no world pass has neither keywords nor formats to warm for yet.
    std::vector<WorldView> views;
    for (const Rendering::ViewDesc& view : renderServices.Views().GetViews())
    {
        const std::optional<Rendering::MaterialKeyword> keywords =
            renderServices.Views().GetViewDeclaredWorldPassKeywords(view.id);
        const Rendering::PipelineFormatKey formats = renderServices.Views().GetViewWorldColorFormatKey(view.id);
        if (keywords && formats.ColorCount != 0)
            views.push_back({*keywords, renderServices.Views().GetViewWorldReliefDepthSource(view.id), formats,
                             renderServices.Views().GetViewPrepassFormatKey(view.id)});
    }
    if (views.empty())
        return 0;

    size_t requested = 0;
    std::erase_if(m_Pending, [&](const NotedDraw& draw) {
        const DrawWarmth warmth = WarmDraw(draw, renderServices, views);
        if (!warmth.Requested || (draw.Watched && !warmth.Warm))
            return false;
        m_Noted.erase({static_cast<uint64_t>(draw.Mesh), draw.Material});
        if (renderServices.GetMeshGPURegistry().Find(draw.Mesh))
        {
            ++requested;
            m_Awaiting.Insert(draw.Material);
        }
        return true;
    });
    m_EpisodeDraws += static_cast<uint32_t>(requested);
    SettleEpisode(renderServices);
    return requested;
}

void SceneDrawWarm::SettleEpisode(RenderServices& renderServices)
{
    const MaterialSystem& materials = renderServices.Materials();
    std::vector<GUID> built;
    for (const GUID& guid : m_Awaiting)
    {
        const Material* material = materials.Registry().Find(guid);
        if (!material || !materials.Variants().HasPipelineBuildsInFlight(*material))
            built.push_back(guid);
    }
    for (const GUID& guid : built)
        m_Awaiting.Erase(guid);
    if (!m_Pending.empty() || !m_Awaiting.Empty())
        return;
    m_EpisodeOpen = false;
    // An episode that settles in the frame that requested it waited for nothing (a warm draw noted
    // again, a unit spawned with a warm material): no line.
    if (m_EpisodeFrames <= 1)
        return;
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_EpisodeStart).count();
    Logger::Log::Info("Scene draw warm: the color pipelines of {} draw(s) are ready {:.0f} ms after the first "
                      "draw was noted, over {} frame(s)",
                      m_EpisodeDraws, ms, m_EpisodeFrames);
}

SceneDrawWarm::DrawWarmth SceneDrawWarm::WarmDraw(const NotedDraw& draw, RenderServices& renderServices,
                                                 const std::vector<WorldView>& views)
{
    const Rendering::MeshGPURegistry& meshes = renderServices.GetMeshGPURegistry();
    const Rendering::MeshGPUEntry* entry = meshes.Find(draw.Mesh);
    if (!entry)
        return {true, true}; // unregistered since it was noted: nothing to warm
    const Material* material = renderServices.Materials().Registry().Find(draw.Material);
    if (!material || !material->GetGraphicsPipelineId().IsValid())
        return {};
    Rendering::MeshGPUEntryBindings bindings{};
    if (!meshes.TryGetDrawableBindings(*entry, bindings))
        return {};
    const Rendering::VertexAttributeFlags bound = BoundStreamVertexFlags(*entry, bindings, material->IgnoresVertexColor());
    PipelineVariantCache& variants = renderServices.Materials().Variants();
    // A new instance's LOD selection can draw a crossfading tail from its first frames, whatever
    // chain the mesh showed when it was noted: a watched draw warms the tail's variant too.
    const uint32_t lodCount = draw.Watched ? std::max<uint32_t>(entry->lodCount, 2u) : entry->lodCount;
    bool warm = true;
    for (const WorldView& view : views)
        for (const SceneColorDrawKey& key :
             EnumerateSceneColorDrawKeys(*material, bound, lodCount, view.Keywords, view.Relief))
            warm = variants.WarmColorVariant(*material, key.VertexFlags, entry->topology, key.PassKeywords,
                                             renderServices.GetFrontFace(), view.Formats) && warm;
    // An instance's first frames draw its camera prepass too: a material whose prepass heads are its own
    // (an alpha-tested one) would leave its meshes out of the prepass, and so out of the frame, until
    // they built.
    if (draw.Watched)
        for (const WorldView& view : views)
            warm = WarmPrepassHeads(*material, *entry, bindings, bound, view.Keywords, view.PrepassFormats,
                                    renderServices) && warm;
    return {true, warm};
}

} // namespace GameEngine::Engine::Renderer
