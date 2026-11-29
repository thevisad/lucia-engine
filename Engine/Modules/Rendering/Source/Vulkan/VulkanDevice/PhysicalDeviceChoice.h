#pragma once

#include <cstddef>
#include <span>

namespace GameEngine::Rendering
{

/// What kind of adapter a physical device is, as the choice below ranks it.
enum class GpuKind
{
    Discrete,
    Integrated,
    Virtual,
    Cpu,
    Other,
};

/// One enumerated physical device, as the device choice sees it.
struct PhysicalDeviceCandidate
{
    GpuKind Kind = GpuKind::Other;
    /// The device can present the host's window with pre- or post-multiplied composite alpha.
    bool PresentsCompositedAlpha = false;
};

/// The index of the device to use. Without `wantCompositedAlpha`: the first discrete GPU, else the
/// first device. With it (a transparent window target): the first discrete GPU that presents composited
/// alpha, then an integrated one, then a virtual one; a CPU device is never chosen for it, and when no
/// GPU presents composited alpha the rule without the wish applies (the window then presents opaque).
/// On a hybrid laptop under X11 this picks the integrated GPU: NVIDIA's surfaces there offer only
/// OPAQUE composite alpha while Mesa's offer PRE_MULTIPLIED.
inline std::size_t ChoosePhysicalDevice(std::span<const PhysicalDeviceCandidate> candidates, bool wantCompositedAlpha)
{
    if (wantCompositedAlpha)
    {
        for (const GpuKind kind : {GpuKind::Discrete, GpuKind::Integrated, GpuKind::Virtual})
        {
            for (std::size_t i = 0; i < candidates.size(); ++i)
            {
                if (candidates[i].Kind == kind && candidates[i].PresentsCompositedAlpha)
                    return i;
            }
        }
    }
    for (std::size_t i = 0; i < candidates.size(); ++i)
    {
        if (candidates[i].Kind == GpuKind::Discrete)
            return i;
    }
    return 0;
}

} // namespace GameEngine::Rendering
