// Ambient occlusion benchmark: runs the production AmbientOcclusion node on depth
// traced from real triangles, beside a ray-traced reference of the same triangles.
// Tools/Benchmarks/AmbientOcclusion writes its scenes and reads its output.
//
//   AmbientOcclusionBench --scene <folder> --out <folder>
//       [--reference <rays>] [--reference-frames 0,8] [--seed <n>]
//       [--configs <file.json>] [--frames <n>] [--dump 0,63] [--timing <frames>]
//
// A scene folder holds scene.json and scene.bin. Frame k of a run shows scene frame
// min(k, last). Output files are raw little-endian float or half-float arrays.
#include "Engine/Rendering/Pipeline/Nodes/AONode.h"
#include "Engine/Rendering/Pipeline/Nodes/ViewParamsUploadNode.h"
#include "Engine/Rendering/Pipeline/RenderPipeline.h"
#include "Engine/Rendering/RenderServices.h"
#include "Engine/Rendering/ViewReadbackUtils.h"
#include "EngineTestShaderSetup.h"
#include "Rendering/Core/AccelerationStructure.h"
#include "Rendering/Core/CommandList.h"
#include "Rendering/Core/Device.h"
#include "Rendering/Core/NamedDescriptorWriter.h"
#include "Rendering/Core/NamedPushConstantWriter.h"
#include "Rendering/Core/Pipeline/PipelineTypes.h"
#include "Rendering/Core/QueryPool.h"
#include "Rendering/Core/RenderGraph/RGFrame.h"
#include "Rendering/Materials/MaterialHelper.h"
#include "Rendering/ShaderCache/ShaderPackageIO.h"
#include "TestCameraEye.h"
#include "TestDeviceHelper.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace GameEngine::Rendering;
using namespace GameEngine::Engine::Renderer;
namespace Pipeline = GameEngine::Engine::Renderer::Pipeline;
namespace fs = std::filesystem;

namespace
{
// A dispatch of the reference traces this many rays for each pixel, and the process
// sleeps between dispatches: the card may also draw someone's desktop.
constexpr uint32_t kRaysPerDispatch = 64;
constexpr auto kPause = std::chrono::milliseconds(100);

struct SceneMesh
{
    uint32_t First = 0;
    uint32_t Count = 0;
};
struct SceneInstance
{
    uint32_t Mesh = 0;
    size_t Transforms = 0; // index of the first 3x4 row-major matrix
    uint32_t Frames = 1;
};
struct SceneFrame
{
    glm::mat4 View{1.0f};
    glm::mat4 Proj{1.0f};
    float Near = 0.1f;
    float Far = 100.0f;
};
struct Scene
{
    uint32_t Width = 0;
    uint32_t Height = 0;
    float Radius = 1.5f;
    float Thickness = 1.0f;
    std::vector<glm::vec4> Positions;
    std::vector<std::array<float, 12>> Transforms;
    std::vector<SceneMesh> Meshes;
    std::vector<SceneInstance> Instances;
    std::vector<SceneFrame> Frames;
};

struct CameraBlock
{
    glm::mat4 InvView, View, Proj, InvProj;
};

Scene LoadScene(const fs::path& folder)
{
    std::ifstream text(folder / "scene.json");
    const auto j = nlohmann::json::parse(text);
    Scene scene;
    scene.Width = j.at("width");
    scene.Height = j.at("height");
    scene.Radius = j.at("radius");
    scene.Thickness = j.at("thickness");
    std::ifstream bin(folder / "scene.bin", std::ios::binary);
    std::vector<float> floats(size_t(j.at("vertexCount")) * 3);
    bin.read(reinterpret_cast<char*>(floats.data()), std::streamsize(floats.size() * sizeof(float)));
    scene.Positions.reserve(floats.size() / 3);
    for (size_t i = 0; i < floats.size(); i += 3)
        scene.Positions.emplace_back(floats[i], floats[i + 1], floats[i + 2], 1.0f);
    scene.Transforms.resize(j.at("transformCount"));
    bin.read(reinterpret_cast<char*>(scene.Transforms.data()), std::streamsize(scene.Transforms.size() * 48));
    if (!bin)
        throw std::runtime_error("scene.bin is shorter than scene.json says");
    for (const auto& m : j.at("meshes"))
        scene.Meshes.push_back({m.at("first"), m.at("count")});
    for (const auto& i : j.at("instances"))
        scene.Instances.push_back({i.at("mesh"), i.at("transform"), i.at("frames")});
    for (const auto& f : j.at("frames"))
    {
        SceneFrame frame;
        const std::vector<float> view = f.at("view"), proj = f.at("proj");
        frame.View = glm::make_mat4(view.data());
        frame.Proj = glm::make_mat4(proj.data());
        frame.Near = f.at("near");
        frame.Far = f.at("far");
        scene.Frames.push_back(frame);
    }
    return scene;
}

std::vector<uint32_t> ParseList(const std::string& text)
{
    std::vector<uint32_t> values;
    size_t start = 0;
    while (start < text.size())
    {
        const size_t end = std::min(text.find(',', start), text.size());
        values.push_back(static_cast<uint32_t>(std::stoul(text.substr(start, end - start))));
        start = end + 1;
    }
    return values;
}

void Write(const fs::path& path, const void* data, size_t bytes)
{
    std::ofstream file(path, std::ios::binary);
    file.write(static_cast<const char*>(data), std::streamsize(bytes));
    if (!file)
        throw std::runtime_error("cannot write " + path.string());
}

class Bench
{
  public:
    explicit Bench(Scene scene) : m_Scene(std::move(scene))
    {
        m_Device = CreateVulkanDeviceFast();
        if (!m_Device)
            throw std::runtime_error("no Vulkan device");
        m_Backend = m_Device->GetAccelerationStructureBackend();
        if (!m_Backend)
            throw std::runtime_error("the device has no ray query");
        LoadTracer();
        BuildMeshes();
        for (uint32_t f = 0; f < m_Scene.Frames.size(); ++f)
            TracePrimary(f);
    }
    ~Bench()
    {
        m_Device->WaitForIdle();
        m_Device->Shutdown();
    }

    IDevice& Device() { return *m_Device; }
    const Scene& GetScene() const { return m_Scene; }
    TextureHandle Depth(uint32_t frame) const { return m_Depth.at(frame); }

    void DumpFrameInputs(uint32_t frame, const fs::path& out)
    {
        const auto tag = std::to_string(frame);
        const auto depth = Read(m_Depth.at(frame), ResourceState::ShaderResource, 4);
        Write(out / ("depth_" + tag + ".f32"), depth.data(), depth.size());
        const auto normal = Read(m_Normal, ResourceState::UnorderedAccess, 16);
        Write(out / ("normal_" + tag + ".f32"), normal.data(), normal.size());
    }

    void Reference(uint32_t frame, uint32_t rays, uint32_t seed, const fs::path& out)
    {
        TracePrimary(frame);
        DumpFrameInputs(frame, out);
        Clear(m_Hard);
        Clear(m_Falloff);
        const auto begin = std::chrono::steady_clock::now();
        for (uint32_t first = 0; first < rays; first += kRaysPerDispatch)
        {
            RunTracer(frame, 1, std::min(kRaysPerDispatch, rays - first), first, seed);
            std::this_thread::sleep_for(kPause);
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        const auto tag = std::to_string(frame) + "_s" + std::to_string(seed) + ".f32";
        auto save = [&](TextureHandle texture, const std::string& name)
        {
            auto bytes = Read(texture, ResourceState::UnorderedAccess, 16);
            auto* values = reinterpret_cast<float*>(bytes.data());
            for (size_t i = 0; i < bytes.size() / 16; ++i)
            {
                float* p = values + i * 4;
                const float length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
                const float scale = length > 0.0f ? 1.0f / length : 0.0f;
                p[0] *= scale;
                p[1] *= scale;
                p[2] *= scale;
                p[3] /= float(rays);
            }
            Write(out / (name + tag), bytes.data(), bytes.size());
        };
        save(m_Hard, "ref_hard_");
        save(m_Falloff, "ref_falloff_");
        std::printf("reference frame %u rays %u seed %u wall %.1f s\n", frame, rays, seed, seconds);
    }

    // Runs one node configuration over the scene's frames.
    void RunConfig(const std::string& name, const nlohmann::json& config, uint32_t frames,
                   const std::vector<uint32_t>& dumps, uint32_t timingFrames, const fs::path& out, std::ofstream& csv)
    {
        RenderServices services;
        if (!services.Initialize(m_Device.get()))
            throw std::runtime_error("RenderServices failed");
        {
            const auto cameraId = services.Views().AllocateCamera("AoBenchCamera");
            const auto view = services.Views().AllocateView("AoBenchView", cameraId);
            services.Views().SetViewRenderLayerMask(view, RenderLayerMask::Default());
            PostProcessSettings settings{};
            settings.AOIntensity = config.value("intensity", 1.0f);
            settings.AORadius = config.value("radius", m_Scene.Radius);
            settings.AOThickness = config.value("thickness", m_Scene.Thickness);
            services.Views().SetViewPostProcessOverride(view, settings);
            Pipeline::RenderPipelineNodeRegistry registry;
            registry.Register("ViewParamsUpload", [] { return std::make_unique<Pipeline::Nodes::ViewParamsUploadNode>(); }, true);
            registry.Register("AmbientOcclusion", [] { return std::make_unique<Pipeline::Nodes::AONode>(); }, true);
            Pipeline::RenderPipelineBlueprint blueprint;
            blueprint.pipelineName = "AmbientOcclusionBench";
            Pipeline::RenderPipelineBlueprint::Pass upload;
            upload.id = "Params";
            upload.type = "ViewParamsUpload";
            upload.enabled = upload.perView = true;
            upload.passJson = R"({"buffer":"ViewParams"})";
            Pipeline::RenderPipelineBlueprint::Pass ao;
            ao.id = "AO";
            ao.type = "AmbientOcclusion";
            ao.enabled = ao.perView = true;
            ao.passJson = config.at("node").dump();
            blueprint.passes = {upload, ao};
            blueprint.outputs.push_back({"AO", "View.GTAO"});
            Pipeline::RenderPipelineInstance pipeline(services, registry);
            pipeline.SetBlueprint(blueprint);
            RenderGraph::RGResourcePool persistent(m_Device.get());
            RenderGraph::RGTransientPool transient(m_Device.get());
            RenderGraph::RGUploadRing ring(m_Device.get(), 2, 262144);
            RenderGraph::RGFrame frame(m_Device.get(), &persistent, &transient, &ring);
            frame.SetProfilingEnabled(timingFrames > 0);
            const uint32_t total = std::max(frames, timingFrames);
            for (uint32_t k = 0; k < total; ++k)
            {
                const uint32_t sceneFrame = std::min<uint32_t>(k, uint32_t(m_Scene.Frames.size()) - 1);
                const auto& source = m_Scene.Frames[sceneFrame];
                CameraData camera{};
                camera.view = source.View;
                camera.proj = source.Proj;
                camera.viewProj = source.Proj * source.View;
                camera.viewRel = source.View;
                camera.viewProjRel = source.Proj * source.View;
                const glm::mat4 inverse = glm::inverse(source.View);
                camera.cameraPos.x = inverse[3][0];
                camera.cameraPos.y = inverse[3][1];
                camera.cameraPos.z = inverse[3][2];
                services.Views().SetCameraData(cameraId, GameEngine::Tests::TestCameraWithEye(camera), {source.Near, source.Far});
                frame.BeginFrame(k);
                const auto d = frame.ImportExternalTexture("Depth", m_Depth[sceneFrame], ResourceState::ShaderResource, TextureFormat::R32_FLOAT);
                const auto c = frame.ImportExternalTexture("Color", m_Color, m_ColorState, TextureFormat::R16G16B16A16_FLOAT);
                std::vector<Pipeline::ViewTargetsRG> targets{{view, c, d, {}}};
                pipeline.Declare(frame, targets, services.Views().GetViews());
                const auto output = pipeline.GetOutputRG(view, "AO");
                if (!output.IsValid())
                    throw std::runtime_error("the node published nothing for " + name);
                frame.MarkOutput(output);
                std::shared_ptr<RGReadbackTicket> ticket;
                if (std::find(dumps.begin(), dumps.end(), k) != dumps.end())
                    ticket = RequestTextureReadbackRG(m_Device.get(), frame, output, "AoBench.Readback");
                frame.Execute();
                if (ticket)
                    OnFrameSubmittedReadbacksRG(frame, frame.SubmissionToken());
                m_Device->WaitForIdle();
                if (timingFrames > 0)
                {
                    m_Device->GetQueryPool()->BeginFrame(m_Device->GetFrameIndex());
                    // Rows of frame k resolve when the next frame begins; the first frames warm the pipelines up.
                    if (k > 4)
                        for (const auto& pass : frame.LastFrameProfiling().Passes)
                            csv << name << ',' << k - 1 << ',' << pass.Name << ',' << pass.GpuSpanMs << '\n';
                }
                if (ticket)
                {
                    ViewReadbackResult result{};
                    if (!ticket->TryGet(result))
                        throw std::runtime_error("readback failed for " + name);
                    Write(out / (name + "_" + std::to_string(k) + ".f16"), result.pixels.data(), result.pixels.size());
                }
            }
            size_t bytes = 0;
            (void)bytes;
        }
        services.Shutdown();
    }

  private:
    TextureHandle MakeTexture(TextureFormat format, const char* name)
    {
        TextureDesc d{};
        d.width = m_Scene.Width;
        d.height = m_Scene.Height;
        d.depth = d.arrayLayers = d.sampleCount = d.mipLevels = 1;
        d.format = static_cast<uint32_t>(format);
        d.usage = static_cast<uint32_t>(TextureUsage::ShaderResource | TextureUsage::UnorderedAccess | TextureUsage::TransferSrc);
        d.debugName = name;
        const auto texture = m_Device->CreateTexture(d);
        if (!texture.IsValid())
            throw std::runtime_error("texture creation failed");
        return texture;
    }
    BufferHandle MakeBuffer(size_t bytes, uint32_t usage, BufferMemoryUsage memory)
    {
        BufferDesc d{};
        d.size = bytes;
        d.usage = usage;
        d.memoryUsage = memory;
        const auto buffer = m_Device->CreateBuffer(d);
        if (!buffer.IsValid())
            throw std::runtime_error("buffer creation failed");
        return buffer;
    }
    void Submit(CommandList* cl)
    {
        cl->End();
        m_Device->ExecuteCommandLists({cl});
        m_Device->WaitForIdle();
    }
    void LoadTracer()
    {
        ShaderPackage pkg{};
        std::string err;
        if (!LoadShaderPkg("Shaders/ambient_occlusion_reference.shaderpkg", m_Device->PreferredShaderSource(), pkg, &err))
            throw std::runtime_error(err);
        m_TracerMeta = std::move(pkg.meta);
        ComputePipelineDesc cd{};
        cd.ComputeShader = std::make_shared<const std::vector<uint8_t>>(pkg.stageBytes.at("cs"));
        auto patch = [&](uint32_t set, DescriptorSetLayoutDesc& layout)
        { if (set == 0) m_TracerLayout = layout; };
        MaterialHelper::ApplyShaderMetaToComputeDesc(*m_Device, m_TracerMeta, cd, MaterialBuilder::MergeMode::Auto,
                                                     {true, 128}, patch, &err);
        m_Tracer = m_Device->GetOrCreateComputePipeline(m_Device->InternComputePipeline(std::move(cd)));
        if (!m_Tracer.IsValid())
            throw std::runtime_error("reference pipeline: " + err);
    }
    void BuildMeshes()
    {
        const auto input = static_cast<uint32_t>(BufferUsage::AccelerationStructureBuildInput | BufferUsage::ShaderDeviceAddress | BufferUsage::Storage | BufferUsage::TransferDst);
        m_Positions = MakeBuffer(m_Scene.Positions.size() * 16, input, BufferMemoryUsage::DeviceLocal);
        m_Device->UpdateBuffer(m_Positions, 0, m_Scene.Positions.size() * 16, m_Scene.Positions.data());
        std::vector<uint32_t> indices(m_Scene.Positions.size());
        for (uint32_t i = 0; i < indices.size(); ++i)
            indices[i] = i;
        m_Indices = MakeBuffer(indices.size() * 4, input, BufferMemoryUsage::DeviceLocal);
        m_Device->UpdateBuffer(m_Indices, 0, indices.size() * 4, indices.data());
        m_Backend->CollectGarbage();
        std::vector<BlasTriangleGeometry> geometries;
        for (const auto& mesh : m_Scene.Meshes)
        {
            BlasTriangleGeometry g{};
            g.VertexAddress = m_Device->GetBufferDeviceAddress(m_Positions);
            g.VertexStrideBytes = 16;
            g.FirstVertex = 0;
            g.MaxVertex = mesh.First + mesh.Count - 1;
            g.IndexAddress = m_Device->GetBufferDeviceAddress(m_Indices);
            g.FirstIndex = mesh.First;
            g.IndexCount = mesh.Count;
            g.IndexKind = IndexType::Uint32;
            geometries.push_back(g);
            m_Blas.push_back(m_Backend->CreateBlas(g));
            if (!m_Blas.back().IsValid() || !m_Backend->ReserveBlasScratch(m_Blas.back()))
                throw std::runtime_error("BLAS creation failed");
        }
        auto cl = m_Device->CreateCommandList(IDevice::QueueType::Graphics);
        cl->Begin();
        m_Backend->RecordPreBuildBarrier(*cl);
        for (size_t i = 0; i < geometries.size(); ++i)
            m_Backend->RecordBlasBuild(*cl, m_Blas[i], geometries[i]);
        Submit(cl.get());
        m_Tlas = m_Backend->AcquireTlasSlot("AoBench");
        const uint32_t count = uint32_t(m_Scene.Instances.size());
        m_InstanceBuffer = MakeBuffer(count * sizeof(TlasInstanceData),
                                      static_cast<uint32_t>(BufferUsage::AccelerationStructureBuildInput | BufferUsage::ShaderDeviceAddress),
                                      BufferMemoryUsage::Upload);
        m_CameraBuffer = MakeBuffer(sizeof(CameraBlock), static_cast<uint32_t>(BufferUsage::Uniform), BufferMemoryUsage::Upload);
        m_Normal = MakeTexture(TextureFormat::R32G32B32A32_FLOAT, "AoBench.Normal");
        m_Point = MakeTexture(TextureFormat::R32G32B32A32_FLOAT, "AoBench.Point");
        m_Hard = MakeTexture(TextureFormat::R32G32B32A32_FLOAT, "AoBench.Hard");
        m_Falloff = MakeTexture(TextureFormat::R32G32B32A32_FLOAT, "AoBench.Falloff");
        m_Color = MakeTexture(TextureFormat::R16G16B16A16_FLOAT, "AoBench.Color");
        auto init = m_Device->CreateCommandList(IDevice::QueueType::Graphics);
        init->Begin();
        for (auto texture : {m_Normal, m_Point, m_Hard, m_Falloff})
            init->Barrier(ResourceBarrier::CreateTextureBarrier(texture, ResourceState::Undefined, ResourceState::UnorderedAccess));
        init->Barrier(ResourceBarrier::CreateTextureBarrier(m_Color, ResourceState::Undefined, ResourceState::ShaderResource));
        Submit(init.get());
    }
    void TracePrimary(uint32_t frame)
    {
        m_Backend->CollectGarbage();
        const uint32_t count = uint32_t(m_Scene.Instances.size());
        if (!m_Backend->PrepareTlas(m_Tlas, count))
            throw std::runtime_error("TLAS creation failed");
        auto* data = static_cast<TlasInstanceData*>(m_Device->MapBuffer(m_InstanceBuffer));
        for (uint32_t i = 0; i < count; ++i)
        {
            const auto& instance = m_Scene.Instances[i];
            TlasInstanceData record{};
            std::memcpy(record.Transform, m_Scene.Transforms[instance.Transforms + std::min(frame, instance.Frames - 1)].data(), 48);
            record.CustomIndexAndMask = (m_Scene.Meshes[instance.Mesh].First & 0x00FFFFFFu) | (0xFFu << 24);
            record.SbtOffsetAndFlags = kTlasInstanceFlagTriangleFacingCullDisable << 24;
            record.BlasAddress = m_Backend->GetBlasDeviceAddress(m_Blas[instance.Mesh]);
            data[i] = record;
        }
        m_Device->UnmapBuffer(m_InstanceBuffer);
        auto cl = m_Device->CreateCommandList(IDevice::QueueType::Graphics);
        cl->Begin();
        m_Backend->RecordPreBuildBarrier(*cl);
        m_Backend->RecordTlasBuild(*cl, m_Tlas, m_InstanceBuffer, 0, count);
        Submit(cl.get());
        const auto& f = m_Scene.Frames[frame];
        const CameraBlock block{glm::inverse(f.View), f.View, f.Proj, glm::inverse(f.Proj)};
        auto* camera = m_Device->MapBuffer(m_CameraBuffer);
        std::memcpy(camera, &block, sizeof(block));
        m_Device->UnmapBuffer(m_CameraBuffer);
        if (!m_Depth.contains(frame))
            m_Depth[frame] = MakeTexture(TextureFormat::R32_FLOAT, "AoBench.Depth");
        RunTracer(frame, 0, 0, 0, 0);
    }
    void RunTracer(uint32_t frame, uint32_t mode, uint32_t rays, uint32_t first, uint32_t seed)
    {
        auto cl = m_Device->CreateCommandList(IDevice::QueueType::Graphics);
        cl->Begin();
        // Reading the depth of another scene frame again would discard it, so only mode 0 writes it.
        cl->Barrier(ResourceBarrier::CreateTextureBarrier(m_Depth.at(frame), mode == 0 ? ResourceState::Undefined : ResourceState::ShaderResource, ResourceState::UnorderedAccess));
        for (auto texture : {m_Normal, m_Point, m_Hard, m_Falloff})
            cl->Barrier(ResourceBarrier::CreateTextureBarrier(texture, ResourceState::UnorderedAccess, ResourceState::UnorderedAccess));
        DescriptorSetDesc dd{};
        dd.layout = m_TracerLayout;
        dd.transient = true;
        const auto set = m_Device->CreateDescriptorSet(dd);
        NamedDescriptorWriter writer(m_Device.get(), set, m_TracerMeta, 0);
        if (!writer.TryAddAccelerationStructure("uTlas", m_Tlas))
            throw std::runtime_error("the tracer has no uTlas");
        if (!writer.TryAddStorageBuffer("Positions", m_Positions, 0, m_Scene.Positions.size() * 16))
            throw std::runtime_error("the tracer has no Positions");
        if (!writer.TryAddUniformBuffer("Camera", m_CameraBuffer, 0, sizeof(CameraBlock)))
            throw std::runtime_error("the tracer has no Camera");
        writer.Flush();
        auto bind = [&](const char* name, TextureHandle texture)
        {
            for (const auto& s : m_TracerMeta.Sets)
                for (const auto& b : s.Bindings)
                    if (b.Name == name)
                        m_Device->UpdateStorageImageBinding(set, b.Binding, texture);
        };
        bind("uDepthOut", m_Depth.at(frame));
        bind("uNormal", m_Normal);
        bind("uPoint", m_Point);
        bind("uHard", m_Hard);
        bind("uFalloff", m_Falloff);
        cl->SetPipeline(m_Tracer);
        NamedPushConstantWriter pc(m_TracerMeta, m_TracerMeta.PushConstants[0].Name);
        pc.Add("mode", mode);
        pc.Add("raysPerPixel", rays);
        pc.Add("firstRay", first);
        pc.Add("seed", seed);
        pc.Add("aoRadius", m_Scene.Radius);
        pc.Flush(cl.get());
        cl->BindDescriptorSet(0, set, m_Tracer);
        cl->Dispatch((m_Scene.Width + 7) / 8, (m_Scene.Height + 7) / 8, 1);
        cl->Barrier(ResourceBarrier::CreateTextureBarrier(m_Depth.at(frame), ResourceState::UnorderedAccess, ResourceState::ShaderResource));
        Submit(cl.get());
    }
    void Clear(TextureHandle texture)
    {
        const size_t bytes = size_t(m_Scene.Width) * m_Scene.Height * 16;
        const auto zero = MakeBuffer(bytes, static_cast<uint32_t>(BufferUsage::TransferSrc), BufferMemoryUsage::Upload);
        std::memset(m_Device->MapBuffer(zero), 0, bytes);
        m_Device->UnmapBuffer(zero);
        auto cl = m_Device->CreateCommandList(IDevice::QueueType::Graphics);
        cl->Begin();
        cl->CopyBufferToTextureSubresource(zero, texture, 0, 0, m_Scene.Width, m_Scene.Height, 0, 0, 1, 0, 0, 0, ResourceState::UnorderedAccess);
        cl->Barrier(ResourceBarrier::CreateTextureBarrier(texture, ResourceState::CopyDest, ResourceState::UnorderedAccess));
        Submit(cl.get());
        m_Device->DestroyBuffer(zero);
    }
    std::vector<uint8_t> Read(TextureHandle texture, ResourceState state, size_t texelBytes)
    {
        const size_t bytes = size_t(m_Scene.Width) * m_Scene.Height * texelBytes;
        const auto buffer = m_Device->CreateReadbackBuffer(bytes);
        auto cl = m_Device->CreateCommandList(IDevice::QueueType::Graphics);
        cl->Begin();
        cl->Barrier(ResourceBarrier::CreateTextureBarrier(texture, state, ResourceState::CopySource));
        cl->CopyTextureSubresourceToBuffer(texture, 0, 0, buffer, m_Scene.Width, m_Scene.Height, 0, 0, 0, 0);
        cl->Barrier(ResourceBarrier::CreateTextureBarrier(texture, ResourceState::CopySource, state));
        Submit(cl.get());
        std::vector<uint8_t> result(bytes);
        std::memcpy(result.data(), m_Device->MapBuffer(buffer), bytes);
        m_Device->UnmapBuffer(buffer);
        m_Device->DestroyBuffer(buffer);
        return result;
    }

    Scene m_Scene;
    std::unique_ptr<IDevice> m_Device;
    IAccelerationStructureBackend* m_Backend = nullptr;
    ShaderMeta m_TracerMeta;
    DescriptorSetLayoutDesc m_TracerLayout;
    PipelineHandle m_Tracer;
    BufferHandle m_Positions, m_Indices, m_InstanceBuffer, m_CameraBuffer;
    std::vector<AccelerationStructureHandle> m_Blas;
    TlasSlotHandle m_Tlas;
    std::map<uint32_t, TextureHandle> m_Depth;
    TextureHandle m_Normal, m_Point, m_Hard, m_Falloff, m_Color;
    ResourceState m_ColorState = ResourceState::ShaderResource;
};

int Run(int argc, char** argv)
{
    std::map<std::string, std::string> options;
    for (int i = 1; i + 1 < argc; i += 2)
        options[argv[i]] = argv[i + 1];
    const fs::path out = options.at("--out");
    fs::create_directories(out);
    Bench bench(LoadScene(options.at("--scene")));
    if (options.contains("--reference"))
    {
        const auto rays = static_cast<uint32_t>(std::stoul(options["--reference"]));
        const auto seed = options.contains("--seed") ? static_cast<uint32_t>(std::stoul(options["--seed"])) : 1u;
        const auto frames = ParseList(options.contains("--reference-frames") ? options["--reference-frames"] : "0");
        for (uint32_t frame : frames)
            bench.Reference(frame, rays, seed, out);
    }
    if (options.contains("--configs"))
    {
        std::ifstream file(options["--configs"]);
        const auto configs = nlohmann::json::parse(file);
        const auto frames = options.contains("--frames") ? static_cast<uint32_t>(std::stoul(options["--frames"])) : 1u;
        const auto dumps = ParseList(options.contains("--dump") ? options["--dump"] : "");
        const auto timing = options.contains("--timing") ? static_cast<uint32_t>(std::stoul(options["--timing"])) : 0u;
        std::ofstream csv(out / "timings.csv", std::ios::app);
        for (const auto& config : configs)
        {
            bench.RunConfig(config.at("name"), config, frames, dumps, timing, out, csv);
            if (timing > 0)
                std::this_thread::sleep_for(kPause);
        }
        std::printf("ran %zu configurations\n", configs.size());
    }
    return 0;
}
} // namespace

int main(int argc, char** argv)
{
    try
    {
        return Run(argc, argv);
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "AmbientOcclusionBench: %s\n", error.what());
        return 1;
    }
}
