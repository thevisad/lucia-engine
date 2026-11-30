#pragma once

#include "AssetCore/GUID.h"
#include "Engine/Rendering/ParallaxReliefDepth.h"
#include "Engine/Rendering/MeshGPURegistry.h"
#include "Rendering/Core/Pipeline/PipelineIdentifiers.h"
#include "Rendering/Materials/Shader/ShaderVariantKey.h"
#include "Types/FlatSet.h"
#include "Types/Types.h"

#include <chrono>
#include <cstdint>
#include <utility>
#include <vector>

namespace GameEngine::Engine::Renderer
{
class Material;
class RenderServices;

/// One colour variant a world pass draws a scene mesh with: the layout the mesh binds and the
/// keywords of the draw (WorldEntityColorKeywords, plus LodCrossfade for the tail of a mesh with
/// an LOD chain).
struct SceneColorDrawKey
{
    Rendering::VertexAttributeFlags VertexFlags = Rendering::VertexAttributeFlags::None;
    Rendering::MaterialKeyword PassKeywords = Rendering::MaterialKeyword::None;

    bool operator==(const SceneColorDrawKey&) const = default;
};

/// The colour variants a world pass whose keywords are `worldPassKeywords` and whose relief depth
/// comes from `relief` draws `material` with on a mesh that binds `boundVertexFlags` and carries
/// `lodCount` levels: the head draw, and the crossfading tail when the mesh has more than one level
/// (the pass adds LodCrossfade per tail segment). The same keys the world pass's entity draws look
/// their variants up by.
std::vector<SceneColorDrawKey> EnumerateSceneColorDrawKeys(const Material& material,
                                                           Rendering::VertexAttributeFlags boundVertexFlags,
                                                           uint32_t lodCount,
                                                           Rendering::MaterialKeyword worldPassKeywords,
                                                           ReliefDepthSource relief);

class SceneDrawWarm;
struct ModelRenderResources;

/// One draw of a model: a submesh's GPU mesh and the material the model draws it with.
struct ModelDraw
{
    Rendering::MeshGPUHandle Mesh{};
    GUID Material;
};

/// Notes each submesh of a registered model with the material the model draws it with, the pairs
/// its entities draw unless they author their own material, and returns those pairs. With `watch`
/// the draws are watched (SceneDrawWarm::Watch) rather than noted.
std::vector<ModelDraw> NoteModelDraws(SceneDrawWarm& warm, const ModelRenderResources& resources, bool watch = false);

/// The scene warm, one per material system (MaterialSystem::SceneWarm): every scene resolve (the
/// runtime's and the editor's scene-open build) notes each (mesh, material) its entities draw as the
/// models land, and each frame begin steps it. A step requests, for each noted draw whose material
/// has published its base pipeline, the colour variants every world view draws it with
/// (EnumerateSceneColorDrawKeys): the variant compiles on the compile workers and the device then
/// builds its pipeline for the view's world-pass formats on a worker
/// (PipelineVariantCache::WarmColorVariant). No frame waits on it. A view's keywords and formats are
/// known once it has declared a world pass, so a draw noted before the first frame is requested at
/// the next frame begin. The camera prepass and the shadow passes are not warmed here: their opaque
/// draws share one depth pipeline per layout, and a material that needs its own resolves it at its
/// first draw. A warm episode runs from the first draw noted while the warm is idle until every
/// requested draw's material has no pipeline build in flight. The end of an episode that waited at
/// least one frame logs one line ("Scene draw warm: ... ready"), the time from that frame to the first
/// frame that draws every noted mesh in colour.
class SceneDrawWarm
{
public:
    /// Notes that `mesh` draws with the material `materialGuid` in the scene. A pair noted again
    /// while it waits is requested once; noted again after its request (a scene opened again), it
    /// is requested again, which finds its variant cached.
    void Note(Rendering::MeshGPUHandle mesh, const GUID& materialGuid);
    /// Notes the draw as Note does, and keeps it until it is warm rather than until it is requested:
    /// each step requests its colour variants again from the mesh as it is then (an LOD chain that
    /// lands later adds the crossfading tail's variant), until every one of them can draw.
    /// Models.Instantiate waits on draws noted this way (IsWarm) before a model's first instance.
    void Watch(Rendering::MeshGPUHandle mesh, const GUID& materialGuid);

    /// Requests the colour variants of every noted draw whose material is registered with a
    /// published base pipeline, for every view that has declared a world pass, and forgets those
    /// draws and the draws whose mesh is no longer registered. Returns how many draws it requested.
    /// Serial frame-begin thread.
    size_t Step(RenderServices& renderServices);

    /// Noted draws not requested yet.
    size_t PendingCount() const { return m_Pending.size(); }
    /// Whether the draw of `mesh` with the material `materialGuid` is warm: its colour variants have
    /// been requested (it is no longer waiting here) and no pipeline of its material is still
    /// building. A material that is not registered has nothing to build. Models.Instantiate asks
    /// this of each draw of a model before it creates the model's first instance.
    bool IsWarm(Rendering::MeshGPUHandle mesh, const GUID& materialGuid, RenderServices& renderServices) const;
    /// Whether any view has declared a world pass, the only pass the warm builds for. A host whose
    /// render graph has none has nothing to warm.
    static bool HasWorldView(RenderServices& renderServices);

private:
    struct NotedDraw
    {
        Rendering::MeshGPUHandle Mesh{};
        GUID Material;
        bool Watched = false; // kept until warm, not until requested (Watch)
    };
    // What a step did with a draw: whether its colour variants were requested (or its mesh is gone),
    // and whether every one of them can already draw.
    struct DrawWarmth
    {
        bool Requested = false;
        bool Warm = false;
    };
    // What a view's last world pass declared: the keywords, the relief depth source and the formats.
    struct WorldView
    {
        Rendering::MaterialKeyword Keywords = Rendering::MaterialKeyword::None;
        ReliefDepthSource Relief = ReliefDepthSource::NoPrepass;
        Rendering::PipelineFormatKey Formats{};
        // The view's camera prepass formats (no depth format before its first prepass).
        Rendering::PipelineFormatKey PrepassFormats{};
    };

    // Requests `draw`'s colour variants for every one of `views`. Requested when the variants were
    // requested or its mesh is no longer registered; not (to ask again next step) while its mesh is
    // not drawable yet or its material is unregistered or still building its base pipeline, whose
    // state its variants copy. Warm when every one of them can draw, or its mesh is gone.
    static DrawWarmth WarmDraw(const NotedDraw& draw, RenderServices& renderServices, const std::vector<WorldView>& views);
    void Add(Rendering::MeshGPUHandle mesh, const GUID& materialGuid, bool watched);
    struct NotedDrawHash
    {
        size_t operator()(const std::pair<uint64_t, GUID>& draw) const noexcept;
    };

    // Forgets the materials whose pipelines are built, and ends the episode once nothing is noted or
    // awaited, logging it when it waited at least one frame.
    void SettleEpisode(RenderServices& renderServices);

    std::vector<NotedDraw> m_Pending;
    // Materials of requested draws whose pipelines still build (PipelineVariantCache::HasPipelineBuildsInFlight).
    FlatSet<GUID> m_Awaiting;
    std::chrono::steady_clock::time_point m_EpisodeStart{};
    uint32_t m_EpisodeFrames = 0;
    uint32_t m_EpisodeDraws = 0;
    bool m_EpisodeOpen = false;
    // The pairs in m_Pending, so a pair noted again while it waits is not queued twice.
    FastHashSet<std::pair<uint64_t, GUID>, NotedDrawHash> m_Noted;
};
} // namespace GameEngine::Engine::Renderer
