#pragma once

#include "Engine/Rendering/ViewReadbackUtils.h"
#include "Rendering/Core/Device.h"
#include "Rendering/Core/RenderGraph/RGFrame.h"
#include "Rendering/Passes/FinalizeContract.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>

namespace GameEngine
{

/// A desktop overlay whose swapchain cannot composite alpha (NVIDIA's Vulkan on Windows offers only
/// an opaque one), shown as a layered window instead (Platform::Window::PresentLayered): each frame's
/// composited image is encoded to 8-bit BGRA with its alpha and read back without a stall, and the
/// newest frame the GPU has finished becomes the window's layered image, a few frames late.
class WindowLayeredPresent
{
public:
    /// Frames declared but not yet read back; a frame past this many is not captured, so a slow
    /// readback costs frames on the desktop, never memory.
    static constexpr std::size_t kMaxPending = 3;

    /// Declares, into `frame`, the encode of `presentSrc` (the composite, before the terminal encode,
    /// in `input` space) to BGRA8 and its readback. Declares nothing when `presentSrc` is invalid or
    /// kMaxPending frames are already waiting.
    void Declare(Rendering::IDevice& device, Rendering::RenderGraph::RGFrame& frame,
                 Rendering::RenderGraph::RGTexture presentSrc, Rendering::Passes::FinalizeInputSpace input,
                 Rendering::TextureFormat presentedFormat, float debandThresholdLsb);

    /// The newest frame the GPU has finished since the last call: BGRA8, rows top-down and tightly
    /// packed, colour premultiplied by alpha (the overlay's frame keeps it so). Frames that can never
    /// finish (not submitted, or lost with a device rebuild) are dropped. False when none finished.
    bool TakeNewest(Rendering::ViewReadbackResult& out);

    /// Frames declared and not yet taken or dropped.
    std::size_t Pending() const { return m_Pending.size(); }

    /// Drops every pending readback. Call before the device is destroyed.
    void Shutdown() { m_Pending.clear(); }

private:
    std::deque<std::shared_ptr<Rendering::RGReadbackTicket>> m_Pending;
    std::uint64_t m_Declared = 0;
};

} // namespace GameEngine
