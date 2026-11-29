#pragma once

#include "Platform/WindowInputMask.h"
#include "Rendering/Core/Device.h"
#include "Rendering/Core/Handle.h"
#include "Rendering/Core/Pipeline/PipelineIdentifiers.h"
#include "Rendering/Core/RenderGraph/RGFrame.h"
#include "Rendering/Core/RenderGraph/RGReadbackRing.h"
#include "Rendering/Materials/Shader/ShaderMeta.h"

#include <cstdint>
#include <memory>

namespace GameEngine
{

/// A desktop overlay's input mask from its own frames: the composited window image reduced on the
/// GPU to a Platform::WindowInputMask (window_input_mask.comp) and read back without a stall, a
/// few frames after the frame that drew it. Given to Platform::Window::SetInputMask, it lets the
/// pointer reach the window where the window drew and pass to the desktop everywhere else.
class WindowInputMaskReadback
{
  public:
    /// The square of image pixels one cell of the mask covers.
    static constexpr uint32_t kCellSize = 4;

    /// window_input_mask.comp's uniform block (std140).
    struct ParamsGPU
    {
        uint32_t ImageSize[2];
        uint32_t Cells[2];
        uint32_t CellSize;
        uint32_t WordsPerRow;
        float AlphaThreshold;
        uint32_t Unused;
    };
    static_assert(sizeof(ParamsGPU) == 32, "ParamsGPU must match the std140 InputMaskParams");

    /// The uniform block that reduces a `width` x `height` image.
    static ParamsGPU MakeParams(uint32_t width, uint32_t height, float alphaThreshold);
    /// The workgroups that cover the cells of `params`.
    static void DispatchGroups(const ParamsGPU& params, uint32_t& outX, uint32_t& outY);
    /// The bytes of the mask `params` produces.
    static uint64_t MaskBytes(const ParamsGPU& params);

    WindowInputMaskReadback() = default;
    ~WindowInputMaskReadback();
    WindowInputMaskReadback(const WindowInputMaskReadback&) = delete;
    WindowInputMaskReadback& operator=(const WindowInputMaskReadback&) = delete;

    /// Declares, into `frame`, the pass that reduces `image` to a mask: a cell takes the pointer
    /// when a pixel in it is at least `alphaThreshold` opaque. Loads the kernel on first use.
    /// Declares nothing when the kernel cannot load (logged once), when `image` is invalid or
    /// multisampled, or when no ring slot is free.
    void Declare(Rendering::IDevice& device, Rendering::RenderGraph::RGFrame& frame,
                 Rendering::RenderGraph::RGTexture image, float alphaThreshold);
    /// After `frame` executed: stamps its mask with the submission's token, or drops the mask
    /// when the frame did not submit.
    void OnFrameExecuted(const Rendering::RenderGraph::RGFrame& frame, bool submitted,
                         const Rendering::IDevice::GpuSyncToken& token);
    /// The newest mask whose frame has finished on the GPU; false when none has finished since
    /// the last call.
    bool TryRead(Platform::WindowInputMask& out);
    /// Releases the kernel and the ring. Call with the device idle, before it is destroyed.
    void Shutdown();

  private:
    struct SlotPayload
    {
        uint32_t ImageWidth = 0;
        uint32_t ImageHeight = 0;
    };

    bool EnsureKernel(Rendering::IDevice& device);
    bool EnsureRing(Rendering::IDevice& device, uint64_t maskBytes);
    // Records the clear, the dispatch and the slot's resolve; false when nothing was dispatched.
    bool Record(Rendering::RenderGraph::RGContext& ctx, Rendering::RenderGraph::RGTexture image,
                Rendering::BufferHandle slot, const ParamsGPU& params, Rendering::BufferHandle paramsBuffer,
                uint64_t paramsOffset);
    // Drops every handle without destroying it: a device rebuild already freed them.
    void ForgetDeviceObjects();

    Rendering::IDevice* m_Device = nullptr;
    uint64_t m_DeviceGeneration = 0;
    bool m_KernelLoadAttempted = false;
    Rendering::ComputePipelineId m_Pipeline{};
    Rendering::DescriptorSetLayoutDesc m_Set0Layout{};
    std::unique_ptr<Rendering::ShaderMeta> m_Meta;
    Rendering::SamplerHandle m_Sampler{};
    Rendering::RenderGraph::RGReadbackRing<SlotPayload> m_Ring;
};

} // namespace GameEngine
