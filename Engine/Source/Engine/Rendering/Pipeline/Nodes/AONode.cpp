#include "Engine/Rendering/Pipeline/Nodes/AONode.h"

#include "Engine/Rendering/AmbientOcclusion/CortaoTables.h"
#include "Engine/Rendering/Pipeline/Nodes/PipelineNodeUtils.h"
#include "Engine/Rendering/Pipeline/RenderPipeline.h"
#include "Engine/Rendering/PostProcessSettings.h"
#include "Engine/Rendering/RenderServices.h"
#include "Logger/Logger.h"
#include "Rendering/Core/NamedDescriptorWriter.h"
#include "Rendering/Core/NamedPushConstantWriter.h"
#include "Rendering/Core/Pipeline/PipelineTypes.h"
#include "Rendering/Materials/MaterialHelper.h"
#include "Rendering/ShaderCache/ShaderPackageIO.h"
#include "Rendering/Utils/TextureUploadHelpers.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string>

namespace GameEngine::Engine::Renderer::Pipeline::Nodes
{
using namespace ::GameEngine::Rendering;

namespace
{
enum class Access
{
    Sampled,
    StorageRead,
    StorageWrite
};
struct Binding
{
    const char* Name;
    RenderGraph::RGTexture Texture;
    Access Usage;
    uint32_t Mip = ~0u;
    bool Border = false;
};
// The CORTAO prepass binds the most: depth, guide and eight mips.
constexpr size_t kMaxBindings = 10;
constexpr uint32_t kCortaoMaxMips = 8;
// Threads for each axis of a workgroup, and pixels for each axis of a filter thread.
constexpr uint32_t kGtaoGroup = 8;
constexpr uint32_t kCortaoMainGroup = 16;
constexpr uint32_t kCortaoFilterGroup = 16;
struct PassBindings
{
    std::array<Binding, kMaxBindings> Items{};
    size_t Count = 0;
    PassBindings(std::initializer_list<Binding> bindings)
    {
        assert(bindings.size() <= Items.size());
        for (const auto& binding : bindings)
            Items.at(Count++) = binding;
    }
};
// GtaoQualitySettings::MaxDepthMip caps the chain, so mip pass names are literals.
constexpr const char* kDepthMipPassNames[] = {"GTAODepthMip1", "GTAODepthMip2", "GTAODepthMip3",
                                             "GTAODepthMip4", "GTAODepthMip5"};
constexpr char kPoolPrefix[] = "Pipeline.GTAO.View";

bool CameraContinuous(const CameraData& previous, const CameraData& current, float radius)
{
    const Mathematics::Vector3 delta(current.cameraPos.x - previous.cameraPos.x,
                                     current.cameraPos.y - previous.cameraPos.y,
                                     current.cameraPos.z - previous.cameraPos.z);
    const float distanceSquared = delta.LengthSquared();
    const float maxTranslation = std::max(2.0f * radius, 1.0f);
    if (distanceSquared > maxTranslation * maxTranslation)
        return false;
    // Projection changes invalidate depth interpretation. Stored cameras are
    // unjittered, so the usual TAA sample sequence does not trigger this gate.
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
            if (std::abs(previous.proj[column][row] - current.proj[column][row]) > 1e-5f)
                return false;
    float rotationTrace = 0.0f;
    for (int column = 0; column < 3; ++column)
        for (int row = 0; row < 3; ++row)
            rotationTrace += previous.view[column][row] * current.view[column][row];
    return (rotationTrace - 1.0f) * 0.5f > 0.9f;
}
} // namespace

bool AONode::Initialize(std::string nodeId, std::string nodeJson, std::string* outError)
{
    m_Id = std::move(nodeId);
    try
    {
        const auto j = nlohmann::json::parse(nodeJson);
        m_OutputKey = j.value("output", std::string(Names::View::GTAO));
        m_Temporal = j.value("temporal", true);
        if (!ParseAmbientOcclusionMethod(j.value("method", std::string("gtao")), m_Method))
        {
            if (outError)
                *outError = "AmbientOcclusion method must be gtao or cortao";
            return false;
        }
        // For the benchmark only: GTAO's tap count and slice directions (0 = the preset's).
        m_SweepSteps = j.value("steps", kGtaoSweepSteps);
        m_SweepDirections = j.value("directions", 0u);
        m_Cortao.Samples = j.value("samples", m_Cortao.Samples);
        m_Cortao.BentNormals = j.value("bentNormals", m_Cortao.BentNormals);
        m_Cortao.ScreenRadius = j.value("screenRadius", m_Cortao.ScreenRadius);
        if (std::find(kCortaoSampleCounts.begin(), kCortaoSampleCounts.end(), m_Cortao.Samples) ==
                kCortaoSampleCounts.end() ||
            !ParseCortaoFilter(j.value("filter", std::string("large")), m_Cortao.Filter))
        {
            if (outError)
                *outError = "CORTAO samples must be 4, 6, 8, 12, 16, 24 or 32 and filter none, small, large or engine";
            return false;
        }
        if (!ParseGtaoQuality(j.value("quality", std::string("medium")), m_Quality))
        {
            if (outError)
                *outError = "GTAO quality must be medium, high or ultra";
            return false;
        }
    }
    catch (const std::exception& e)
    {
        if (outError)
            *outError = std::string("Invalid GTAO settings: ") + e.what();
        return false;
    }
    return true;
}

AONode::~AONode()
{
    if (!m_Device)
        return;
    if (m_OccluderTable.IsValid())
        m_Device->DestroyTexture(m_OccluderTable);
    if (m_BentNormalTable.IsValid())
        m_Device->DestroyBuffer(m_BentNormalTable);
}

bool AONode::UsesStage(Stage stage) const
{
    const bool cortao = m_Method == AmbientOcclusionMethod::Cortao;
    switch (stage)
    {
    case Prepare:
    case DepthMip:
    case Sweep:
        return !cortao;
    case Blur:
        return !cortao || m_Cortao.Filter == CortaoFilter::Engine;
    case Upsample:
        return !cortao && GetGtaoQualitySettings(m_Quality).ResolutionDivisor != 1;
    case Temporal:
        return m_Temporal;
    case CortaoPrepassPerspective:
    case CortaoPrepassOrthographic:
    case CortaoMainPerspective:
    case CortaoMainOrthographic:
        return cortao;
    case CortaoSpatialFilter:
        return cortao && (m_Cortao.Filter == CortaoFilter::Small || m_Cortao.Filter == CortaoFilter::Large);
    case StageCount:
        break;
    }
    return false;
}

std::string AONode::ShaderPath(Stage stage) const
{
    const char* normal = m_Cortao.BentNormals ? "bent" : "flat";
    auto main = [&](const char* projection)
    {
        // Only the temporal pass reads the raw result beside CORTAO's own filter.
        const char* output = !UsesStage(CortaoSpatialFilter) ? "raw" : m_Temporal ? "both"
                                                                                  : "packed";
        return "Shaders/cortao_main_" + std::to_string(m_Cortao.Samples) + "_" + projection + "_" + normal + "_" +
               output + ".shaderpkg";
    };
    switch (stage)
    {
    case Prepare:
        return "Shaders/gtao_prepare.shaderpkg";
    case DepthMip:
        return "Shaders/gtao_depth_mip.shaderpkg";
    case Sweep:
        return "Shaders/gtao.shaderpkg";
    case Blur:
        return "Shaders/gtao_blur.shaderpkg";
    case Upsample:
        return "Shaders/gtao_upsample.shaderpkg";
    case Temporal:
        return "Shaders/gtao_temporal.shaderpkg";
    case CortaoPrepassPerspective:
        return "Shaders/cortao_prepass_perspective.shaderpkg";
    case CortaoPrepassOrthographic:
        return "Shaders/cortao_prepass_orthographic.shaderpkg";
    case CortaoMainPerspective:
        return main("perspective");
    case CortaoMainOrthographic:
        return main("orthographic");
    case CortaoSpatialFilter:
        return std::string("Shaders/cortao_filter_") + normal +
               (m_Cortao.Filter == CortaoFilter::Large ? "_large" : "_small") + ".shaderpkg";
    case StageCount:
        break;
    }
    return {};
}

void AONode::Declare(RenderPipelineInstance& instance, const PipelineDeclareContext&)
{
    if (auto* dev = instance.GetRenderServices().GetDevice())
        LoadShaders(dev);
}

AONode::ViewState& AONode::ViewStateFor(uint32_t viewId)
{
    auto [it, inserted] = m_Views.try_emplace(viewId);
    if (inserted)
    {
        const std::string base = kPoolPrefix + std::to_string(viewId);
        it->second.OutputPool = base;
        it->second.DepthMipsPool = base + ".DepthMips";
        it->second.HistoryPool = {base + ".History0", base + ".History1"};
        it->second.SurfacePool = {base + ".Surface0", base + ".Surface1"};
    }
    return it->second;
}

void AONode::DeclareForView(ViewDeclare& d)
{
    auto quality = GetGtaoQualitySettings(m_Quality);
    const bool cortao = m_Method == AmbientOcclusionMethod::Cortao;
    if (cortao)
        quality.ResolutionDivisor = 1;
    if (!m_Sampler.IsValid())
        return;
    for (size_t i = 0; i < StageCount; ++i)
    {
        if (UsesStage(static_cast<Stage>(i)) && !m_Shaders[i].Pipeline.IsValid())
            return;
    }
    if (cortao && (!m_BorderSampler.IsValid() || !m_OccluderTable.IsValid() || !m_BentNormalTable.IsValid()))
        return;
    const auto settings = d.Services.GetEffectivePostProcessSettings(d.View.id, d.View.worldId);
    const uint32_t viewId = static_cast<uint32_t>(d.View.id);
    ViewState& view = ViewStateFor(viewId);
    if (!settings.IsAOActive())
    {
        view.Committed = {};
        return;
    }
    // The occluders' depth: grass heads neither occlude GTAO nor receive it (DepthResolveNode).
    const auto depth = d.ViewOccluderDepthResolved;
    if (!depth.IsValid())
        return;
    const auto& dd = d.Frame.Graph().ResourceDesc(depth.Id);
    const uint32_t w = dd.Width;
    const uint32_t h = dd.Height;
    if (w == 0 || h == 0)
        return;
    const auto viewParams = d.ResolveBuffer(Names::Res::ViewParams);
    if (!viewParams.IsValid())
        return;
    // Subrect depth has a different UV-to-projection mapping.
    if (d.Services.Views().GetViewLetterbox(d.View.id).active)
        return;

    const uint32_t aoW = (w + quality.ResolutionDivisor - 1) / quality.ResolutionDivisor;
    const uint32_t aoH = (h + quality.ResolutionDivisor - 1) / quality.ResolutionDivisor;
    uint32_t levels = 1;
    const uint32_t lastMip = cortao ? kCortaoMaxMips - 1 : quality.MaxDepthMip;
    for (uint32_t extent = std::max(w, h); extent > 1 && levels <= lastMip; extent >>= 1)
        ++levels;
    auto desc = [](uint32_t width, uint32_t height, TextureFormat format)
    {
        TextureDesc result{};
        result.width = width;
        result.height = height;
        result.depth = result.mipLevels = result.arrayLayers = result.sampleCount = 1;
        result.format = static_cast<uint32_t>(format);
        result.usage = static_cast<uint32_t>(TextureUsage::UnorderedAccess | TextureUsage::ShaderResource);
        return result;
    };
    auto mipDesc = desc(w, h, TextureFormat::R32_FLOAT);
    mipDesc.mipLevels = levels;
    // Pooled ownership also provides stable per-mip storage views.
    const auto depthMips = d.Frame.ImportPersistentTexture(view.DepthMipsPool.c_str(), mipDesc);
    const auto guide = d.Frame.CreateTexture("GTAO.Guide", desc(aoW, aoH, TextureFormat::R32G32_FLOAT));
    const auto aoDesc = desc(aoW, aoH, TextureFormat::R16G16B16A16_FLOAT);
    const auto fullDesc = desc(w, h, TextureFormat::R16G16B16A16_FLOAT);
    const bool ownFilter = UsesStage(CortaoSpatialFilter);
    const bool spatiallyFiltered = !cortao || m_Cortao.Filter != CortaoFilter::None;
    const bool writesRaw = !cortao || !ownFilter || m_Temporal;
    const auto packedAO = ownFilter ? d.Frame.CreateTexture("CORTAO.Packed", desc(aoW, aoH, TextureFormat::R32_UINT))
                                    : RenderGraph::RGTexture{};
    // Half-res AO keeps its temporal history half-res too; only the final
    // upsample allocates a full-res output. Full-res temporal publishes history.
    const bool needsSpatialOutput = quality.ResolutionDivisor == 2 || !m_Temporal;
    const auto spatial = needsSpatialOutput ? d.Frame.ImportPersistentTexture(view.OutputPool.c_str(), fullDesc)
                                            : RenderGraph::RGTexture{};
    // Without a spatial filter the raw result is the denoised one.
    const auto rawAO = !writesRaw ? RenderGraph::RGTexture{}
                       : !spatiallyFiltered && !m_Temporal ? spatial
                                                   : d.Frame.CreateTexture("GTAO.Raw", aoDesc);
    const auto denoised = !spatiallyFiltered ? rawAO
                          : m_Temporal || quality.ResolutionDivisor == 2 ? d.Frame.CreateTexture("GTAO.Denoised", aoDesc)
                                                                         : spatial;
    if (!depthMips.IsValid() || !guide.IsValid() || (writesRaw && !rawAO.IsValid()) || !denoised.IsValid() ||
        (ownFilter && !packedAO.IsValid()) || (needsSpatialOutput && !spatial.IsValid()))
        return;

    const uint64_t frame = d.Frame.FrameIndex();
    RenderGraph::RGTexture historyRead{}, historyWrite{}, surfaceRead{}, surfaceWrite{};
    bool historyValid = false;
    if (m_Temporal)
    {
        const auto* currentCamera = d.Services.Views().FindCameraData(d.View.cameraId);
        if (!currentCamera)
            return;
        const GtaoHistoryKey historyKey{w, h, static_cast<uint32_t>(d.View.cameraId), m_Quality,
                                        settings.AORadius, settings.AOThickness, settings.AOIntensity, d.View.worldId};
        const uint32_t parity = view.Committed.Parity ^ 1u;
        bool freshAO = false;
        bool freshSurface = false;
        historyWrite = d.Frame.ImportPersistentTexture(view.HistoryPool[parity].c_str(), aoDesc);
        historyRead = d.Frame.ImportPersistentTexture(view.HistoryPool[parity ^ 1u].c_str(), aoDesc, &freshAO);
        const auto surfaceDesc = desc(aoW, aoH, TextureFormat::R32G32_FLOAT);
        surfaceWrite = d.Frame.ImportPersistentTexture(view.SurfacePool[parity].c_str(), surfaceDesc);
        surfaceRead = d.Frame.ImportPersistentTexture(view.SurfacePool[parity ^ 1u].c_str(), surfaceDesc, &freshSurface);
        if (!historyRead.IsValid() || !historyWrite.IsValid() || !surfaceRead.IsValid() || !surfaceWrite.IsValid())
            return;
        historyValid = CanReuseGtaoHistory(view.Committed.WrittenFrame, frame, view.Committed.Key, historyKey,
                                           freshAO || freshSurface,
                                           CameraContinuous(view.Committed.Camera, *currentCamera, settings.AORadius));
        view.Pending = {frame, parity, historyKey, *currentCamera};
    }
    else
        view.Committed = {};

    view.ChainValid = true;
    auto addPass = [&](Stage stage, const char* name, PassBindings bindings, uint32_t width, uint32_t height,
                       bool commitsHistory = false, uint32_t group = kGtaoGroup)
    {
        d.Frame.AddComputePass(d.PassName(name).c_str(), PassPhase::kDefault, [&](RenderGraph::RGPassBuilder& p)
                               {
                p.UsePipeline(m_Shaders[stage].Pipeline);
                for (size_t i = 0; i < bindings.Count; ++i)
                {
                    const auto& b = bindings.Items[i];
                    RenderGraph::RGRange range{};
                    if (b.Mip != ~0u) { range.BaseMip = b.Mip; range.MipCount = 1; }
                    if (b.Usage == Access::StorageWrite) p.Write(b.Texture, RenderGraph::RGTextureWrite::Storage, range);
                    else p.Read(b.Texture, b.Usage == Access::Sampled ? RenderGraph::RGTextureRead::Sampled : RenderGraph::RGTextureRead::Storage, range);
                } }, [this, stage, bindings, viewParams, width, height, quality, settings, frame, historyValid, commitsHistory, viewId, group, levels](RenderGraph::RGContext& ctx)
                               {
                ViewState& view = ViewStateFor(viewId);
                if (!view.ChainValid) return;
                // Set true again only after a complete dispatch was submitted.
                view.ChainValid = false;
                auto* dev = ctx.GetDevice();
                auto* cl = ctx.Cmd;
                if (!dev || !cl) return;
                const auto& shader = m_Shaders[stage];
                auto pipe = ctx.GetOrCreatePipelineVariant(shader.Pipeline);
                if (!pipe.IsValid() || !shader.Meta) return;
                DescriptorSetDesc setDesc{};
                setDesc.layout = shader.Layout;
                setDesc.transient = true;
                setDesc.debugName = "GTAO.Set0";
                auto ds = dev->CreateDescriptorSet(setDesc);
                if (!ds.IsValid()) return;
                NamedDescriptorWriter wd(dev, ds, *shader.Meta, 0);
                if (wd.Has("ViewParams")) wd.AddUniformBuffer("ViewParams", viewParams.Buffer, viewParams.Offset, viewParams.Size);
                if (wd.Has("uOccluderTable")) wd.AddCombinedImageSampler("uOccluderTable", m_OccluderTable, m_Sampler);
                if (wd.Has("BentNormalTable")) wd.AddStorageBuffer("BentNormalTable", m_BentNormalTable, 0, m_BentNormalTableBytes);
                for (size_t i = 0; i < bindings.Count; ++i)
                {
                    const auto& b = bindings.Items[i];
                    if (b.Usage == Access::Sampled)
                    {
                        const auto texture = ctx.GetTexture(b.Texture);
                        if (!texture.IsValid()) return;
                        wd.AddCombinedImageSampler(b.Name, texture, b.Border ? m_BorderSampler : m_Sampler);
                    }
                    else
                    {
                        uint32_t slot = 0;
                        DescriptorType type{};
                        if (!Rendering::TryGetSet0BindingByName(*shader.Meta, b.Name, slot, type)) return;
                        if (b.Mip != ~0u)
                        {
                            const auto mipView = ctx.GetOrCreatePooledMipView(b.Texture, b.Mip);
                            if (!mipView.IsValid()) return;
                            dev->UpdateStorageImageBinding(ds, slot, mipView);
                        }
                        else
                        {
                            const auto texture = ctx.GetTexture(b.Texture);
                            if (!texture.IsValid()) return;
                            dev->UpdateStorageImageBinding(ds, slot, texture);
                        }
                    }
                }
                wd.Flush();
                cl->SetPipeline(pipe);
                if (!shader.Meta->PushConstants.empty())
                {
                    NamedPushConstantWriter pcw(*shader.Meta, shader.Meta->PushConstants[0].Name);
                    if (!pcw.IsValid()) return;
                    for (const auto& member : shader.Meta->PushConstants[0].Block.Members)
                    {
                        if (member.Name == "directions") pcw.Add(member.Name, m_SweepDirections != 0 ? m_SweepDirections : quality.Directions);
                        else if (member.Name == "steps") pcw.Add(member.Name, m_SweepSteps);
                        else if (member.Name == "noiseFrame") pcw.Add(member.Name, m_Temporal ? static_cast<uint32_t>(frame & 7u) : 0u);
                        else if (member.Name == "historyValid") pcw.Add(member.Name, historyValid ? 1u : 0u);
                        else if (member.Name == "frameIndex") pcw.Add(member.Name, static_cast<uint32_t>(frame));
                        else if (member.Name == "randomSeed") pcw.Add(member.Name, CortaoRandomSeed(frame, m_Temporal));
                        else if (member.Name == "mipCount") pcw.Add(member.Name, levels);
                        else if (member.Name == "screenRadius") pcw.Add(member.Name, m_Cortao.ScreenRadius);
                        else if (!settings.TryWriteField(member.Name, pcw)) return;
                    }
                    pcw.Flush(cl);
                }
                cl->BindDescriptorSet(0, ds, pipe);
                cl->Dispatch((width + group - 1) / group, (height + group - 1) / group, 1);
                view.ChainValid = true;
                if (commitsHistory) view.Committed = view.Pending; });
    };
    if (cortao)
    {
        const auto* camera = d.Services.Views().FindCameraData(d.View.cameraId);
        if (!camera)
            return;
        const bool orthographic = camera->proj[3][3] > 0.5f;
        PassBindings prepass{{"uDepth", depth, Access::Sampled}, {"uGuide", guide, Access::StorageWrite}};
        // A view too small for eight mips binds its last one again; the shader writes only `levels` of them.
        static constexpr const char* kMipNames[kCortaoMaxMips] = {"uPacked0", "uPacked1", "uPacked2", "uPacked3",
                                                                 "uPacked4", "uPacked5", "uPacked6", "uPacked7"};
        for (uint32_t mip = 0; mip < kCortaoMaxMips; ++mip)
            prepass.Items.at(prepass.Count++) = {kMipNames[mip], depthMips, Access::StorageWrite, std::min(mip, levels - 1)};
        addPass(orthographic ? CortaoPrepassOrthographic : CortaoPrepassPerspective, "CORTAOPrepass", prepass, w, h);
        PassBindings sweep{{"uDepth", depth, Access::Sampled}, {"uPacked", depthMips, Access::Sampled, ~0u, true}};
        if (writesRaw)
            sweep.Items.at(sweep.Count++) = {"uAO", rawAO, Access::StorageWrite};
        if (ownFilter)
            sweep.Items.at(sweep.Count++) = {"uAOPacked", packedAO, Access::StorageWrite};
        addPass(orthographic ? CortaoMainOrthographic : CortaoMainPerspective, "CORTAO", sweep, w, h, false, kCortaoMainGroup);
        if (ownFilter)
            addPass(CortaoSpatialFilter, "CORTAOFilter", {{"uDepth", depth, Access::Sampled}, {"uPacked", depthMips, Access::Sampled, ~0u, true}, {"uAOPacked", packedAO, Access::Sampled}, {"uAOOut", denoised, Access::StorageWrite}}, w, h, false, kCortaoFilterGroup);
    }
    else
    {
        addPass(Prepare, "GTAOPrepare", {{"uDepth", depth, Access::Sampled}, {"uGuide", guide, Access::StorageWrite}, {"uDepthOut", depthMips, Access::StorageWrite, 0}}, w, h);
        static_assert(GetGtaoQualitySettings(GtaoQuality::Medium).MaxDepthMip <= std::size(kDepthMipPassNames) &&
                          GetGtaoQualitySettings(GtaoQuality::High).MaxDepthMip <= std::size(kDepthMipPassNames) &&
                          GetGtaoQualitySettings(GtaoQuality::Ultra).MaxDepthMip <= std::size(kDepthMipPassNames),
                      "one pass name literal per producible depth mip");
        for (uint32_t mip = 1; mip < levels; ++mip)
            addPass(DepthMip, kDepthMipPassNames[mip - 1],
                    {{"uDepthIn", depthMips, Access::StorageRead, mip - 1}, {"uDepthOut", depthMips, Access::StorageWrite, mip}},
                    std::max(1u, w >> mip), std::max(1u, h >> mip));
        addPass(Sweep, "GTAO", {{"uDepth", depth, Access::Sampled}, {"uGuide", guide, Access::Sampled}, {"uDepthMips", depthMips, Access::Sampled}, {"uAO", rawAO, Access::StorageWrite}}, aoW, aoH);
    }
    if (UsesStage(Blur))
        addPass(Blur, "GTAOBlur", {{"uAOIn", rawAO, Access::Sampled}, {"uDepth", depth, Access::Sampled}, {"uGuide", guide, Access::Sampled}, {"uAOOut", denoised, Access::StorageWrite}}, aoW, aoH);
    if (m_Temporal)
    {
        addPass(Temporal, "GTAOTemporal", {{"uCurrent", denoised, Access::Sampled}, {"uSweep", rawAO, Access::Sampled}, {"uGuide", guide, Access::Sampled}, {"uDepth", depth, Access::Sampled}, {"uHistory", historyRead, Access::Sampled}, {"uHistorySurface", surfaceRead, Access::Sampled}, {"uAOOut", historyWrite, Access::StorageWrite}, {"uSurfaceOut", surfaceWrite, Access::StorageWrite}}, aoW, aoH,
                /*commitsHistory=*/true);
        d.Frame.MarkPersistentTextureInitialized(historyWrite);
        d.Frame.MarkPersistentTextureInitialized(surfaceWrite);
    }
    const auto filtered = m_Temporal ? historyWrite : denoised;
    if (quality.ResolutionDivisor == 2)
        addPass(Upsample, "GTAOUpsample", {{"uAOIn", filtered, Access::Sampled}, {"uDepth", depth, Access::Sampled}, {"uGuide", guide, Access::Sampled}, {"uAOOut", spatial, Access::StorageWrite}}, w, h);
    d.PublishTexture(m_OutputKey, quality.ResolutionDivisor == 2 ? spatial : filtered);
}

void AONode::LoadShaders(IDevice* device)
{
    if (m_LoadAttempted)
        return;
    m_LoadAttempted = true;
    if (!device->GetCapabilities().supportsFilterableFloat32)
    {
        // Reflected float depth samplers require float32-filterable on WebGPU.
        // Keep the effect inactive instead of invalidating the shared encoder.
        LOG_INFO("AONode: GTAO needs float32-filterable; the effect stays inactive.");
        return;
    }
    m_Device = device;
    if (m_Method == AmbientOcclusionMethod::Cortao && !CreateCortaoTables(device))
        LOG_WARNING("AONode: CORTAO's lookup tables were not created; the effect stays inactive.");
    for (size_t i = 0; i < StageCount; ++i)
    {
        if (!UsesStage(static_cast<Stage>(i)))
            continue;
        const std::string path = ShaderPath(static_cast<Stage>(i));
        auto& shader = m_Shaders[i];
        ShaderPackage pkg{};
        std::string err;
        if (!LoadShaderPkg(path, device->PreferredShaderSource(), pkg, &err))
        {
            LOG_WARNING("AONode: failed to load {}: {}", path, err);
            continue;
        }
        const auto it = pkg.stageBytes.find("cs");
        if (it == pkg.stageBytes.end() || it->second.empty())
        {
            LOG_WARNING("AONode: {} missing cs stage", path);
            continue;
        }
        shader.Meta = std::make_unique<ShaderMeta>(std::move(pkg.meta));
        ComputePipelineDesc cd{};
        cd.ComputeShader = std::make_shared<const std::vector<uint8_t>>(std::move(it->second));
        cd.DebugName = path;
        auto patchLayout = [&](uint32_t set, DescriptorSetLayoutDesc& layout)
        { if (set == 0) shader.Layout = layout; };
        if (!MaterialHelper::ApplyShaderMetaToComputeDesc(*device, *shader.Meta, cd, MaterialBuilder::MergeMode::Auto,
                                                          {true, 128}, patchLayout, &err))
        {
            LOG_WARNING("AONode: failed to reflect {}: {}", path, err);
            continue;
        }
        shader.Pipeline = device->InternComputePipeline(std::move(cd));
    }
    if (!m_Sampler.IsValid())
        m_Sampler = device->CreateSampler(SamplerDesc::PointClamp("GTAO.Sampler"));
    if (m_Method == AmbientOcclusionMethod::Cortao && !m_BorderSampler.IsValid())
    {
        constexpr uint32_t kClampToBorder = 3;
        auto border = SamplerDesc::PointClamp("CORTAO.BorderSampler");
        border.addressModeU = border.addressModeV = border.addressModeW = kClampToBorder;
        border.borderColor = 0;
        m_BorderSampler = device->CreateSampler(border);
    }
}

bool AONode::CreateCortaoTables(IDevice* device)
{
    const auto occluders = BuildCortaoOccluderTable();
    TextureDesc texture{};
    texture.width = texture.height = kCortaoOccluderDirections;
    texture.depth = kCortaoOccluderRadii;
    texture.mipLevels = texture.arrayLayers = texture.sampleCount = 1;
    texture.format = static_cast<uint32_t>(TextureFormat::R16_UINT);
    texture.usage = static_cast<uint32_t>(TextureUsage::ShaderResource | TextureUsage::TransferDst);
    texture.debugName = "CORTAO.Occluders";
    m_OccluderTable = device->CreateTexture(texture);
    if (!m_OccluderTable.IsValid())
        return false;
    TextureUploadEntry upload{};
    upload.Texture = m_OccluderTable;
    upload.Pixels = occluders.data();
    upload.Width = upload.Height = kCortaoOccluderDirections;
    upload.Depth = kCortaoOccluderRadii;
    upload.RowPitchBytes = kCortaoOccluderDirections * sizeof(uint16_t);
    if (!UploadTexturesBatched(device, &upload, 1, "CORTAO.Occluders.Staging"))
        return false;

    const auto bentNormals = BuildCortaoBentNormalTable();
    m_BentNormalTableBytes = bentNormals.size() * sizeof(uint32_t);
    BufferDesc buffer{};
    buffer.size = m_BentNormalTableBytes;
    buffer.usage = static_cast<uint32_t>(BufferUsage::Storage) | static_cast<uint32_t>(BufferUsage::TransferDst);
    buffer.memoryUsage = BufferMemoryUsage::DeviceLocal;
    buffer.debugName = "CORTAO.BentNormals";
    m_BentNormalTable = device->CreateBuffer(buffer);
    if (!m_BentNormalTable.IsValid())
        return false;
    device->UpdateBuffer(m_BentNormalTable, 0, m_BentNormalTableBytes, bentNormals.data());
    return true;
}
} // namespace GameEngine::Engine::Renderer::Pipeline::Nodes
