#pragma once

#include "Engine/Rendering/SortingLayers.h"

#include "Core/WindowInputRouter.h"
#include "Engine/Build/GameConfig.h"
#include "Engine/Rendering/AntiAliasingProjectSettings.h"
#include "Engine/Rendering/LodProjectSettings.h"
#include "Rendering/Camera/CameraTypes.h"
#include "Rendering/Core/Device.h"
#include "Rendering/Core/RenderGraph/RGWindowFrame.h"
#include "UI/UIScaleSettings.h"

#include <optional>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <chrono>
#include <memory>
#include <string>

namespace GameEngine {

namespace Platform { class Window; }
namespace ECS { class World; }
namespace Engine::Renderer {
class RenderDeviceContext;
class RenderServices;
enum class PipelineResolveFailure : uint8_t;
} // namespace Engine::Renderer
class Application;
class GameUIHost;
class RuntimeFrameReadback;
class WindowInputMaskReadback;
class WindowLayeredPresent;

/// The settings a RuntimeHost reads to bring up its window, its render device and its pipeline.
struct RuntimeHostDesc
{
    /// The window title, also the application name the render device reports.
    std::string Title;
    /// Applied to the window after it is created; Windowed leaves it as created.
    WindowMode Mode = WindowMode::Windowed;
    /// The window's client size at creation, in screen coordinates, and the render size the
    /// device starts at when the window reports no framebuffer yet.
    uint32_t WindowWidth = 1920;
    uint32_t WindowHeight = 1080;
    /// Presents in step with the display's refresh when true.
    bool VSync = true;
    /// Desktop overlay: the window and its swapchain composite alpha over the desktop, and the view clears
    /// to transparent and keeps its alpha once the platform grants it.
    bool Transparent = false;
    bool Decorated = true;
    bool Floating = false;
    bool MousePassthrough = false;
    /// With Transparent: the pointer reaches the window only where its frame is at least
    /// ClickThroughAlpha opaque and passes to the desktop elsewhere, following the frames a few
    /// frames behind. Needs the platform to composite the window's alpha.
    bool ClickThroughTransparent = false;
    float ClickThroughAlpha = 0.5f;
    /// The window's client-area position at creation; both unset lets the platform place it.
    std::optional<int32_t> PositionX;
    std::optional<int32_t> PositionY;
    /// Requests an HDR swapchain; the device falls back to SDR when the display has none.
    bool HdrEnabled = false;
    /// The HDR output encoding requested when HdrEnabled is set.
    Rendering::HdrOutputMode HdrMode = Rendering::HdrOutputMode::HDR10_PQ;
    /// The bit depth of an HDR swapchain.
    Rendering::HdrSwapchainBitDepth HdrBitDepth = Rendering::HdrSwapchainBitDepth::Bit10;
    /// The display the HDR output targets; -1 is the window's own monitor.
    int HdrTargetDisplay = -1;
    /// The mastering metadata an HDR swapchain reports to the display.
    Rendering::HdrStaticMetadata HdrMetadata{};
    /// Applied to the render services before any mesh registers.
    Rendering::LodProjectSettings LodSelection;
    /// The engine-wide anti-aliasing and render scale; per-camera overrides still win per view.
    Rendering::AntiAliasingProjectSettings RenderQuality;
    Rendering::SortingLayers SortingLayers = Rendering::SortingLayers::Defaults();
    /// Asset-relative path of the .rendergraph to render with; empty selects the engine's
    /// default pipeline.
    std::string RenderPipeline;
    /// The HUD's scale policy.
    UI::UIScaleSettings UIScale;
};

/// The two points where a RuntimeHost hands control back to its owner during a frame.
struct RuntimeHostHooks
{
    /// Called instead of rendering, every frame the render device is in the terminal Failed
    /// state. What a failed device means for the session (exit, save, report) is the owner's.
    std::function<void()> OnDeviceFailed;
    /// Called every rendered frame after the HUD composite and before the terminal encode to
    /// the window, with the composited image. Readbacks declared on the frame are stamped once
    /// the frame is submitted, like every readback the frame declares.
    std::function<void(RuntimeFrameReadback&)> OnFrameComposited;
};

/// The runtime's window and render frame: one window with the game's HUD as its play surface,
/// the render device context and the engine-managed rendering loop on it, the render pipeline,
/// and the render-graph frame that draws the primary world's active camera, composites the HUD
/// and presents.
///
/// The owner brings it up in order (InitWindow, InitRendering, LoadRenderPipeline), mounting
/// assets and loading native modules between the steps as it needs, loads its scene through
/// EngineCore's SceneLoader, calls Render once per application frame, and Shutdown before the
/// engine shuts down.
///
/// Under a headless application (ApplicationConfig::Headless) the same order brings up no
/// window, no render device and no pipeline: the engine's system schedule runs every frame
/// without render services, and Render does nothing.
class RuntimeHost
{
public:
    /// `application` drives the frames: its input system receives the window's input and its
    /// Tick runs when the window asks for a refresh. It must outlive the host.
    RuntimeHost(Application& application, RuntimeHostDesc desc, RuntimeHostHooks hooks);
    ~RuntimeHost();
    RuntimeHost(const RuntimeHost&) = delete;
    RuntimeHost& operator=(const RuntimeHost&) = delete;

    /// Creates the window, binds its input to the application's input system and the HUD, and
    /// applies the window mode. False when the window cannot be created. Headless: no window.
    bool InitWindow();
    /// Creates the render device and its render services on the window, enables the
    /// engine-managed rendering loop and applies the LOD selection and render quality settings.
    /// Requires InitWindow. Headless: no device; enables the engine's schedule without render
    /// services.
    bool InitRendering();
    /// Resolves and compiles the render pipeline. Call after every native module that registers
    /// pipeline node types is loaded. Returns PipelineResolveFailure::None on success; otherwise
    /// the reason, logged with the resolver's message, for the owner to state its own fix.
    /// Headless: None, with no pipeline.
    Engine::Renderer::PipelineResolveFailure LoadRenderPipeline();
    /// Adds the default camera to `world` when the world has no active camera, so that Render
    /// has a view. Call it after the scene is in the world.
    void EnsureCamera(ECS::World& world);
    /// Renders one frame of the primary world's active camera and presents it. `deltaTime` is
    /// the frame time the pipeline's temporal passes advance by, in seconds.
    /// Headless: does nothing.
    void Render(float deltaTime);
    /// Waits for the device, then releases the frame stream, the view, the HUD, the rendering
    /// loop, the render device and the window. Readbacks the owner still holds must be read or
    /// dropped before it: they cannot resolve after it.
    void Shutdown();

    /// Null before InitWindow, after Shutdown, and always when headless.
    Platform::Window* GetWindow() const { return m_Window.get(); }
    /// Null before InitRendering, after Shutdown, and always when headless.
    Engine::Renderer::RenderDeviceContext* GetRenderDeviceContext() const { return m_RenderCtx.get(); }
    /// The window's render-graph frame, for its per-pass GPU profiling. Null before the first
    /// rendered frame, after Shutdown, and always when headless.
    Rendering::RenderGraph::RGFrame* GetRenderGraphFrame() const { return m_RenderGraphStream.Frame.get(); }

private:
    // The window's play surface, resolved per event: the HUD host, and the
    // mapping that makes this window's pointer the HUD's. Empty until the first
    // rendered frame builds the host. No gameplay sink — with no chrome above
    // it, the game's own InputSystem ends the chain instead of sitting inside it.
    WindowInputRouterConfig::PlaySurface HudPlaySurface() const;
    // The immediate-mode frame for the window — pool imports for the view targets,
    // ImportBackbuffer, the spine, the HUD composite, the composite hook, the
    // terminal encode reading GetPipelineOutputRG, Execute, token stamps.
    void RenderFrameRG(Engine::Renderer::RenderServices& rs, Rendering::IDevice& device,
                       uint32_t w, uint32_t h, bool useBlackClear, float deltaTime);
    // Recreates the window's swapchain at a positive framebuffer size (the monitor-changed handler).
    void RecreateSwapchain(int width, int height);
    // Recreates it only when the framebuffer size differs from the swapchain's (the
    // framebuffer-size handler).
    void FollowFramebufferSize(int width, int height);

    Application& m_Application;
    RuntimeHostDesc m_Desc;
    RuntimeHostHooks m_Hooks;

    std::unique_ptr<Platform::Window> m_Window;
    std::unique_ptr<Engine::Renderer::RenderDeviceContext> m_RenderCtx;

    // Camera / view state
    Rendering::CameraId m_CameraId{0};
    Rendering::ViewId m_ViewId{0};
    // Per-view resolved AA sample count (camera override folded against the
    // engine default), published by the camera block for target creation.
    uint32_t m_ViewSampleCount = 1;

    // The render-graph frame stream of the window, built on first render.
    Rendering::RenderGraph::RGWindowFrame m_RenderGraphStream;
    uint64_t m_RGFrameIndex = 0;
    // GE_RG_DIAG=1: a pass dump and per-pass GPU timings on stderr. Read once per host.
    bool m_RenderGraphDiagnostics = false;
    // The missing-output error is logged once per host.
    bool m_WarnedNoOutput = false;
    // The missing-camera warning is logged once, and again only after a camera was found.
    bool m_WarnedNoCamera = false;

    // ClickThroughTransparent: the window's input mask, reduced from each composited frame.
    // The warning that the window's alpha does not composite is logged once.
    std::unique_ptr<WindowInputMaskReadback> m_InputMask;
    bool m_WarnedClickThroughOpaque = false;
    // A transparent window whose swapchain composites no alpha, shown as a layered window (Windows).
    std::unique_ptr<WindowLayeredPresent> m_LayeredPresent;
    bool m_LayeredFrame = false;
    bool m_WarnedLayeredPresent = false;
    bool m_LayeredShown = false;
    // Windows, transparent window: the swapchain presents into this hidden window instead, so its
    // opaque frames never cover the layered image on the desktop. Null everywhere else (and if it
    // could not be made, when the window's own swapchain is used as before).
    std::unique_ptr<Platform::Window> m_RenderWindow;
    // The window was created hidden and shows with its first layered frame, so the desktop never
    // sees it before it has an image (a black square while the first frame's pipelines compile).
    bool m_ShowWithFirstLayeredFrame = false;
    // When the last frame of the hidden render window ended: its swapchain may not wait for the
    // display, and then the desktop compositor paces the frames.
    std::chrono::steady_clock::time_point m_LastLayeredFrameEnd{};
    // Layered images in a row whose size was not the window's (one read back before a resize).
    uint32_t m_LayeredSizeMismatches = 0;

    // Game UI host: composites UIDocument entities over FinalColor before the
    // terminal encode — the runtime HUD. Lazy-created on first render.
    std::unique_ptr<GameUIHost> m_GameUI;
    bool m_IncludeUIInPostProcessing = false;
    std::shared_ptr<uint8_t> m_UiPostProcessLifetime = std::make_shared<uint8_t>(0);
    uint64_t m_UiCompositedFrame = ~uint64_t{0};
};

} // namespace GameEngine
