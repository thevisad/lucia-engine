#pragma once

#include "Platform/WindowInputMask.h"

#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// Forward declare GLFW types to avoid exposing GLFW in public headers
struct GLFWwindow;
struct GLFWcursor;
#if defined(GE_PLATFORM_MOBILE)
union SDL_Event;
#endif

namespace GameEngine
{
namespace Platform
{

struct WindowDesc
{
    std::string Title;
    int Width = 0;
    int Height = 0;
    GLFWwindow* Share = nullptr;
    std::string ClassName;

    // When true, the window is created with WS_EX_TOOLWINDOW applied before
    // it becomes visible, preventing shell zone managers (e.g. FancyZones)
    // from intercepting it. No-op on non-Windows platforms.
    bool ToolWindow = false;

    // Defer visibility until Show() to avoid a flash before the first frame.
    // Wayland configures the window at creation and displays it on first presentation.
    bool StartHidden = false;

    // Request that the platform opens the window in its maximized state.
    bool StartMaximized = false;

    // Per-pixel alpha: the framebuffer's alpha composites the window over the desktop.
    // Takes effect only when the compositor supports it (IsFramebufferTransparent() reports
    // the result), and the render device must create the window's swapchain for a transparent
    // target. Chosen at creation: X11 picks the window's visual then.
    bool Transparent = false;

    // Window manager decorations (title bar and border) from the first frame.
    bool Decorated = true;

    // Stays above normal windows from the first frame.
    bool Floating = false;

    // Clicks and the cursor pass through the whole window to whatever is beneath it.
    // SetMousePassthrough changes it at runtime.
    bool MousePassthrough = false;

    // The client area's screen position at creation; unset lets the platform place the window.
    // Both coordinates must be set for either to apply.
    std::optional<int> PositionX;
    std::optional<int> PositionY;
};

/// Call every member on the main thread: GLFW and the web canvas need it.
class Window
{
  public:
    using MouseMoveHandler = std::function<void(float x, float y)>;
    using MouseButtonHandler = std::function<void(int button, bool pressed, int mods)>;
    using CursorEnterHandler = std::function<void(bool entered)>; // true when cursor enters window, false on leave
    using FocusHandler = std::function<void(bool focused)>;
    using CharHandler = std::function<void(unsigned int codepoint)>;
    using KeyHandler = std::function<void(int key, int action, int mods)>;
    using PositionHandler = std::function<void(int x, int y)>;
    using RefreshHandler = std::function<void()>;
    using FramebufferSizeHandler = std::function<void(int width, int height)>;
    using MonitorChangedHandler = std::function<void(int monitorIndex)>;
    using ScrollHandler = std::function<void(float dx, float dy, int mods)>;
    using FileDropHandler = std::function<void(const std::vector<std::filesystem::path>& paths)>;
    using TitleBarRightClickHandler = std::function<void(int screenX, int screenY)>;
    /// Invoked when the user requests window close (X button, Cmd+Q path, Alt+F4, etc.).
    /// Return **true** to **cancel** the close ( GLFW close flag is cleared).
    /// Return **false** to allow the platform default (window will close normally).
    using CloseRequestedHandler = std::function<bool()>;

    Window() = default;
    ~Window();

    // Create a window (no graphics context) suitable for external rendering APIs.
    bool Create(const WindowDesc& desc);
    void Destroy();

    // Native handle for swapchain/surface creation
    void* GetNativeHandle() const;     // returns GLFWwindow*
    GLFWwindow* GetGLFWHandle() const; // convenience
    // Native parent for editor views (NSWindow, HWND, or X11 window ID).
    void* GetNativeViewHost() const;

    // Window queries
    void GetFramebufferSize(int& outWidth, int& outHeight) const;   // pixels
    void GetWindowSize(int& outWidth, int& outHeight) const;        // screen coords (DIP)
    void SetWindowSize(int width, int height);                      // screen coords (DIP)
    bool IsFocused() const;
    bool IsKeyPressed(int key) const;
    void GetContentScale(float& outScaleX, float& outScaleY) const; // scale = framebuffer / window (cursor-to-pixel ratio)
    // UI content scale (physical px per CSS logical px), pushed by the UI layer.
    // Used by native popups (context menus) to map UI-logical coordinates to
    // window-client coordinates. Zero means "unset; treat UI coords as client coords."
    void SetUiContentScale(float scale) { m_UiContentScale = scale; }
    float GetUiContentScale() const { return m_UiContentScale; }
    // GLFW client-area cursor position (same space as the values delivered to the mouse-move handler).
    void GetCursorClientPosition(float& outX, float& outY) const;
    bool ShouldClose() const;
    void RequestClose();
    void SetTitle(const std::string& title);
    // Last title passed to SetTitle (cached — glfw has no getter). Empty until first set.
    const std::string& GetTitle() const { return m_CurrentTitle; }

    // Positioning and focus
    void GetPosition(int& outX, int& outY) const;
    void SetPosition(int x, int y);
    void GetFrameSize(int& left, int& top, int& right, int& bottom) const;
    void Focus();
    void Show();
    void Hide();

    // Window ownership/chrome
    void SetOwnedBy(Window* owner);    // no-op on non-Windows
    void SetDecorated(bool decorated); // wraps glfwSetWindowAttrib(GLFW_DECORATED,...)
    void SetResizable(bool resizable); // wraps glfwSetWindowAttrib(GLFW_RESIZABLE,...)

    // Clicks and the cursor pass through the whole window while enabled
    // (wraps glfwSetWindowAttrib(GLFW_MOUSE_PASSTHROUGH,...)), whatever the input mask.
    void SetMousePassthrough(bool passthrough);
    bool IsMousePassthrough() const;

    // The pointer reaches the window only over the mask's set cells; elsewhere clicks and the
    // cursor pass to whatever is beneath it. X11 makes the mask the window's input shape. Windows
    // and macOS have no input shape, so PollEvents lets the pointer through while the cursor is
    // over a clear cell and no mouse button pressed on the window is still held. An empty mask
    // gives the whole window back the pointer. Setting the mask it already has does nothing.
    void SetInputMask(WindowInputMask mask);
    const WindowInputMask& GetInputMask() const { return m_InputMask; }

    // True when the window was created Transparent and the platform composites its alpha.
    bool IsFramebufferTransparent() const;

    // A transparent window whose swapchain cannot composite alpha (NVIDIA's Vulkan on Windows offers
    // only an opaque one) can still show its frames over the desktop as a layered window: the image is
    // given to the platform, which composites it with its alpha and lets the pointer through wherever
    // alpha is 0. Only Windows has it.
    static bool SupportsLayeredPresentation();
    // Shows `pixels` as the window's layered image from now on: rows top-down, `rowPitch` bytes apart,
    // four bytes a pixel in B, G, R, A order, the colour premultiplied by alpha. The window takes the
    // image's size. A swapchain presenting into the same window can still cover the image (a driver
    // that presents through DXGI flips its opaque frames over it), so the owner presents its swapchain
    // into another, hidden window. False where the platform has no layered windows or the call fails.
    bool PresentLayered(const std::uint8_t* pixels, std::uint32_t width, std::uint32_t height, std::size_t rowPitch);
    // Waits until the desktop compositor has drawn its next frame (DwmFlush on Windows), which paces
    // layered images to the display. False, at once, where there is no compositor to wait for.
    static bool WaitForCompositor();

    // Windows-specific: make the window use a smaller tool-window nonclient style
    // (no-op on non-Windows platforms). Typically removes taskbar button and uses
    // a reduced-height caption, which is suitable for secondary/floating windows.
    void SetToolWindowStyle(bool enable);

    // Windows-specific: toggle whether this window shows in the taskbar (no-op elsewhere)
    void SetShowInTaskbar(bool show);

    // Keep window always on top of other windows (cross-platform)
    void SetAlwaysOnTop(bool enable);
    bool IsAlwaysOnTop() const { return m_AlwaysOnTop; }

    // Set window icon from RGBA pixel data. On Windows/macOS the embedded resource
    // icon is typically used, but this is needed for Linux where icons cannot be
    // embedded in ELF executables. Pass nullptr to reset to default.
    // Pixels must be RGBA 32-bit (4 bytes per pixel), row-major, top-to-bottom.
    void SetIcon(const unsigned char* pixels, int width, int height);

    // Input handlers (optional)
    void SetMouseMoveHandler(MouseMoveHandler h) { m_MouseMove = std::move(h); }
    void SetMouseButtonHandler(MouseButtonHandler h) { m_MouseButton = std::move(h); }
    void SetCursorEnterHandler(CursorEnterHandler h) { m_CursorEnter = std::move(h); }
    void SetFocusHandler(FocusHandler h) { m_Focus = std::move(h); }
    void SetCharHandler(CharHandler h) { m_Char = std::move(h); }
    void SetKeyHandler(KeyHandler h) { m_Key = std::move(h); }
    void SetPositionHandler(PositionHandler h) { m_Position = std::move(h); }
    // Dispatched during PollEvents when the OS requests repaint or changes framebuffer size.
    void SetRefreshHandler(RefreshHandler h) { m_Refresh = std::move(h); }
    void SetFramebufferSizeHandler(FramebufferSizeHandler h) { m_FramebufferSize = std::move(h); }
    void SetMonitorChangedHandler(MonitorChangedHandler h) { m_MonitorChanged = std::move(h); }
    void SetScrollHandler(ScrollHandler h) { m_Scroll = std::move(h); }
    void SetFileDropHandler(FileDropHandler h) { m_FileDrop = std::move(h); }
    // Fires when fullscreen state actually transitions. Only the web target
    // fires it today: there the browser owns the state (a request can be
    // deferred or denied, and Esc exits without consulting the engine), so
    // app chrome tracking fullscreen must follow this, not its own toggle.
    using FullscreenChangedHandler = std::function<void(bool isFullscreen)>;
    void SetFullscreenChangedHandler(FullscreenChangedHandler h)
    {
        m_FullscreenChangedHandler = std::move(h);
    }
#if defined(__EMSCRIPTEN__)
    // Called from the browser fullscreenchange event thunk.
    void NotifyWebFullscreenChanged(bool isFullscreen);
    /// Device pixels per CSS pixel of the canvas's drawing buffer: the drawing buffer is the
    /// canvas's CSS size times `ratio`. 0 follows the browser's devicePixelRatio. A page
    /// lowers it to cap the drawing buffer (a phone's devicePixelRatio of 2.6 over a full
    /// screen is over two megapixels).
    void SetWebPixelRatio(double ratio);
#endif
    void SetTitleBarRightClickHandler(TitleBarRightClickHandler h);

    /// Optional hook to intercept close (e.g. unsaved-document prompts).
    /// If unset, GLFW's default behavior applies.
    void SetCloseRequestedHandler(CloseRequestedHandler h) { m_CloseRequestedHandler = std::move(h); }
    void FireTitleBarRightClick(int screenX, int screenY);

    // User pointer for client (separate from the GLFW user pointer used internally)
    void SetUserPointer(void* p) { m_UserPtr = p; }
    void* GetUserPointer() const { return m_UserPtr; }

    /// Process-wide: when false, no window takes the keyboard focus or brings the application
    /// to the foreground, at creation, at Show() or through Focus(). Set it before Initialize()
    /// and before the first window is created. Automation sessions use it so that they never
    /// take the user's input. On macOS the application also gives back an activation that a
    /// different process starts: it hides, and its windows come back without activation.
    static void SetTakesFocus(bool takesFocus);

    // Global event pump
    static bool Initialize();
    static void PollEvents();
#if defined(__APPLE__) && !defined(GE_PLATFORM_MOBILE)
    /// Let AppKit service its run loop while waiting for input on the next event poll only.
    static void WaitOnNextEventPoll(double timeoutSeconds);
#endif
    static void Terminate();

    // Global cursor helpers (best-effort cross-platform; fully implemented on Win32)
    static void GetCursorScreenPosition(int& outX, int& outY);
    static bool IsLeftMouseButtonDown();
    static bool IsOptionKeyDown();
    /// Returns the modifiers physically held at the OS level using GLFW_MOD_* bits.
    /// Unlike IsKeyPressed(), this is not limited to key events reported to one window.
    static int GetModifierKeyMask();

    // Screen color sampling: returns ARGB (0xAARRGGBB) at given screen coordinates.
    // Best-effort cross-platform; returns 0 on unsupported platforms.
    static uint32_t GetScreenPixelColor(int screenX, int screenY);

    // Global click monitoring for eyedropper-style tools.
    // Callback receives screen coordinates when user clicks anywhere on screen.
    // Only one global monitor can be active at a time.
    using GlobalClickCallback = std::function<void(int screenX, int screenY)>;
    static void StartGlobalClickMonitor(GlobalClickCallback callback);
    static void StopGlobalClickMonitor();

    // Global mouse move monitoring for live preview (e.g., eyedropper)
    using GlobalMoveCallback = std::function<void(int screenX, int screenY)>;
    static void StartGlobalMoveMonitor(GlobalMoveCallback callback);
    static void StopGlobalMoveMonitor();

    // Global cursor for eyedropper mode (cursor persists even outside app windows)
    static void PushGlobalCrosshairCursor();
    static void PopGlobalCursor();

    // Cursor appearance
    enum class CursorType
    {
        Arrow,
        IBeam,
        Crosshair,
        Hand,
        HResize,
        VResize,
        NorthwestSoutheastResize,
        Move,
        NotAllowed,
        Grab,
        Grabbing,
        Hidden
    };
    void SetCursor(CursorType type);
    void ResetCursor(); // restore default arrow

    // What a locked cursor reports as it moves.
    enum class LockedCursorMotion
    {
        // Raw, unaccelerated device counts where the platform offers them
        // (Windows, X11), otherwise the cursor's own motion. For a game that
        // steers a camera with the mouse.
        Raw,
        // The cursor's own accelerated motion in window coordinates, the same
        // motion an unlocked drag sees. For a UI drag that must not change feel
        // when the lock begins.
        Accelerated,
    };

    // Hides the cursor and holds it in this window: moves arrive as positions without bound, and
    // UnlockCursor shows the cursor again where the lock began. Locking a locked window changes only
    // its motion. The browser build does not lock.
    void LockCursor(LockedCursorMotion motion);
    void UnlockCursor();
    bool IsCursorLocked() const { return m_CursorLocked; }

    // True fullscreen toggle backed by glfwSetWindowMonitor.
    void SetFullscreen(bool enable);
    bool IsFullscreen() const { return m_IsFullscreen; }
    int GetActiveMonitorIndex() const { return m_LastMonitorIndex; }

  private:
    static Window* FromGLFW(GLFWwindow* win);
    static void CursorPosThunk(GLFWwindow* win, double x, double y);
    static void CursorEnterThunk(GLFWwindow* win, int entered);
    static void FocusThunk(GLFWwindow* win, int focused);
    static void ScrollThunk(GLFWwindow* win, double xoff, double yoff);
    static void MouseButtonThunk(GLFWwindow* win, int button, int action, int mods);
    static void CharThunk(GLFWwindow* win, unsigned int codepoint);
    static void KeyThunk(GLFWwindow* win, int key, int scancode, int action, int mods);
    static void WindowPosThunk(GLFWwindow* win, int x, int y);
    static void RefreshThunk(GLFWwindow* win);
    static void PollGlobalMouseMonitors();
    static void FramebufferSizeThunk(GLFWwindow* win, int width, int height);
    static void CloseThunk(GLFWwindow* win);
    static void DropThunk(GLFWwindow* win, int count, const char** paths);
    void CheckMonitorChanged();
    // Gives the platform the window's input region: the whole window, the input mask or nothing.
    void ApplyInputRegion();
    // Without an input shape: lets the pointer through while the cursor is over a clear cell.
    void FollowCursorOverInputMask();
#if defined(__EMSCRIPTEN__)
    void ApplyWebDragCursor();
    static std::filesystem::path ResolveWebDroppedPath(std::filesystem::path path);
#endif

    GLFWwindow* m_Handle = nullptr;
#if defined(GE_PLATFORM_MOBILE)
    void* m_MobileHandle = nullptr;
    bool m_MobileShouldClose = false;
    bool m_MobilePointerDown = false;
    uint64_t m_MobileFinger = 0;
    static void DispatchMobileEvent(const SDL_Event& event);
#endif
    void* m_UserPtr = nullptr;
    struct GLFWcursor* m_Cursor = nullptr; // custom cursor (if set)
    bool m_CursorLocked = false;
    bool m_CursorHidden = false;
    float m_UiContentScale = 0.0f;         // 0 = unset; otherwise pushed by UI layer

    // Fullscreen bookkeeping for SetFullscreen.
    bool m_IsFullscreen = false;
    bool m_AlwaysOnTop = false;

    // Pointer input: the passthrough the owner asked for, the input mask, and, where the
    // platform has no input shape, whether the mask lets the pointer through right now.
    bool m_MousePassthrough = false;
    WindowInputMask m_InputMask;
    bool m_InputMaskPassesPointer = false;
    // The layered image's memory device context and bitmap (PresentLayered, Windows only); Destroy frees it.
    struct LayeredSurface;
    LayeredSurface* m_Layered = nullptr;
#if !defined(__EMSCRIPTEN__)
    // The windowed rectangle that leaving fullscreen restores; the browser's Fullscreen API keeps its own.
    int m_WindowedX = 0;
    int m_WindowedY = 0;
    int m_WindowedW = 0;
    int m_WindowedH = 0;
#endif
    int m_LastMonitorIndex = -1;

    MouseMoveHandler m_MouseMove;
    MouseButtonHandler m_MouseButton;
    CursorEnterHandler m_CursorEnter;
    FocusHandler m_Focus;
    CharHandler m_Char;
    KeyHandler m_Key;
    PositionHandler m_Position;
    RefreshHandler m_Refresh;
    FramebufferSizeHandler m_FramebufferSize;
    MonitorChangedHandler m_MonitorChanged;
    ScrollHandler m_Scroll;
    FileDropHandler m_FileDrop;
    FullscreenChangedHandler m_FullscreenChangedHandler;
    TitleBarRightClickHandler m_TitleBarRightClick;
    CloseRequestedHandler m_CloseRequestedHandler;
#if defined(__APPLE__)
    void* m_TitleBarRightClickMonitor = nullptr; // the NSEvent monitor of title bar right clicks
#endif
    std::string m_CurrentTitle;                  // cached last SetTitle value (glfw has no getter)
#if defined(__EMSCRIPTEN__)
    // HTML5 file drags do not emit GLFW mousemove. Last dragover/drop client
    // position is used until a real cursor event arrives.
    bool m_HasWebDragCursor = false;
    float m_WebDragCursorX = 0.0f;
    float m_WebDragCursorY = 0.0f;
#endif
};

} // namespace Platform
} // namespace GameEngine
