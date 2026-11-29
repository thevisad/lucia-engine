#include <gtest/gtest.h>

#include "Rendering/Core/Device.h"
#include "Source/Vulkan/VulkanDevice/PhysicalDeviceChoice.h"

#if defined(HAVE_GLFW)
#include <GLFW/glfw3.h>
#if defined(__linux__)
#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>
#include <X11/Xutil.h>
#endif
#endif

#include <memory>

using namespace GameEngine::Rendering;

// Desktop-overlay window targets.
//
// A window created with GLFW_TRANSPARENT_FRAMEBUFFER and no client API, presented by a device created
// with DeviceDesc::transparentWindowTargets, composites its alpha over whatever is behind it. Two
// layers decide that, and each test pins one:
//   - the window system: on X11 the window needs a 32-bit visual (GLFW chose one only for GLX and
//     EGL contexts until the glfw3 overlay's 0003 patch);
//   - the swapchain: its composite alpha must be pre- or post-multiplied, and its format must keep
//     8 alpha bits (the 10-bit SDR formats carry 2).
// The windows are hidden: nothing appears on the desktop, and only the visual and the swapchain
// are read. Windows and macOS have no transparent window path yet; their tests skip with that reason.

namespace
{
#if defined(HAVE_GLFW)
GLFWwindow* CreateHiddenWindow(bool transparent)
{
    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_TRANSPARENT_FRAMEBUFFER, transparent ? GLFW_TRUE : GLFW_FALSE);
    return glfwCreateWindow(256, 256, transparent ? "TransparentTarget" : "OpaqueTarget", nullptr, nullptr);
}

std::unique_ptr<IDevice> CreateVulkanDevice(bool transparentTargets)
{
    DeviceDesc desc{};
    desc.preferredAPI = GraphicsAPI::Vulkan;
    desc.transparentWindowTargets = transparentTargets;
    auto dev = DeviceFactory::CreateDevice(desc);
    if (!dev || !dev->Initialize(desc))
        return nullptr;
    return dev;
}

bool KeepsEightAlphaBits(TextureFormat format)
{
    return format == TextureFormat::RGBA8_UNORM || format == TextureFormat::RGBA8_SRGB ||
           format == TextureFormat::BGRA8_UNORM || format == TextureFormat::BGRA8_SRGB;
}

#if defined(__linux__)
int X11VisualDepth(GLFWwindow* window)
{
    XWindowAttributes attributes{};
    if (!XGetWindowAttributes(glfwGetX11Display(), glfwGetX11Window(window), &attributes))
        return 0;
    return attributes.depth;
}

bool ServerHasAlphaVisual()
{
    Display* display = glfwGetX11Display();
    XVisualInfo info{};
    return XMatchVisualInfo(display, DefaultScreen(display), 32, TrueColor, &info) != 0;
}
#endif

// Starts GLFW on a session that can show a transparent window, or returns why it cannot.
const char* StartTransparentCapableSession()
{
    if (glfwInit() != GLFW_TRUE)
        return "GLFW cannot start: this session has no display";
#if defined(__linux__)
    if (glfwGetPlatform() != GLFW_PLATFORM_X11)
        return "Not an X11 session; Lucia's GLFW is built for X11 only";
    if (!ServerHasAlphaVisual())
        return "The X server offers no 32-bit TrueColor visual";
    return nullptr;
#else
    return "Transparent window targets are implemented for X11 only";
#endif
}
#endif
} // namespace

TEST(WindowTargetTransparency, TransparentWindowWithoutClientApiGetsAnAlphaVisual)
{
#if !defined(HAVE_GLFW)
    GTEST_SKIP() << "GLFW not available on this build agent";
#else
    if (const char* reason = StartTransparentCapableSession())
    {
        glfwTerminate();
        GTEST_SKIP() << reason;
    }
#if defined(__linux__)
    GLFWwindow* opaque = CreateHiddenWindow(false);
    GLFWwindow* transparent = CreateHiddenWindow(true);
    ASSERT_NE(opaque, nullptr);
    ASSERT_NE(transparent, nullptr);

    Display* display = glfwGetX11Display();
    EXPECT_EQ(X11VisualDepth(transparent), 32);
    EXPECT_EQ(X11VisualDepth(opaque), DefaultDepth(display, DefaultScreen(display)));

    glfwDestroyWindow(transparent);
    glfwDestroyWindow(opaque);
#endif
    glfwTerminate();
#endif
}

TEST(WindowTargetTransparency, OpaqueWindowOnDefaultDevicePresentsOpaque)
{
#if !defined(HAVE_GLFW)
    GTEST_SKIP() << "GLFW not available on this build agent";
#else
    if (const char* reason = StartTransparentCapableSession())
    {
        glfwTerminate();
        GTEST_SKIP() << reason;
    }
    // An opaque window on a device that never asked for transparency. (A transparent window is no test
    // of the device's preference: Mesa's X11 surfaces offer no OPAQUE mode for a 32-bit visual, so the
    // window's visual alone makes it composited. That is why the window and the device are always
    // configured together.)
    GLFWwindow* window = CreateHiddenWindow(false);
    ASSERT_NE(window, nullptr);
    auto dev = CreateVulkanDevice(false);
    if (!dev)
    {
        glfwDestroyWindow(window);
        glfwTerminate();
        GTEST_SKIP() << "No Vulkan device available on this agent";
    }

    WindowTargetHandle target{};
    ASSERT_TRUE(dev->CreateAndActivateWindowTarget(window, 256, 256, &target));
    EXPECT_FALSE(dev->IsWindowTargetAlphaComposited());

    EXPECT_TRUE(dev->DestroyWindowTarget(target));
    dev.reset();
    glfwDestroyWindow(window);
    glfwTerminate();
#endif
}

TEST(WindowTargetTransparency, TransparentDeviceCompositesTheWindowsAlphaWithEightAlphaBits)
{
#if !defined(HAVE_GLFW)
    GTEST_SKIP() << "GLFW not available on this build agent";
#else
    if (const char* reason = StartTransparentCapableSession())
    {
        glfwTerminate();
        GTEST_SKIP() << reason;
    }
    GLFWwindow* window = CreateHiddenWindow(true);
    ASSERT_NE(window, nullptr);
    auto dev = CreateVulkanDevice(true);
    if (!dev)
    {
        glfwDestroyWindow(window);
        glfwTerminate();
        GTEST_SKIP() << "No Vulkan device available on this agent";
    }

    WindowTargetHandle target{};
    ASSERT_TRUE(dev->CreateAndActivateWindowTarget(window, 256, 256, &target));
    EXPECT_TRUE(dev->IsWindowTargetAlphaComposited());
    EXPECT_TRUE(KeepsEightAlphaBits(dev->GetWindowTargetSwapchainFormat(target)));

    EXPECT_TRUE(dev->DestroyWindowTarget(target));
    dev.reset();
    glfwDestroyWindow(window);
    glfwTerminate();
#endif
}

// Device choice for a transparent window target (PhysicalDeviceChoice.h). Pure: no GPU or display.
namespace
{
using GameEngine::Rendering::ChoosePhysicalDevice;
using GameEngine::Rendering::GpuKind;
using GameEngine::Rendering::PhysicalDeviceCandidate;
} // namespace

TEST(WindowTargetTransparency, AHybridLaptopPresentsATransparentWindowFromItsIntegratedGpu)
{
    // blastoise under X11: NVIDIA's surface offers only OPAQUE, Mesa's Intel surface PRE_MULTIPLIED, and the
    // loader also lists Mesa's software rasterizer.
    const PhysicalDeviceCandidate devices[] = {{GpuKind::Discrete, false}, {GpuKind::Integrated, true}, {GpuKind::Cpu, true}};
    EXPECT_EQ(ChoosePhysicalDevice(devices, true), 1u);
    EXPECT_EQ(ChoosePhysicalDevice(devices, false), 0u); // without the wish, the discrete GPU as before
}

TEST(WindowTargetTransparency, ADiscreteGpuThatPresentsCompositedAlphaWins)
{
    const PhysicalDeviceCandidate devices[] = {{GpuKind::Integrated, true}, {GpuKind::Discrete, true}};
    EXPECT_EQ(ChoosePhysicalDevice(devices, true), 1u);
}

TEST(WindowTargetTransparency, ASoftwareRasterizerIsNeverChosenForTransparency)
{
    // An NVIDIA-only machine with Mesa installed: only the CPU device presents alpha. Rendering a desktop
    // companion in software is not worth it: the discrete GPU is kept and the window presents opaque.
    const PhysicalDeviceCandidate devices[] = {{GpuKind::Cpu, true}, {GpuKind::Discrete, false}};
    EXPECT_EQ(ChoosePhysicalDevice(devices, true), 1u);
}

TEST(WindowTargetTransparency, WithoutACapableGpuTheUsualChoiceStands)
{
    const PhysicalDeviceCandidate integratedFirst[] = {{GpuKind::Integrated, false}, {GpuKind::Discrete, false}};
    EXPECT_EQ(ChoosePhysicalDevice(integratedFirst, true), 1u);
    const PhysicalDeviceCandidate noDiscrete[] = {{GpuKind::Cpu, false}, {GpuKind::Integrated, false}};
    EXPECT_EQ(ChoosePhysicalDevice(noDiscrete, true), 0u); // the first device, as before
}
