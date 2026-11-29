#include "Engine/Hosting/WindowInputMaskReadback.h"

#include "Logger/Logger.h"
#include "Rendering/Core/CommandList.h"
#include "Rendering/Core/NamedDescriptorWriter.h"
#include "Rendering/Core/PassPhase.h"
#include "Rendering/Materials/MaterialHelper.h"
#include "Rendering/ShaderCache/ShaderPackageIO.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <string>
#include <utility>

namespace GameEngine
{
using namespace Rendering;
using Platform::WindowInputMask;

namespace
{
constexpr uint32_t kWorkgroupSize = 8; // window_input_mask.comp's local size, each way
// A slot holds the mask of a 2048 x 2048 image before it first grows.
constexpr uint64_t kMinimumSlotBytes = 32 * 1024;
} // namespace

WindowInputMaskReadback::ParamsGPU WindowInputMaskReadback::MakeParams(uint32_t width, uint32_t height,
                                                                     float alphaThreshold)
{
    ParamsGPU params{};
    params.ImageSize[0] = width;
    params.ImageSize[1] = height;
    params.Cells[0] = WindowInputMask::CellsCovering(width, kCellSize);
    params.Cells[1] = WindowInputMask::CellsCovering(height, kCellSize);
    params.CellSize = kCellSize;
    params.WordsPerRow = WindowInputMask::WordsPerRow(params.Cells[0]);
    params.AlphaThreshold = alphaThreshold;
    return params;
}

void WindowInputMaskReadback::DispatchGroups(const ParamsGPU& params, uint32_t& outX, uint32_t& outY)
{
    outX = (params.Cells[0] + kWorkgroupSize - 1) / kWorkgroupSize;
    outY = (params.Cells[1] + kWorkgroupSize - 1) / kWorkgroupSize;
}

uint64_t WindowInputMaskReadback::MaskBytes(const ParamsGPU& params)
{
    return static_cast<uint64_t>(params.Cells[1]) * params.WordsPerRow * sizeof(uint32_t);
}

WindowInputMaskReadback::~WindowInputMaskReadback()
{
    Shutdown();
}

void WindowInputMaskReadback::Shutdown()
{
    if (m_Device && m_Sampler.IsValid())
        m_Device->DestroySampler(m_Sampler);
    m_Ring.Destroy(m_Device);
    ForgetDeviceObjects();
    m_Device = nullptr;
}

void WindowInputMaskReadback::ForgetDeviceObjects()
{
    m_Ring.Destroy(nullptr);
    m_Sampler = {};
    m_Pipeline = {};
    m_Set0Layout = {};
    m_Meta.reset();
    m_KernelLoadAttempted = false;
}

bool WindowInputMaskReadback::EnsureKernel(IDevice& device)
{
    if (m_Pipeline.IsValid())
        return true;
    if (m_KernelLoadAttempted)
        return false;
    m_KernelLoadAttempted = true;

    ShaderPackage package{};
    std::string error;
    if (!LoadShaderPkg("Shaders/window_input_mask.shaderpkg", device.PreferredShaderSource(), package, &error))
    {
        LOG_WARNING("WindowInputMaskReadback: failed to load Shaders/window_input_mask.shaderpkg ({}); the whole "
                    "window takes the pointer",
                    error);
        return false;
    }
    const auto computeStage = package.stageBytes.find("cs");
    if (computeStage == package.stageBytes.end() || computeStage->second.empty())
    {
        LOG_WARNING("WindowInputMaskReadback: window_input_mask.shaderpkg has no cs stage");
        return false;
    }
    m_Meta = std::make_unique<ShaderMeta>(std::move(package.meta));
    ComputePipelineDesc desc{};
    desc.ComputeShader = std::make_shared<const std::vector<uint8_t>>(std::move(computeStage->second));
    desc.DebugName = "WindowInputMask";
    MaterialHelper::ApplyShaderMetaToComputeDesc(
        device, *m_Meta, desc, MaterialBuilder::MergeMode::Auto, {true, 128},
        [this](uint32_t setIndex, DescriptorSetLayoutDesc& layout)
        {
            if (setIndex == 0)
                m_Set0Layout = layout;
        },
        &error);
    // The kernel reads single texels (texelFetch): no filtering applies.
    m_Sampler = device.CreateSampler(SamplerDesc::PointClamp("WindowInputMask"));
    if (m_Set0Layout.bindings.empty() || !m_Sampler.IsValid())
    {
        LOG_WARNING("WindowInputMaskReadback: the kernel's descriptor layout or sampler failed ({})", error);
        return false;
    }
    m_Pipeline = device.InternComputePipeline(std::move(desc));
    return m_Pipeline.IsValid();
}

bool WindowInputMaskReadback::EnsureRing(IDevice& device, uint64_t maskBytes)
{
    if (m_Ring.IsInitialized() && m_Ring.SlotBytes() >= maskBytes)
        return true;
    // Grows to the next power of two, so a window resized by dragging re-creates the ring rarely.
    BufferDesc desc{};
    desc.size = std::max(kMinimumSlotBytes, std::bit_ceil(maskBytes));
    desc.usage = static_cast<uint32_t>(BufferUsage::Storage) | static_cast<uint32_t>(BufferUsage::TransferDst);
    desc.memoryUsage = BufferMemoryUsage::Readback;
    desc.debugName = "WindowInputMask.Readback";
    return m_Ring.Init(&device, desc, device.GetFramesInFlight() + 2u);
}

void WindowInputMaskReadback::Declare(IDevice& device, RenderGraph::RGFrame& frame, RenderGraph::RGTexture image,
                                      float alphaThreshold)
{
    if (m_Device != &device)
    {
        Shutdown();
        m_Device = &device;
        m_DeviceGeneration = device.GetDeviceRebuildGeneration();
    }
    else if (device.GetDeviceRebuildGeneration() != m_DeviceGeneration)
    {
        ForgetDeviceObjects();
        m_DeviceGeneration = device.GetDeviceRebuildGeneration();
    }
    if (!image.IsValid() || !EnsureKernel(device))
        return;
    const RenderGraph::RGResourceDesc& imageDesc = frame.Graph().ResourceDesc(image.Id);
    if (imageDesc.Width == 0 || imageDesc.Height == 0 || imageDesc.SampleCount > 1)
        return;
    const ParamsGPU params = MakeParams(imageDesc.Width, imageDesc.Height, alphaThreshold);
    if (!EnsureRing(device, MaskBytes(params)))
        return;
    const auto upload = frame.AllocUpload<ParamsGPU>();
    if (!upload.Valid())
        return;
    *upload.Ptr = params;

    // The slot publishes only once the dispatch has recorded: a pass that bails leaves nothing
    // for TryRead, rather than a cleared mask that would let the pointer through everywhere.
    uint64_t reservation = 0;
    const BufferHandle slot = m_Ring.ReserveWrite(frame, SlotPayload{imageDesc.Width, imageDesc.Height}, reservation);
    if (!slot.IsValid())
        return;
    bool* recorded = frame.AllocatePassData<bool>(false);
    const BufferHandle paramsBuffer = upload.Buffer;
    const uint64_t paramsOffset = upload.Offset;
    frame.AddPass(
        "WindowInputMask", PassPhase::kDefault,
        [this, image, slot, reservation, recorded](RenderGraph::RGPassBuilder& pass)
        {
            pass.UsePipeline(m_Pipeline);
            pass.Read(image, RenderGraph::RGTextureRead::SampledCompute);
            // The output is the CPU's: the readback slot is not a graph resource.
            pass.PreventCulling();
            pass.OnSubmitted(
                [this, slot, reservation, recorded]
                {
                    if (*recorded)
                        m_Ring.MarkRecorded(slot, reservation);
                });
        },
        [this, image, slot, params, paramsBuffer, paramsOffset, recorded](RenderGraph::RGContext& ctx)
        { *recorded = Record(ctx, image, slot, params, paramsBuffer, paramsOffset); });
}

bool WindowInputMaskReadback::Record(RenderGraph::RGContext& ctx, RenderGraph::RGTexture image, BufferHandle slot,
                                     const ParamsGPU& params, BufferHandle paramsBuffer, uint64_t paramsOffset)
{
    IDevice* device = ctx.GetDevice();
    CommandList* commands = ctx.Cmd;
    if (!device || !commands || !m_Meta)
        return false;
    const TextureHandle texture = ctx.GetTexture(image);
    const PipelineHandle pipeline = ctx.GetOrCreatePipelineVariant(m_Pipeline);
    if (!texture.IsValid() || !pipeline.IsValid())
        return false;

    // The kernel only sets bits.
    commands->FillBuffer(slot, 0, static_cast<size_t>(MaskBytes(params)), 0u);
    commands->Barrier(
        ResourceBarrier::CreateBufferBarrier(slot, ResourceState::CopyDest, ResourceState::UnorderedAccess));
    commands->SetPipeline(pipeline);

    DescriptorSetDesc setDesc{};
    setDesc.layout = m_Set0Layout;
    setDesc.transient = true;
    setDesc.debugName = "WindowInputMask.Set0";
    const DescriptorSetHandle set = device->CreateDescriptorSet(setDesc);
    NamedDescriptorWriter writer(device, set, *m_Meta, 0);
    writer.AddCombinedImageSampler("ImageTex", texture, m_Sampler);
    writer.Flush();
    uint32_t binding = 0;
    DescriptorType type{};
    if (!TryGetSet0BindingByName(*m_Meta, "InputMaskBuffer", binding, type))
        return false;
    DescriptorSetUpdate maskUpdate{};
    maskUpdate.binding = binding;
    maskUpdate.type = DescriptorType::StorageBuffer;
    maskUpdate.buffers = {slot};
    device->UpdateDescriptorSet(set, maskUpdate);
    if (!TryGetSet0BindingByName(*m_Meta, "InputMaskParams", binding, type))
        return false;
    DescriptorSetUpdate paramsUpdate{};
    paramsUpdate.binding = binding;
    paramsUpdate.type = DescriptorType::UniformBuffer;
    paramsUpdate.buffers = {paramsBuffer};
    paramsUpdate.bufferOffsets = {static_cast<size_t>(paramsOffset)};
    paramsUpdate.bufferRanges = {sizeof(ParamsGPU)};
    device->UpdateDescriptorSet(set, paramsUpdate);
    commands->BindDescriptorSet(0, set, pipeline);

    uint32_t groupsX = 0;
    uint32_t groupsY = 0;
    DispatchGroups(params, groupsX, groupsY);
    commands->Dispatch(groupsX, groupsY, 1);
    // Where a storage buffer cannot also be mapped, the ring wrote a device-local twin; this
    // copies it into the mappable slot. A no-op on the other backends.
    m_Ring.RecordResolve(commands, slot);
    return true;
}

void WindowInputMaskReadback::OnFrameExecuted(const RenderGraph::RGFrame& frame, bool submitted,
                                              const IDevice::GpuSyncToken& token)
{
    if (!m_Ring.IsInitialized())
        return;
    if (submitted)
        m_Ring.OnFrameSubmitted(frame, token);
    else
        m_Ring.CancelUnsubmitted(frame);
}

bool WindowInputMaskReadback::TryRead(WindowInputMask& out)
{
    if (!m_Device || !m_Ring.IsInitialized())
        return false;
    SlotPayload payload{};
    const void* mapped = m_Ring.MapNewestReady(m_Device, &payload);
    if (!mapped)
        return false;
    WindowInputMask mask = WindowInputMask::Clear(payload.ImageWidth, payload.ImageHeight, kCellSize);
    const size_t bytes = mask.Bits.size() * sizeof(uint32_t);
    const bool fits = bytes <= m_Ring.SlotBytes();
    if (fits)
        std::memcpy(mask.Bits.data(), mapped, bytes);
    m_Ring.Unmap(m_Device);
    if (!fits)
        return false;
    out = std::move(mask);
    return true;
}

} // namespace GameEngine
