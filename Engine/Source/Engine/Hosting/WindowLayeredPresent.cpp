// A desktop overlay shown as a layered window (WindowLayeredPresent.h): the composite encoded to
// BGRA8 with its alpha and read back without a stall.

#include "Engine/Hosting/WindowLayeredPresent.h"

#include "Rendering/Passes/SRGBEncodePass.h"
#include "Rendering/Passes/TemporalDither.h"

namespace GameEngine
{

void WindowLayeredPresent::Declare(Rendering::IDevice& device, Rendering::RenderGraph::RGFrame& frame,
                                   Rendering::RenderGraph::RGTexture presentSrc,
                                   Rendering::Passes::FinalizeInputSpace input,
                                   Rendering::TextureFormat presentedFormat, float debandThresholdLsb)
{
    if (!presentSrc.IsValid() || m_Pending.size() >= kMaxPending)
        return;

    // The target takes the source's extent: the window shows the frame pixel for pixel.
    const auto& srcDesc = frame.Graph().ResourceDesc(presentSrc.Id);
    Rendering::TextureDesc desc{};
    desc.width = srcDesc.Width;
    desc.height = srcDesc.Height;
    desc.depth = 1;
    desc.mipLevels = 1;
    desc.arrayLayers = 1;
    desc.sampleCount = 1;
    desc.format = static_cast<uint32_t>(Rendering::TextureFormat::BGRA8_UNORM);
    desc.usage = static_cast<uint32_t>(Rendering::TextureUsage::RenderTarget) |
                 static_cast<uint32_t>(Rendering::TextureUsage::ShaderResource);
    desc.debugName = "RuntimeHost.LayeredFrame";
    const auto dst = frame.CreateTexture("RuntimeHost.LayeredFrame", desc);
    if (!dst.IsValid())
        return;

    // The same encode the Player's movie capture takes: 8-bit whatever the swapchain runs at, with the
    // quantization step owned by the shared decision in SRGBEncodePass.h. The encode keeps alpha.
    const auto quantizer = Rendering::Passes::SelectTransferQuantizer(
        input == Rendering::Passes::FinalizeInputSpace::EncodedSrgb, presentedFormat,
        Rendering::TextureFormat::BGRA8_UNORM);
    const bool ownsStep = quantizer != Rendering::Passes::FinalizeQuantizer::None;
    if (!Rendering::Passes::AddSRGBEncodePassRG(
             frame, presentSrc, dst,
             {.InputSpace = input,
              .Quantizer = quantizer,
              .VolumeDebandThresholdLsb = ownsStep ? debandThresholdLsb : 0.0f,
              .DitherPhase = Rendering::Passes::ScreenDitherPhase(m_Declared)},
             "RuntimeHost.LayeredEncode")
             .IsValid())
    {
        return;
    }
    if (auto ticket = Rendering::RequestTextureReadbackRG(&device, frame, dst, "RuntimeHost.LayeredFrame"))
    {
        m_Pending.push_back(std::move(ticket));
        ++m_Declared;
    }
}

bool WindowLayeredPresent::TakeNewest(Rendering::ViewReadbackResult& out)
{
    // Every pending ticket was declared in an earlier frame, which has executed: one that is not
    // stamped was not submitted and never resolves.
    bool found = false;
    while (!m_Pending.empty())
    {
        Rendering::RGReadbackTicket& ticket = *m_Pending.front();
        if (!ticket.IsStamped() || ticket.IsConsumed())
        {
            m_Pending.pop_front();
            continue;
        }
        Rendering::ViewReadbackResult result;
        if (ticket.TryGet(result))
        {
            out = std::move(result);
            found = true;
            m_Pending.pop_front();
            continue;
        }
        // Not finished on the GPU yet (later frames finish later), or lost with a device rebuild,
        // which TryGet reports by consuming the ticket.
        if (ticket.IsConsumed())
        {
            m_Pending.pop_front();
            continue;
        }
        break;
    }
    return found;
}

} // namespace GameEngine
