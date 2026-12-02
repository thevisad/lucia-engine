#include "Platform/Window.h"
#include "Platform/Display.h"
#include "Platform/SystemTheme.h"
#include "Logger/Logger.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string_view>
#include <vector>

#include <GLFW/glfw3.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/em_js.h>
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#endif

#if defined(_WIN32) || defined(__APPLE__)
#include "Display/DisplayChangeListener.h"
#endif

#if defined(_WIN32)
#include "WebView/WebViewHost_Win32.h"

#ifndef OEMRESOURCE
#define OEMRESOURCE
#endif
#include <windows.h>
#include <dwmapi.h>
#elif defined(__APPLE__)
// Forward declarations for macOS Objective-C++ implementations
extern "C" {
    uint32_t GE_MacOS_GetScreenPixelColor(int screenX, int screenY);
    void GE_MacOS_GetCursorScreenPosition(int* outX, int* outY);
    bool GE_MacOS_IsLeftMouseButtonDown();
    bool GE_MacOS_IsOptionKeyDown();
    int GE_MacOS_GetModifierKeyMask();
    
    // Global click monitoring
    typedef void (*GE_GlobalClickCallback)(int screenX, int screenY, void* userData);
    void GE_MacOS_StartGlobalClickMonitor(GE_GlobalClickCallback callback, void* userData);
    void GE_MacOS_StopGlobalClickMonitor();
    
    // Global mouse move monitoring
    typedef void (*GE_GlobalMoveCallback)(int screenX, int screenY, void* userData);
    void GE_MacOS_StartGlobalMoveMonitor(GE_GlobalMoveCallback callback, void* userData);
    void GE_MacOS_StopGlobalMoveMonitor();
    
    // Global cursor (for eyedropper)
    void GE_MacOS_PushCrosshairCursor();
    void GE_MacOS_PopCursor();
    
    // Window level
    void GE_MacOS_SetWindowAlwaysOnTop(void* nsWindow, bool enable);
    void GE_MacOS_FocusWindow(void* nsWindow);
    void GE_MacOS_RefuseApplicationActivation();
    bool GE_MacOS_GetMouseButtonEventPosition(void* nsWindow, int button, double* x, double* y);
    void GE_MacOS_WaitForEventsAndUpdateWindows(double timeoutSeconds);
    void* GE_MacOS_InstallTitleBarRightClickMonitor(void* nsWindow, void (*callback)(int, int, void*), void* userData);
    void GE_MacOS_RemoveTitleBarRightClickMonitor(void* monitor);
}
#elif defined(__linux__)
#include "WebView/WebViewHost_Linux.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#if defined(GE_HAVE_XSHAPE)
#include <X11/extensions/shape.h>
#endif
#endif

#if defined(__EMSCRIPTEN__)
// The JS side of the canvas window. Both run on the calling thread, which is
// the main runtime thread: the Window API is main-thread only.
// clang-format off
EM_JS(void, GeWebSetCanvasCursor, (const char* css), {
    var canvas = (typeof Module !== "undefined" && Module["canvas"])
                     ? Module["canvas"]
                     : document.getElementById("canvas");
    if (canvas)
        canvas.style.cursor = UTF8ToString(css);
});

// emscripten's GLFW sizes the drawing buffer by GLFW.getDevicePixelRatio(), on every
// size change and on a devicePixelRatio change; the page's ratio replaces it.
EM_JS(void, GeWebSetGlfwPixelRatio, (double ratio), {
    GLFW.geRequestedPixelRatio = ratio;
    if (!GLFW.geBrowserDevicePixelRatio)
    {
        GLFW.geBrowserDevicePixelRatio = GLFW.getDevicePixelRatio;
        GLFW.getDevicePixelRatio = function() {
            return GLFW.geRequestedPixelRatio > 0 ? GLFW.geRequestedPixelRatio
                                                  : GLFW.geBrowserDevicePixelRatio();
        };
    }
    GLFW.onDevicePixelRatioChange();
});
// clang-format on
#endif

namespace {
    // Storage for global click callback (cross-platform)
    static GameEngine::Platform::Window::GlobalClickCallback s_GlobalClickCallback;
    // Storage for global move callback (cross-platform)
    static GameEngine::Platform::Window::GlobalMoveCallback s_GlobalMoveCallback;
    static bool s_GlfwInitialized = false;
    static std::vector<GameEngine::Platform::Window*> s_Windows;

#if defined(__EMSCRIPTEN__)
    // The canvas is the only window emscripten's GLFW can produce; see the
    // refusal in Window::Create. Main-thread only, like all window creation.
    static bool s_WebWindowCreated = false;

    // Emscripten's GLFW 3 JS port has no glfwCreateStandardCursor / glfwSetCursor
    // (libglfw.js stubs neither). Splitters and text fields therefore never
    // change the OS cursor unless we write the canvas CSS cursor ourselves.
    const char* WebCanvasCssCursor(GameEngine::Platform::Window::CursorType type)
    {
        using CT = GameEngine::Platform::Window::CursorType;
        switch (type)
        {
        case CT::Hidden:
            return "none";
        case CT::IBeam:
            return "text";
        case CT::Crosshair:
            return "crosshair";
        case CT::Hand:
            return "pointer";
        case CT::HResize:
            return "ew-resize";
        case CT::VResize:
            return "ns-resize";
        case CT::NorthwestSoutheastResize:
            return "nwse-resize";
        case CT::Move:
            return "move";
        case CT::NotAllowed:
            return "not-allowed";
        case CT::Grab:
            return "grab";
        case CT::Grabbing:
            return "grabbing";
        case CT::Arrow:
        default:
            return "default";
        }
    }

    // The page owns the window geometry on this target: its CSS sizes the
    // canvas, so the GLFW window tracks the canvas's CSS size (CSS px).
    // emscripten's GLFW only pushes sizes canvas-ward (glfwSetWindowSize ->
    // canvas), so a browser resize has to be pushed back into GLFW here. The
    // resize event also fires on browser zoom, where the CSS size and
    // devicePixelRatio change together.
    bool WebViewportResizeThunk(int /*eventType*/, const EmscriptenUiEvent* /*event*/, void* userData)
    {
        auto* handle = static_cast<GLFWwindow*>(userData);
        const int width = EM_ASM_INT({ return Module['canvas'] ? Module['canvas'].clientWidth : 0; });
        const int height = EM_ASM_INT({ return Module['canvas'] ? Module['canvas'].clientHeight : 0; });
        if (handle && width > 0 && height > 0)
            glfwSetWindowSize(handle, width, height);
        return true;
    }

    // The browser is the authority on fullscreen state: a request can be
    // deferred (until the next user gesture) or denied, and the user can leave
    // at any time with Esc without asking the engine. m_IsFullscreen therefore
    // flips HERE, on the browser's transition, never in SetFullscreen — and
    // the app-level handler runs so editor state (play-fullscreen chrome)
    // unwinds on the browser's Esc exactly like on its own toggle.
    bool WebFullscreenChangeThunk(int /*eventType*/, const EmscriptenFullscreenChangeEvent* event,
                                  void* userData)
    {
        auto* handle = static_cast<GLFWwindow*>(userData);
        if (!handle || !event)
            return false;
        auto* self = static_cast<GameEngine::Platform::Window*>(glfwGetWindowUserPointer(handle));
        if (self)
            self->NotifyWebFullscreenChanged(event->isFullscreen == EM_TRUE);
        return true;
    }
#endif

    // emscripten's JS GLFW implements the 3.3 header only partially:
    // glfwGetError is declared but has no JS implementation, so a direct call
    // fails at wasm-ld. The error paths there report code 0 / no description.
    int GetGlfwError(const char** description)
    {
#if defined(__EMSCRIPTEN__)
        if (description)
            *description = nullptr;
        return 0;
#else
        return glfwGetError(description);
#endif
    }

    static bool s_DisplayConfigurationChanged = false;
#if defined(_WIN32) || defined(__APPLE__)
    static GameEngine::Platform::DisplayChangeListener s_DisplayChangeListener;
#endif

    void OnDisplayConfigurationChanged()
    {
        GameEngine::Platform::InvalidateMonitors();
        s_DisplayConfigurationChanged = true;
    }

    void MonitorConfigThunk(GLFWmonitor* monitor, int event)
    {
        const char* name = monitor ? glfwGetMonitorName(monitor) : nullptr;
        Logger::Log::Info("Window: monitor {} '{}'",
                          event == GLFW_CONNECTED ? "connected" : "disconnected",
                          name ? name : "");
        OnDisplayConfigurationChanged();
    }

#if defined(_WIN32)
    // Tracks nesting of PushGlobalCrosshairCursor/PopGlobalCursor calls.
    static int s_Win32GlobalCursorDepth = 0;
#endif
    
#if defined(__APPLE__)
    // C callback wrapper for macOS
    void MacOS_GlobalClickCallbackWrapper(int screenX, int screenY, void* /*userData*/)
    {
        if (s_GlobalClickCallback)
            s_GlobalClickCallback(screenX, screenY);
    }
    
    void MacOS_GlobalMoveCallbackWrapper(int screenX, int screenY, void* /*userData*/)
    {
        if (s_GlobalMoveCallback)
            s_GlobalMoveCallback(screenX, screenY);
    }
#endif
}

#include <GLFW/glfw3.h>
#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#elif defined(__APPLE__)
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3native.h>
#elif defined(__linux__)
#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>
#endif

#include <cstring>

namespace GameEngine::Platform
{
// The layered image (PresentLayered): a top-down 32-bit DIB section the pixels are copied into, selected
// into a memory DC that UpdateLayeredWindow reads.
struct Window::LayeredSurface
{
#if defined(_WIN32)
    HDC Dc = nullptr;
    HBITMAP Bitmap = nullptr;
    HGDIOBJ Previous = nullptr;
    void* Bits = nullptr;
    std::uint32_t Width = 0;
    std::uint32_t Height = 0;

    ~LayeredSurface() { Release(); }
    void Release()
    {
        if (Dc && Previous)
            SelectObject(Dc, Previous);
        if (Bitmap)
            DeleteObject(Bitmap);
        if (Dc)
            DeleteDC(Dc);
        Dc = nullptr;
        Bitmap = nullptr;
        Previous = nullptr;
        Bits = nullptr;
        Width = Height = 0;
    }
    bool Ensure(std::uint32_t width, std::uint32_t height)
    {
        if (Bits && Width == width && Height == height)
            return true;
        Release();
        Dc = CreateCompatibleDC(nullptr);
        if (!Dc)
            return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height); // top-down rows, as the frame is read back
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        Bitmap = CreateDIBSection(Dc, &info, DIB_RGB_COLORS, &Bits, nullptr, 0);
        if (!Bitmap || !Bits)
        {
            Release();
            return false;
        }
        Previous = SelectObject(Dc, Bitmap);
        Width = width;
        Height = height;
        return true;
    }
#endif
};
} // namespace GameEngine::Platform

#if defined(_WIN32)

namespace
{
// On Windows, try to apply the main executable's icon resource to a GLFW window
// so the title bar and taskbar use the same icon as the .exe.
inline void ApplyExecutableIconToWindow(GLFWwindow* handle)
{
    if (!handle)
        return;

    HWND hwnd = glfwGetWin32Window(handle);
    if (!hwnd)
        return;

    // Use the primary application icon with numeric id 1. The Editor embeds
    // AppIcon.ico with this id in Apps/Editor/Icon/Editor.rc.
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!hInst)
        return;

    HICON hIcon = static_cast<HICON>(LoadImageW(
        hInst,
        MAKEINTRESOURCEW(1),
        IMAGE_ICON,
        0,
        0,
        LR_DEFAULTSIZE));
    if (!hIcon)
        return;

    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIcon));
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIcon));
}
// Measures the frame of a window that is not fullscreen or minimized: each side of the outer
// rect minus the client rect. GLFW assumes a standard caption, but a custom title bar puts the
// caption in the client rect.
bool MeasureWindowFrame(GLFWwindow* handle, HWND& outWindow, RECT& outFrame)
{
    if (glfwGetWindowMonitor(handle))
        return false;
    outWindow = glfwGetWin32Window(handle);
    if (!outWindow || IsIconic(outWindow))
        return false;
    RECT outer{};
    GetWindowRect(outWindow, &outer);
    RECT client{};
    GetClientRect(outWindow, &client);
    MapWindowPoints(outWindow, nullptr, reinterpret_cast<POINT*>(&client), 2);
    outFrame = {client.left - outer.left, client.top - outer.top, outer.right - client.right,
                outer.bottom - client.bottom};
    return true;
}
} // namespace
#endif

namespace GameEngine
{
namespace Platform
{

Window::~Window()
{
    Destroy();
}

namespace
{
// Read and written on the main thread only, like every other GLFW window call.
bool s_TakesFocus = true;
} // namespace

bool Window::Initialize()
{
#if defined(__APPLE__)
    // Keep app-bundle launches from changing cwd into Contents/Resources, and
    // skip GLFW's auto-created Cocoa menubar so the host app owns its menu.
    // Both must be set before the GLFW instance in this module is initialized.
    if (!s_GlfwInitialized)
    {
        glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE);
        glfwInitHint(GLFW_COCOA_MENUBAR, GLFW_FALSE);
    }
#endif
    if (s_GlfwInitialized)
        return true;

    if (!glfwInit())
    {
        const char* glfwError = nullptr;
        const int glfwErrorCode = GetGlfwError(&glfwError);
        Logger::Log::Error("Window::Initialize: glfwInit failed (errorCode={}, error='{}')",
                           glfwErrorCode,
                           glfwError ? glfwError : "");
        return false;
    }

    glfwSetMonitorCallback(&MonitorConfigThunk);
#if defined(_WIN32) || defined(__APPLE__)
    s_DisplayChangeListener.Create(&OnDisplayConfigurationChanged);
#endif
    s_GlfwInitialized = true;
#if defined(__APPLE__)
    // The GLFW window hints stop only the activation that GLFW does. A different process can also activate
    // the application.
    if (!s_TakesFocus)
        GE_MacOS_RefuseApplicationActivation();
#endif
    return true;
}

bool Window::Create(const WindowDesc& desc)
{
    if (m_Handle)
        return true;

    ApplySystemNativeAppTheme();

    if (!Initialize())
        return false;

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_MAXIMIZED, desc.StartMaximized ? GLFW_TRUE : GLFW_FALSE);
    // GLFW activates the application when it focuses a window: at creation and at show.
    glfwWindowHint(GLFW_FOCUSED, s_TakesFocus ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUS_ON_SHOW, s_TakesFocus ? GLFW_TRUE : GLFW_FALSE);
#if !defined(__EMSCRIPTEN__)
    // Hints persist into the next creation, so every window sets all of them.
    glfwWindowHint(GLFW_TRANSPARENT_FRAMEBUFFER, desc.Transparent ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_DECORATED, desc.Decorated ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_FLOATING, desc.Floating ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_MOUSE_PASSTHROUGH, desc.MousePassthrough ? GLFW_TRUE : GLFW_FALSE);
    const bool positioned = desc.PositionX.has_value() && desc.PositionY.has_value();
    glfwWindowHint(GLFW_POSITION_X, positioned ? *desc.PositionX : GLFW_ANY_POSITION);
    glfwWindowHint(GLFW_POSITION_Y, positioned ? *desc.PositionY : GLFW_ANY_POSITION);
#endif

    // Create window hidden when StartHidden is requested (so the caller can
    // render a frame before showing) or on Windows for ToolWindow style fixup.
#if defined(__linux__)
    // Wayland needs a configured window before swapchain presentation.
    const bool startHidden = desc.StartHidden && glfwGetPlatform() != GLFW_PLATFORM_WAYLAND;
#else
    const bool startHidden = desc.StartHidden;
#endif
    const bool createHidden = startHidden
#if defined(_WIN32)
        || desc.ToolWindow
#endif
        ;

    if (createHidden)
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

#if defined(_WIN32)
#if defined(GLFW_WIN32_CLASSNAME)
    if (!desc.ClassName.empty())
        glfwWindowHintString(GLFW_WIN32_CLASSNAME, desc.ClassName.c_str());
#endif
#endif

#if defined(__EMSCRIPTEN__)
    // One canvas, one window. Emscripten's GLFW aborts the process on a second
    // glfwCreateWindow rather than returning null, so the refusal has to happen
    // before the call — a caller that undocks a panel gets the same false it
    // gets from any other creation failure, and the process stays alive.
    if (s_WebWindowCreated)
    {
        Logger::Log::Warning(
            "Window::Create: refusing a second OS window for '{}' — the web build has one "
            "canvas; dock the panel instead.",
            desc.Title);
        return false;
    }
    s_WebWindowCreated = true;

    // HiDPI-aware canvas: with GLFW_SCALE_TO_MONITOR, emscripten's GLFW sizes
    // the canvas backing store to window size (CSS px) x devicePixelRatio and
    // splits glfwGetWindowSize (CSS px) from glfwGetFramebufferSize (device
    // px), so GetContentScale() sees the DPR through the same
    // framebuffer/window ratio as a Retina desktop, and cursor coordinates
    // stay CSS px. devicePixelRatio changes (monitor move, browser zoom) are
    // tracked by emscripten's GLFW via matchMedia and re-fire the framebuffer
    // size callback; a page cannot opt out of zoom, so zoom rescales the UI.
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
#endif

    int createWidth = desc.Width;
    int createHeight = desc.Height;
#if defined(__EMSCRIPTEN__)
    // The requested size is a desktop concept: here the page's CSS sizes the
    // canvas, and the window starts at that size. Created at the desktop
    // default (1280 x 720) instead, GLFW pins the canvas to 1280 CSS px, which
    // widens a phone's layout viewport to 1280 before the size can be read.
    {
        const int cssWidth = EM_ASM_INT({ return Module['canvas'] ? Module['canvas'].clientWidth : 0; });
        const int cssHeight = EM_ASM_INT({ return Module['canvas'] ? Module['canvas'].clientHeight : 0; });
        if (cssWidth > 0 && cssHeight > 0)
        {
            createWidth = cssWidth;
            createHeight = cssHeight;
        }
    }
#endif
    m_Handle = glfwCreateWindow(createWidth, createHeight, desc.Title.c_str(), nullptr, desc.Share);
    if (!m_Handle)
    {
#if defined(__EMSCRIPTEN__)
        s_WebWindowCreated = false;
#endif
        const char* glfwError = nullptr;
        const int glfwErrorCode = GetGlfwError(&glfwError);
        Logger::Log::Error(
            "Window::Create: glfwCreateWindow failed for '{}' ({}x{}, hidden={}, errorCode={}, error='{}')",
            desc.Title,
            createWidth,
            createHeight,
            createHidden ? "true" : "false",
            glfwErrorCode,
            glfwError ? glfwError : "");

        if (createHidden)
            glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
        return false;
    }

#if defined(_WIN32)
    if (desc.ToolWindow)
    {
        HWND hwnd = glfwGetWin32Window(m_Handle);
        if (hwnd)
        {
            LONG_PTR ex = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
            ex |= WS_EX_TOOLWINDOW;
            ex &= ~WS_EX_APPWINDOW;
            SetWindowLongPtr(hwnd, GWL_EXSTYLE, ex);
        }
    }
#endif

    // Use GLFW user pointer to store this wrapper pointer
    glfwSetWindowUserPointer(m_Handle, this);
    m_AlwaysOnTop = desc.Floating;
    m_MousePassthrough = desc.MousePassthrough;
    s_Windows.push_back(this);

    // Wire callbacks to thunks
    glfwSetCursorPosCallback(m_Handle, &Window::CursorPosThunk);
    glfwSetCursorEnterCallback(m_Handle, &Window::CursorEnterThunk);
    glfwSetWindowFocusCallback(m_Handle, &Window::FocusThunk);
    glfwSetScrollCallback(m_Handle, &Window::ScrollThunk);
    glfwSetMouseButtonCallback(m_Handle, &Window::MouseButtonThunk);
    glfwSetCharCallback(m_Handle, &Window::CharThunk);
    glfwSetKeyCallback(m_Handle, &Window::KeyThunk);
    glfwSetWindowPosCallback(m_Handle, &Window::WindowPosThunk);
    glfwSetFramebufferSizeCallback(m_Handle, &Window::FramebufferSizeThunk);
    glfwSetWindowRefreshCallback(m_Handle, &Window::RefreshThunk);
    glfwSetWindowCloseCallback(m_Handle, &Window::CloseThunk);
    glfwSetDropCallback(m_Handle, &Window::DropThunk);
    CheckMonitorChanged();

#if defined(__EMSCRIPTEN__)
    // The page's CSS owns the canvas's displayed size where it gives one; the
    // engine owns only the drawing buffer (the CSS size times the pixel ratio).
    // emscripten's GLFW writes the window size into the canvas's style as
    // `!important` on every size change. On an axis the page's CSS sizes, that
    // write would pin the canvas against the page (and, on a phone, widen the
    // layout viewport), so it is dropped after each update. On an axis the
    // page leaves to the canvas's intrinsic size (a bare <canvas>), the write
    // stays: it holds the canvas at the window size, which without it would
    // follow the drawing buffer and grow by the pixel ratio on every resize.
    // Which axes the page sizes is decided once, on the first window: with
    // the inline size removed, an axis whose CSS size follows the canvas's
    // width or height attribute is not sized by the page.
    EM_ASM({
        if (Browser.geCanvasAxesSizedByPage)
            return;
        var canvas = Module['canvas'];
        if (!canvas || !canvas.style)
            return;
        var glfwWidth = canvas.style.getPropertyValue('width');
        var glfwHeight = canvas.style.getPropertyValue('height');
        canvas.style.removeProperty('width');
        canvas.style.removeProperty('height');
        var bufferWidth = canvas.width;
        var bufferHeight = canvas.height;
        var cssWidth = canvas.clientWidth;
        var cssHeight = canvas.clientHeight;
        canvas.width = bufferWidth + 7;
        canvas.height = bufferHeight + 7;
        var sized = {};
        sized.width = canvas.clientWidth === cssWidth;
        sized.height = canvas.clientHeight === cssHeight;
        canvas.width = bufferWidth;
        canvas.height = bufferHeight;
        if (!sized.width && glfwWidth)
            canvas.style.setProperty('width', glfwWidth, 'important');
        if (!sized.height && glfwHeight)
            canvas.style.setProperty('height', glfwHeight, 'important');
        Browser.geCanvasAxesSizedByPage = sized;
        var updateCanvasDimensions = Browser.updateCanvasDimensions;
        Browser.updateCanvasDimensions = function(target, wNative, hNative) {
            updateCanvasDimensions(target, wNative, hNative);
            if (target !== Module['canvas'] || !target.style)
                return;
            if (sized.width)
                target.style.removeProperty('width');
            if (sized.height)
                target.style.removeProperty('height');
        };
    });
    {
        emscripten_set_resize_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, m_Handle, false,
                                       &WebViewportResizeThunk);
        emscripten_set_fullscreenchange_callback(EMSCRIPTEN_EVENT_TARGET_DOCUMENT, m_Handle,
                                                 false, &WebFullscreenChangeThunk);
    }

    // The engine draws its own context menus, so the browser's must never open
    // over the canvas: right-mouse drives the scene-view camera and the
    // editor's menus, exactly as on desktop. Middle-mouse likewise cancels the
    // browser's autoscroll default. emscripten's GLFW cancels neither event
    // (its canvas listeners run regardless — preventDefault does not stop
    // propagation). Canvas-scoped so page UI outside the canvas keeps browser
    // behavior; installed once for the page's lifetime, since the canvas
    // outlives any Destroy/Create cycle of this single-window target.
    EM_ASM({
        var canvas = Module['canvas'];
        if (canvas && !canvas.geBrowserMouseDefaultsSuppressed)
        {
            canvas.geBrowserMouseDefaultsSuppressed = true;
            canvas.addEventListener('contextmenu', function(e) { e.preventDefault(); });
            canvas.addEventListener('mousedown', function(e) {
                if (e.button === 1) e.preventDefault();
            });
        }
        if (canvas && !canvas.geFileDropPointerInstalled)
        {
            canvas.geFileDropPointerInstalled = true;
            var record = function(e) {
                var rect = canvas.getBoundingClientRect();
                if (rect.width <= 0 || rect.height <= 0)
                    return;
                Module.__geDropCursorX = (e.clientX - rect.left) * (canvas.clientWidth / rect.width);
                Module.__geDropCursorY = (e.clientY - rect.top) * (canvas.clientHeight / rect.height);
                Module.__geDropCursorFresh = 1;
                Module.__geDropCursorValid = 1;
            };
            canvas.addEventListener('dragover', function(e) {
                e.preventDefault();
                if (e.dataTransfer)
                    e.dataTransfer.dropEffect = 'copy';
                record(e);
            }, true);
            canvas.addEventListener('drop', function(e) { record(e); }, true);
        }
        // Live modifier state for GetModifierKeyMask: the flags every DOM input
        // event carries are the browser's truth, while emscripten's GLFW derives
        // its mask from key events it saw, and a key-up lost to the OS (Cmd+Space
        // opening Spotlight, a modifier released during an OS drag) leaves that
        // mask stuck. Window capture phase runs ahead of the canvas listeners
        // GLFW installs, so the recorded mask is the current event's by the time
        // a GLFW callback reads it.
        //
        // The same listener repairs the lost key-up itself. It mirrors which
        // modifier keys the GLFW port holds (the port keys its state on these
        // same trusted window events, one GLFW key per modifier keyCode), and
        // when a later event reports a held modifier's flag clear it replays the
        // keyup through the port's own window listener. The port then releases
        // the key and fires the key callback exactly as the real keyup would, so
        // InputSystem sees a release instead of a mask it would have to trust
        // over its own key state. Window blur needs no replay: the port releases
        // every key it holds there (libglfw.js onBlur), so the mirror only
        // follows it.
        if (!Module.__geDomModifierListenerInstalled)
        {
            Module.__geDomModifierListenerInstalled = true;
            Module.__geDomModifierMask = 0;
            Module.__geHeldModifierKeys = 0;
            // Parenthesized: EM_ASM(code, ...) stringifies only its first macro
            // argument, so a comma outside every paren (an array/object literal's
            // own commas do not count — only () nesting protects a macro argument)
            // would truncate the JS this block compiles to right after "bit: 0x0001".
            var modifierKeys = ([
                { bit: 0x0001, keyCode: 16, key: 'Shift', code: 'ShiftLeft' },
                { bit: 0x0002, keyCode: 17, key: 'Control', code: 'ControlLeft' },
                { bit: 0x0004, keyCode: 18, key: 'Alt', code: 'AltLeft' },
                { bit: 0x0008, keyCode: 91, key: 'Meta', code: 'MetaLeft' }
            ]);
            var modifierBitOfKeyCode = function(keyCode) {
                switch (keyCode)
                {
                case 16: return 0x0001;
                case 17: return 0x0002;
                case 18: return 0x0004;
                case 91: case 93: case 224: return 0x0008;
                default: return 0;
                }
            };
            var replayLostModifierReleases = function(mask) {
                var lost = Module.__geHeldModifierKeys & ~mask;
                for (var i = 0; i < modifierKeys.length; ++i)
                {
                    var m = modifierKeys[i];
                    if ((lost & m.bit) === 0)
                        continue;
                    Module.__geHeldModifierKeys &= ~m.bit;
                    window.dispatchEvent(new KeyboardEvent('keyup', {
                        keyCode: m.keyCode, key: m.key, code: m.code,
                        shiftKey: (mask & 0x0001) !== 0, ctrlKey: (mask & 0x0002) !== 0,
                        altKey: (mask & 0x0004) !== 0, metaKey: (mask & 0x0008) !== 0,
                        bubbles: true, cancelable: true }));
                }
            };
            var recordMods = function(e) {
                if (!e.isTrusted)
                    return;
                var mask = 0;
                if (e.shiftKey) mask |= 0x0001;
                if (e.ctrlKey) mask |= 0x0002;
                if (e.altKey) mask |= 0x0004;
                if (e.metaKey) mask |= 0x0008;
                if (e.type === 'keydown')
                    Module.__geHeldModifierKeys |= modifierBitOfKeyCode(e.keyCode);
                else if (e.type === 'keyup')
                    Module.__geHeldModifierKeys &= ~modifierBitOfKeyCode(e.keyCode);
                Module.__geDomModifierMask = mask;
                replayLostModifierReleases(mask);
            };
            window.addEventListener('keydown', recordMods, true);
            window.addEventListener('keyup', recordMods, true);
            window.addEventListener('mousedown', recordMods, true);
            window.addEventListener('mouseup', recordMods, true);
            window.addEventListener('mousemove', recordMods, true);
            window.addEventListener('wheel', recordMods, true);
            window.addEventListener('dragover', recordMods, true);
            window.addEventListener('drop', recordMods, true);
            window.addEventListener('blur', function() {
                Module.__geHeldModifierKeys = 0;
                Module.__geDomModifierMask = 0;
            }, true);
        }
    });
#endif

    ApplySystemThemeToWindow(*this);
#if defined(_WIN32)
    ApplyExecutableIconToWindow(m_Handle);
#endif

    // Show the window now unless the caller wants to defer visibility
    // (e.g. to render a frame first and avoid a gray flash).
    if (createHidden && !startHidden)
    {
        glfwShowWindow(m_Handle);
    }

    if (createHidden)
        glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);

    return true;
}

void Window::Destroy()
{
    if (!m_Handle)
        return;
    // Remove title bar right-click monitor before destroying
#if defined(__APPLE__)
    if (m_TitleBarRightClickMonitor)
    {
        GE_MacOS_RemoveTitleBarRightClickMonitor(m_TitleBarRightClickMonitor);
        m_TitleBarRightClickMonitor = nullptr;
    }
#endif
    m_TitleBarRightClick = nullptr;
    s_Windows.erase(std::remove(s_Windows.begin(), s_Windows.end(), this), s_Windows.end());

    // Detach callbacks and user pointer to avoid dangling accesses during teardown
    glfwSetCursorPosCallback(m_Handle, nullptr);
    glfwSetCursorEnterCallback(m_Handle, nullptr);
    glfwSetWindowFocusCallback(m_Handle, nullptr);
    glfwSetScrollCallback(m_Handle, nullptr);
    glfwSetMouseButtonCallback(m_Handle, nullptr);
    glfwSetCharCallback(m_Handle, nullptr);
    glfwSetKeyCallback(m_Handle, nullptr);
    glfwSetWindowPosCallback(m_Handle, nullptr);
    glfwSetFramebufferSizeCallback(m_Handle, nullptr);
    glfwSetWindowRefreshCallback(m_Handle, nullptr);
    glfwSetWindowCloseCallback(m_Handle, nullptr);
    glfwSetDropCallback(m_Handle, nullptr);
    glfwSetWindowUserPointer(m_Handle, nullptr);
    UnlockCursor();
    m_CursorHidden = false;
    // Clean up custom cursor
    if (m_Cursor)
    {
        glfwDestroyCursor(m_Cursor);
        m_Cursor = nullptr;
    }
    glfwDestroyWindow(m_Handle);
    m_Handle = nullptr;
    delete m_Layered;
    m_Layered = nullptr;
    m_MousePassthrough = false;
    m_InputMask = {};
    m_InputMaskPassesPointer = false;
#if defined(__EMSCRIPTEN__)
    emscripten_set_resize_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, false, nullptr);
    s_WebWindowCreated = false;
#endif
}

void* Window::GetNativeHandle() const
{
    return (void*)m_Handle;
}

void* Window::GetNativeViewHost() const
{
#if defined(__APPLE__)
    return m_Handle ? glfwGetCocoaWindow(m_Handle) : nullptr;
#elif defined(_WIN32)
    return m_Handle ? glfwGetWin32Window(m_Handle) : nullptr;
#elif defined(__linux__) && !defined(__ANDROID__)
    return m_Handle ? reinterpret_cast<void*>(glfwGetX11Window(m_Handle)) : nullptr;
#else
    return nullptr;
#endif
}

GLFWwindow* Window::GetGLFWHandle() const
{
    return m_Handle;
}

void Window::GetFramebufferSize(int& outWidth, int& outHeight) const
{
    outWidth = 0;
    outHeight = 0;
    if (!m_Handle)
        return;
    glfwGetFramebufferSize(m_Handle, &outWidth, &outHeight);
}

void Window::GetWindowSize(int& outWidth, int& outHeight) const
{
    outWidth = 0;
    outHeight = 0;
    if (!m_Handle)
        return;
    glfwGetWindowSize(m_Handle, &outWidth, &outHeight);
}

void Window::SetWindowSize(int width, int height)
{
    if (!m_Handle)
        return;
#if defined(_WIN32)
    HWND hwnd = nullptr;
    RECT frame{};
    if (MeasureWindowFrame(m_Handle, hwnd, frame))
    {
        SetWindowPos(hwnd, nullptr, 0, 0, width + frame.left + frame.right, height + frame.top + frame.bottom,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
#endif
    glfwSetWindowSize(m_Handle, width, height);
}

bool Window::IsFocused() const
{
    return m_Handle && glfwGetWindowAttrib(m_Handle, GLFW_FOCUSED) == GLFW_TRUE;
}

bool Window::IsKeyPressed(int key) const
{
    return m_Handle && glfwGetKey(m_Handle, key) == GLFW_PRESS;
}

void Window::GetCursorClientPosition(float& outX, float& outY) const
{
    outX = 0.0f;
    outY = 0.0f;
    if (!m_Handle)
        return;
#if defined(__EMSCRIPTEN__)
    if (m_HasWebDragCursor)
    {
        outX = m_WebDragCursorX;
        outY = m_WebDragCursorY;
        return;
    }
#endif
    double dx = 0.0;
    double dy = 0.0;
    glfwGetCursorPos(m_Handle, &dx, &dy);
    outX = static_cast<float>(dx);
    outY = static_cast<float>(dy);
}

void Window::GetContentScale(float& outScaleX, float& outScaleY) const
{
    outScaleX = 1.0f;
    outScaleY = 1.0f;
    if (!m_Handle)
        return;
    // Use framebuffer/window ratio rather than glfwGetWindowContentScale.
    // GLFW 3.4 changed Windows cursor positions to physical pixels (matching
    // the framebuffer), but glfwGetWindowContentScale still returns DPI/96.
    // Using the DPI ratio would double-scale the cursor on HiDPI Windows displays.
    // The framebuffer/window ratio is correct on all platforms:
    //   - Windows GLFW 3.4: both are physical pixels → ratio = 1.0
    //   - macOS Retina: framebuffer is physical, window is logical → ratio = 2.0
    int fbW = 0, fbH = 0, winW = 0, winH = 0;
    GetFramebufferSize(fbW, fbH);
    GetWindowSize(winW, winH);
    outScaleX = (winW > 0) ? static_cast<float>(fbW) / static_cast<float>(winW) : 1.0f;
    outScaleY = (winH > 0) ? static_cast<float>(fbH) / static_cast<float>(winH) : 1.0f;
}

bool Window::ShouldClose() const
{
    return m_Handle ? glfwWindowShouldClose(m_Handle) == GLFW_TRUE : true;
}

void Window::RequestClose()
{
    if (m_Handle)
        glfwSetWindowShouldClose(m_Handle, GLFW_TRUE);
}

void Window::SetTitle(const std::string& title)
{
    m_CurrentTitle = title;
    if (m_Handle)
        glfwSetWindowTitle(m_Handle, title.c_str());
}

void Window::GetPosition(int& outX, int& outY) const
{
    outX = 0;
    outY = 0;
    if (m_Handle)
        glfwGetWindowPos(m_Handle, &outX, &outY);
}

void Window::SetPosition(int x, int y)
{
    if (!m_Handle)
        return;
#if defined(_WIN32)
    HWND hwnd = nullptr;
    RECT frame{};
    if (MeasureWindowFrame(m_Handle, hwnd, frame))
    {
        SetWindowPos(hwnd, nullptr, x - frame.left, y - frame.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
#endif
    glfwSetWindowPos(m_Handle, x, y);
}

void Window::GetFrameSize(int& left, int& top, int& right, int& bottom) const
{
    left = top = right = bottom = 0;
    if (!m_Handle)
        return;
#if defined(__EMSCRIPTEN__)
    // glfwGetWindowFrameSize aborts in emscripten's libglfw.js. The canvas
    // has no OS chrome, so the frame is the client rect.
    return;
#else
    glfwGetWindowFrameSize(m_Handle, &left, &top, &right, &bottom);
#endif
}

void Window::SetTakesFocus(bool takesFocus)
{
    s_TakesFocus = takesFocus;
}

void Window::Focus()
{
    if (!m_Handle || !s_TakesFocus)
        return;

    glfwFocusWindow(m_Handle);
#if defined(__APPLE__)
    id nsWindow = glfwGetCocoaWindow(m_Handle);
    if (nsWindow)
        GE_MacOS_FocusWindow((void*)nsWindow);
#endif
}

void Window::Show()
{
    if (m_Handle)
        glfwShowWindow(m_Handle);
}

void Window::Hide()
{
    if (m_Handle)
        glfwHideWindow(m_Handle);
}

void Window::SetFullscreen(bool enable)
{
    if (!m_Handle || enable == m_IsFullscreen)
        return;

#if defined(__EMSCRIPTEN__)
    // The canvas already fills the page, so "fullscreen" here means the
    // browser's Fullscreen API on the canvas. Deferred-until-event-handler:
    // browsers only honor the request inside a user gesture, and the editor's
    // toggle runs from a deferred action queue — EM_TRUE parks the request
    // until the next input event instead of failing. m_IsFullscreen is NOT
    // set here: the fullscreenchange callback owns it (the request can be
    // deferred or denied, and Esc exits without consulting the engine).
    // The browser fires a window resize on the transition, which the resize
    // thunk already routes into glfwSetWindowSize.
    if (enable)
        emscripten_request_fullscreen("#canvas", EM_TRUE);
    else
        emscripten_exit_fullscreen();
    return;
#else
    if (enable)
    {
        // Save current windowed rect.
        glfwGetWindowPos(m_Handle, &m_WindowedX, &m_WindowedY);
        glfwGetWindowSize(m_Handle, &m_WindowedW, &m_WindowedH);

        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
        if (!monitor || !mode)
            return;

        glfwSetWindowMonitor(m_Handle,
                             monitor,
                             0,
                             0,
                             mode->width,
                             mode->height,
                             mode->refreshRate);
        m_IsFullscreen = true;
    }
    else
    {
        // Restore to previous windowed rect.
        int w = m_WindowedW > 0 ? m_WindowedW : 1280;
        int h = m_WindowedH > 0 ? m_WindowedH : 720;
        glfwSetWindowMonitor(m_Handle,
                             nullptr,
                             m_WindowedX,
                             m_WindowedY,
                             w,
                             h,
                             0);
        m_IsFullscreen = false;
    }
#endif
}

#if defined(__EMSCRIPTEN__)
void Window::SetWebPixelRatio(double ratio)
{
    if (!m_Handle)
        return;
    GeWebSetGlfwPixelRatio(ratio);
}

void Window::NotifyWebFullscreenChanged(bool isFullscreen)
{
    if (m_IsFullscreen == isFullscreen)
        return;
    m_IsFullscreen = isFullscreen;
    if (m_FullscreenChangedHandler)
        m_FullscreenChangedHandler(isFullscreen);
}
#endif

void Window::SetOwnedBy(Window* owner)
{
#if defined(_WIN32)
    if (!m_Handle || !owner)
        return;
    HWND hwndChild = glfwGetWin32Window(m_Handle);
    HWND hwndOwner = glfwGetWin32Window(owner->GetGLFWHandle());
    if (!hwndChild || !hwndOwner)
        return;
    SetWindowLongPtr(hwndChild, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(hwndOwner));
#else
    (void)owner;
#endif
}

void Window::SetDecorated(bool decorated)
{
    if (!m_Handle)
        return;
    glfwSetWindowAttrib(m_Handle, GLFW_DECORATED, decorated ? GLFW_TRUE : GLFW_FALSE);
}

void Window::SetResizable(bool resizable)
{
    if (!m_Handle)
        return;
    glfwSetWindowAttrib(m_Handle, GLFW_RESIZABLE, resizable ? GLFW_TRUE : GLFW_FALSE);
}

void Window::SetMousePassthrough(bool passthrough)
{
    if (!m_Handle)
        return;
#if !defined(__EMSCRIPTEN__)
    m_MousePassthrough = passthrough;
    ApplyInputRegion();
#else
    (void)passthrough;
#endif
}

bool Window::IsMousePassthrough() const
{
#if !defined(__EMSCRIPTEN__)
    return m_Handle && m_MousePassthrough;
#else
    return false;
#endif
}

void Window::SetInputMask(WindowInputMask mask)
{
    if (!m_Handle || mask == m_InputMask)
        return;
    m_InputMask = std::move(mask);
    ApplyInputRegion();
}

namespace
{
#if defined(__linux__) && defined(GE_HAVE_XSHAPE)
// True when the X server carries input shapes (SHAPE 1.1). Asked once: one display per process.
bool HasXInputShape(Display* display)
{
    static int s_HasInputShape = -1;
    if (s_HasInputShape < 0 && display)
    {
        int eventBase = 0;
        int errorBase = 0;
        int major = 0;
        int minor = 0;
        s_HasInputShape = XShapeQueryExtension(display, &eventBase, &errorBase) &&
                                  XShapeQueryVersion(display, &major, &minor) &&
                                  (major > 1 || (major == 1 && minor >= 1))
                              ? 1
                              : 0;
        if (s_HasInputShape == 0)
            Logger::Log::Warning("Window: the X server has no input shapes (SHAPE 1.1); an input mask follows "
                                 "the cursor instead");
    }
    return s_HasInputShape == 1;
}
#endif

// True when the platform routes the pointer by the window's input shape; otherwise PollEvents
// follows the cursor over each window's input mask.
bool PlatformHasInputShape()
{
#if defined(__linux__) && defined(GE_HAVE_XSHAPE)
    return HasXInputShape(glfwGetX11Display());
#else
    return false;
#endif
}

#if !defined(__EMSCRIPTEN__)
bool AnyMouseButtonHeld(GLFWwindow* window)
{
    for (int button = GLFW_MOUSE_BUTTON_1; button <= GLFW_MOUSE_BUTTON_LAST; ++button)
    {
        if (glfwGetMouseButton(window, button) == GLFW_PRESS)
            return true;
    }
    return false;
}
#endif
} // namespace

void Window::ApplyInputRegion()
{
#if !defined(__EMSCRIPTEN__)
    if (!m_Handle)
        return;
#if defined(__linux__) && defined(GE_HAVE_XSHAPE)
    Display* display = glfwGetX11Display();
    const ::Window window = glfwGetX11Window(m_Handle);
    if (display && window && HasXInputShape(display))
    {
        // GLFW's passthrough lives in the same input shape: empty while it is on, the whole
        // window again once it is turned off.
        const int passthrough = m_MousePassthrough ? GLFW_TRUE : GLFW_FALSE;
        if (glfwGetWindowAttrib(m_Handle, GLFW_MOUSE_PASSTHROUGH) != passthrough)
            glfwSetWindowAttrib(m_Handle, GLFW_MOUSE_PASSTHROUGH, passthrough);
        if (!m_MousePassthrough)
        {
            if (m_InputMask.IsEmpty())
            {
                XShapeCombineMask(display, window, ShapeInput, 0, 0, None, ShapeSet);
            }
            else
            {
                int width = 0;
                int height = 0;
                glfwGetWindowSize(m_Handle, &width, &height);
                std::vector<XRectangle> shape;
                for (const WindowInputRect& rect : BuildWindowInputRects(m_InputMask, width, height))
                    shape.push_back({static_cast<short>(rect.X), static_cast<short>(rect.Y),
                                     static_cast<unsigned short>(rect.Width),
                                     static_cast<unsigned short>(rect.Height)});
                // No set cell leaves the shape empty: the pointer passes everywhere.
                XShapeCombineRectangles(display, window, ShapeInput, 0, 0, shape.data(),
                                        static_cast<int>(shape.size()), ShapeSet, Unsorted);
            }
        }
        XFlush(display);
        return;
    }
#endif
    // No input shape: the passthrough attribute follows the cursor over the mask (PollEvents). A
    // new mask arrives every frame an animated window changes, so the attribute (a window style
    // change on Windows) is set only when it changes.
    if (m_InputMask.IsEmpty())
        m_InputMaskPassesPointer = false;
    const int passthrough = m_MousePassthrough || m_InputMaskPassesPointer ? GLFW_TRUE : GLFW_FALSE;
    if (glfwGetWindowAttrib(m_Handle, GLFW_MOUSE_PASSTHROUGH) != passthrough)
        glfwSetWindowAttrib(m_Handle, GLFW_MOUSE_PASSTHROUGH, passthrough);
#endif
}

void Window::FollowCursorOverInputMask()
{
#if !defined(__EMSCRIPTEN__)
    if (!m_Handle || m_MousePassthrough || m_InputMask.IsEmpty())
        return;
    // A press keeps the pointer until its release, so a drag that leaves the set cells goes on.
    bool passes = false;
    if (!AnyMouseButtonHeld(m_Handle))
    {
        double x = 0.0;
        double y = 0.0;
        glfwGetCursorPos(m_Handle, &x, &y);
        int width = 0;
        int height = 0;
        glfwGetWindowSize(m_Handle, &width, &height);
        passes = !m_InputMask.TakesPointerAt(x, y, width, height);
    }
    if (passes != m_InputMaskPassesPointer)
    {
        m_InputMaskPassesPointer = passes;
        glfwSetWindowAttrib(m_Handle, GLFW_MOUSE_PASSTHROUGH, passes ? GLFW_TRUE : GLFW_FALSE);
    }
#endif
}

bool Window::SupportsLayeredPresentation()
{
#if defined(_WIN32)
    return true;
#else
    return false;
#endif
}

bool Window::PresentLayered(const std::uint8_t* pixels, std::uint32_t width, std::uint32_t height, std::size_t rowPitch)
{
#if defined(_WIN32)
    if (!m_Handle || !pixels || width == 0 || height == 0 || rowPitch < std::size_t{width} * 4)
        return false;
    HWND hwnd = glfwGetWin32Window(m_Handle);
    if (!hwnd)
        return false;
    // A layered window drawn with UpdateLayeredWindow: SetLayeredWindowAttributes (GLFW's mouse
    // passthrough uses it) must not be called on it afterwards, so the owner keeps passthrough off.
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_LAYERED) == 0)
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle | WS_EX_LAYERED);
    if (!m_Layered)
        m_Layered = new LayeredSurface();
    if (!m_Layered->Ensure(width, height))
        return false;
    auto* dst = static_cast<std::uint8_t*>(m_Layered->Bits);
    for (std::uint32_t y = 0; y < height; ++y)
        std::memcpy(dst + std::size_t{y} * width * 4, pixels + std::size_t{y} * rowPitch, std::size_t{width} * 4);
    SIZE size{static_cast<LONG>(width), static_cast<LONG>(height)};
    POINT source{0, 0};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    return UpdateLayeredWindow(hwnd, nullptr, nullptr, &size, m_Layered->Dc, &source, 0, &blend, ULW_ALPHA) != FALSE;
#else
    (void)pixels;
    (void)width;
    (void)height;
    (void)rowPitch;
    return false;
#endif
}

bool Window::WaitForCompositor()
{
#if defined(_WIN32)
    return SUCCEEDED(DwmFlush());
#else
    return false;
#endif
}

bool Window::IsFramebufferTransparent() const
{
#if !defined(__EMSCRIPTEN__)
    return m_Handle && glfwGetWindowAttrib(m_Handle, GLFW_TRANSPARENT_FRAMEBUFFER) == GLFW_TRUE;
#else
    return false;
#endif
}

namespace {
bool pollingWindowEvents = false;
#if defined(__APPLE__)
double nextEventWaitSeconds = 0.0;
#endif
}

#if defined(__APPLE__)
void Window::WaitOnNextEventPoll(double timeoutSeconds)
{
    nextEventWaitSeconds = timeoutSeconds;
}
#endif

void Window::RefreshThunk(GLFWwindow* win)
{
    // Programmatic window/swapchain changes can notify outside the event pump.
    // Hosts render these on their next ordinary frame, not inside configuration.
    if (!pollingWindowEvents) return;
    if (auto* self = FromGLFW(win); self && self->m_Refresh)
        self->m_Refresh();
}

void Window::PollEvents()
{
    if (pollingWindowEvents) return;
    struct PollScope
    {
        PollScope() { pollingWindowEvents = true; }
        ~PollScope() { pollingWindowEvents = false; }
    } scope;
#if !defined(_WIN32) && !defined(__APPLE__)
#if defined(__EMSCRIPTEN__)
    OnDisplayConfigurationChanged();
#else
    // Enumerating the monitors asks the display server several times, so it is done once a second, not once a frame:
    // a window that moves to another monitor is noticed as it moves (WindowPosThunk), with the monitors as last read.
    static std::chrono::steady_clock::time_point s_NextDisplayCheck{};
    if (const auto now = std::chrono::steady_clock::now(); now >= s_NextDisplayCheck)
    {
        s_NextDisplayCheck = now + std::chrono::seconds(1);
        OnDisplayConfigurationChanged();
    }
#endif
#endif
#if defined(__APPLE__)
    const double timeoutSeconds = nextEventWaitSeconds;
    nextEventWaitSeconds = 0.0;
    if (timeoutSeconds > 0.0)
        GE_MacOS_WaitForEventsAndUpdateWindows(timeoutSeconds);
    else
        glfwPollEvents();
#else
    glfwPollEvents();
#endif
#if defined(_WIN32)
    PumpWebViewDialogs();
#elif defined(__linux__)
    PumpWebViewEvents();
#endif
    if (s_DisplayConfigurationChanged)
    {
        s_DisplayConfigurationChanged = false;
        for (Window* window : s_Windows)
        {
            if (window)
                window->CheckMonitorChanged();
        }
    }
#if defined(__EMSCRIPTEN__)
    for (Window* window : s_Windows)
    {
        if (window)
            window->ApplyWebDragCursor();
    }
#else
    if (!PlatformHasInputShape())
    {
        for (Window* window : s_Windows)
        {
            if (window)
                window->FollowCursorOverInputMask();
        }
    }
#endif

    PollGlobalMouseMonitors();
}

void Window::PollGlobalMouseMonitors()
{
    // Cross-platform best-effort polling for "global" monitors on platforms where
    // we don't install native hooks. This allows eyedropper preview/click to work
    // even when the mouse is outside our window(s), as long as the app keeps polling.
#if defined(_WIN32) || defined(__linux__)
    // Global move monitoring: call every poll so clients get smooth updates.
    if (s_GlobalMoveCallback)
    {
        int sx = 0, sy = 0;
        Window::GetCursorScreenPosition(sx, sy);
        s_GlobalMoveCallback(sx, sy);
    }

    // Global click monitoring: fire on LMB down edge.
    static bool s_PrevLmb = false;
    if (!s_GlobalClickCallback)
    {
        // Nobody is listening: the button is not asked for, which costs a round trip to the display server.
        s_PrevLmb = false;
        return;
    }
    const bool lmbDownNow = Window::IsLeftMouseButtonDown();
    if (s_GlobalClickCallback)
    {
        if (lmbDownNow && !s_PrevLmb)
        {
            int sx = 0, sy = 0;
            Window::GetCursorScreenPosition(sx, sy);
            s_GlobalClickCallback(sx, sy);
        }
    }
    s_PrevLmb = lmbDownNow;
#endif
}

void Window::Terminate()
{
#if defined(__APPLE__)
    nextEventWaitSeconds = 0.0;
#endif
    if (!s_GlfwInitialized)
        return;

#if defined(_WIN32) || defined(__APPLE__)
    s_DisplayChangeListener.Destroy();
#endif
    glfwTerminate();
    InvalidateMonitors();
    s_GlfwInitialized = false;
}

Window* Window::FromGLFW(GLFWwindow* win)
{
    return win ? reinterpret_cast<Window*>(glfwGetWindowUserPointer(win)) : nullptr;
}

void Window::CheckMonitorChanged()
{
    if (!m_Handle)
        return;
    const int monitorIndex = GetActiveMonitorIndexForWindow(m_Handle);
    if (monitorIndex == m_LastMonitorIndex)
        return;
    m_LastMonitorIndex = monitorIndex;
    if (m_MonitorChanged)
        m_MonitorChanged(m_LastMonitorIndex);
}

void Window::CursorEnterThunk(GLFWwindow* win, int entered)
{
    if (auto* self = FromGLFW(win))
    {
        if (self->m_CursorEnter)
            self->m_CursorEnter(entered == GLFW_TRUE);
    }
}

void Window::FocusThunk(GLFWwindow* win, int focused)
{
    if (auto* self = FromGLFW(win))
    {
        if (self->m_Focus)
            self->m_Focus(focused == GLFW_TRUE);
    }
}

#if defined(__linux__)
namespace
{
// The connection the pointer is asked for on, opened once: opening one is a socket, an authorization and several round
// trips, and these are asked every frame.
Display* PointerDisplay()
{
    static Display* s_Display = XOpenDisplay(nullptr);
    return s_Display;
}
} // namespace
#endif

void Window::GetCursorScreenPosition(int& outX, int& outY)
{
    outX = 0;
    outY = 0;
#if defined(_WIN32)
    POINT p{0, 0};
    if (GetCursorPos(&p))
    {
        outX = p.x;
        outY = p.y;
    }
#elif defined(__APPLE__)
    GE_MacOS_GetCursorScreenPosition(&outX, &outY);
#elif defined(__linux__)
    if (Display* display = PointerDisplay())
    {
        ::Window root = DefaultRootWindow(display);
        ::Window child;
        int rootX, rootY, winX, winY;
        unsigned int mask;
        if (XQueryPointer(display, root, &root, &child, &rootX, &rootY, &winX, &winY, &mask))
        {
            outX = rootX;
            outY = rootY;
        }
    }
#endif
}

bool Window::IsLeftMouseButtonDown()
{
#if defined(_WIN32)
    return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
#elif defined(__APPLE__)
    return GE_MacOS_IsLeftMouseButtonDown();
#elif defined(__linux__)
    if (Display* display = PointerDisplay())
    {
        ::Window root = DefaultRootWindow(display);
        ::Window child;
        int rootX, rootY, winX, winY;
        unsigned int mask = 0;
        XQueryPointer(display, root, &root, &child, &rootX, &rootY, &winX, &winY, &mask);
        return (mask & Button1Mask) != 0;
    }
    return false;
#else
    return false;
#endif
}

bool Window::IsOptionKeyDown()
{
#if defined(_WIN32)
    return (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
#elif defined(__APPLE__)
    return GE_MacOS_IsOptionKeyDown();
#else
    return false;
#endif
}

int Window::GetModifierKeyMask()
{
#if defined(_WIN32)
    int mods = 0;
    if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0)
        mods |= GLFW_MOD_SHIFT;
    if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0)
        mods |= GLFW_MOD_CONTROL;
    if ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0)
        mods |= GLFW_MOD_ALT;
    if ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 ||
        (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0)
        mods |= GLFW_MOD_SUPER;
    return mods;
#elif defined(__APPLE__)
    return GE_MacOS_GetModifierKeyMask();
#elif defined(__linux__)
    // Scroll callbacks run on GLFW's event thread, so reuse its existing X11
    // connection instead of opening and closing a display for every wheel tick.
    Display* display = glfwGetX11Display();
    if (!display)
        return 0;

    ::Window root = DefaultRootWindow(display);
    ::Window rootReturn = 0;
    ::Window childReturn = 0;
    int rootX = 0;
    int rootY = 0;
    int winX = 0;
    int winY = 0;
    unsigned int state = 0;
    const bool queried = XQueryPointer(
        display, root, &rootReturn, &childReturn,
        &rootX, &rootY, &winX, &winY, &state) != 0;
    if (!queried)
        return 0;

    int mods = 0;
    if ((state & ShiftMask) != 0)
        mods |= GLFW_MOD_SHIFT;
    if ((state & ControlMask) != 0)
        mods |= GLFW_MOD_CONTROL;
    if ((state & Mod1Mask) != 0)
        mods |= GLFW_MOD_ALT;
    if ((state & Mod4Mask) != 0)
        mods |= GLFW_MOD_SUPER;
    return mods;
#elif defined(__EMSCRIPTEN__)
    // The browser exposes no modifier query; the mask comes from the flags of
    // the most recent DOM input event, recorded by the window-capture listener
    // installed at window creation. It runs before emscripten's canvas
    // listeners, so a GLFW callback always sees the flags of its own event.
    return EM_ASM_INT({ return Module.__geDomModifierMask | 0; });
#else
    return 0;
#endif
}

void Window::FireTitleBarRightClick(int screenX, int screenY)
{
    if (m_TitleBarRightClick)
        m_TitleBarRightClick(screenX, screenY);
}

#ifdef __APPLE__
static void TitleBarRightClickTrampoline(int screenX, int screenY, void* userData)
{
    auto* self = static_cast<Window*>(userData);
    if (self)
        self->FireTitleBarRightClick(screenX, screenY);
}
#endif

void Window::SetTitleBarRightClickHandler(TitleBarRightClickHandler h)
{
    m_TitleBarRightClick = std::move(h);
#if defined(__APPLE__)
    // Remove any existing monitor
    if (m_TitleBarRightClickMonitor)
    {
        GE_MacOS_RemoveTitleBarRightClickMonitor(m_TitleBarRightClickMonitor);
        m_TitleBarRightClickMonitor = nullptr;
    }
    if (m_TitleBarRightClick && m_Handle)
    {
        id nsWindow = glfwGetCocoaWindow(m_Handle);
        if (nsWindow)
            m_TitleBarRightClickMonitor = GE_MacOS_InstallTitleBarRightClickMonitor(
                (void*)nsWindow, &TitleBarRightClickTrampoline, this);
    }
#elif defined(_WIN32)
    // TODO: WM_NCRBUTTONUP handling for Win32
#endif
}

void Window::StartGlobalClickMonitor(GlobalClickCallback callback)
{
    s_GlobalClickCallback = std::move(callback);
#if defined(_WIN32)
    // Windows: We'll poll using IsLeftMouseButtonDown() in the app update loop
    // The callback will be called from the ColorPickerWindow when it detects a click
    // This is handled differently - see ColorPickerWindow.cpp
#elif defined(__APPLE__)
    if (s_GlobalClickCallback)
        GE_MacOS_StartGlobalClickMonitor(MacOS_GlobalClickCallbackWrapper, nullptr);
    else
        GE_MacOS_StopGlobalClickMonitor();
#elif defined(__linux__)
    // Linux: With pointer grab (from PushGlobalCrosshairCursor), click events
    // are delivered through the normal event system. The callback is stored
    // and will be invoked from the ColorPickerWindow's mouse handler.
#endif
}

void Window::StopGlobalClickMonitor()
{
    s_GlobalClickCallback = nullptr;
#if defined(__APPLE__)
    GE_MacOS_StopGlobalClickMonitor();
#endif
}

void Window::StartGlobalMoveMonitor(GlobalMoveCallback callback)
{
    s_GlobalMoveCallback = std::move(callback);
#if defined(__APPLE__)
    if (s_GlobalMoveCallback)
        GE_MacOS_StartGlobalMoveMonitor(MacOS_GlobalMoveCallbackWrapper, nullptr);
    else
        GE_MacOS_StopGlobalMoveMonitor();
#endif
    // Windows/Linux: Handled via polling or window event handlers
}

void Window::StopGlobalMoveMonitor()
{
    s_GlobalMoveCallback = nullptr;
#if defined(__APPLE__)
    GE_MacOS_StopGlobalMoveMonitor();
#endif
}

// Linux: store grabbed display/cursor for cleanup
#if defined(__linux__)
static Display* s_LinuxGrabbedDisplay = nullptr;
static Cursor s_LinuxCrosshairCursor = None;
#endif

void Window::PushGlobalCrosshairCursor()
{
#if defined(__APPLE__)
    GE_MacOS_PushCrosshairCursor();
#elif defined(_WIN32)
    // NOTE: This changes system cursors globally (affects all apps).
    // We do it because Win32 doesn't provide a newer per-process "global cursor" API.
    // We restore defaults on Pop via SPI_SETCURSORS.
    ++s_Win32GlobalCursorDepth;
    if (s_Win32GlobalCursorDepth == 1)
    {
        SetSystemCursor(LoadCursor(NULL, IDC_CROSS), OCR_NORMAL);
    }
#elif defined(__linux__)
    s_LinuxGrabbedDisplay = XOpenDisplay(nullptr);
    if (s_LinuxGrabbedDisplay)
    {
        ::Window root = DefaultRootWindow(s_LinuxGrabbedDisplay);
        s_LinuxCrosshairCursor = XCreateFontCursor(s_LinuxGrabbedDisplay, XC_crosshair);
        XGrabPointer(s_LinuxGrabbedDisplay, root, False,
                     ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, None, s_LinuxCrosshairCursor, CurrentTime);
        XFlush(s_LinuxGrabbedDisplay);
    }
#endif
}

void Window::PopGlobalCursor()
{
#if defined(__APPLE__)
    GE_MacOS_PopCursor();
#elif defined(_WIN32)
    if (s_Win32GlobalCursorDepth <= 0)
    {
        s_Win32GlobalCursorDepth = 0;
        return;
    }

    --s_Win32GlobalCursorDepth;
    if (s_Win32GlobalCursorDepth == 0)
    {
        // Restore system cursors to defaults (theme/user settings aware).
        SystemParametersInfo(SPI_SETCURSORS, 0, nullptr, 0);
    }
#elif defined(__linux__)
    if (s_LinuxGrabbedDisplay)
    {
        XUngrabPointer(s_LinuxGrabbedDisplay, CurrentTime);
        if (s_LinuxCrosshairCursor != None)
        {
            XFreeCursor(s_LinuxGrabbedDisplay, s_LinuxCrosshairCursor);
            s_LinuxCrosshairCursor = None;
        }
        XFlush(s_LinuxGrabbedDisplay);
        XCloseDisplay(s_LinuxGrabbedDisplay);
        s_LinuxGrabbedDisplay = nullptr;
    }
#endif
}

void Window::SetToolWindowStyle(bool enable)
{
#if defined(_WIN32)
    if (!m_Handle)
        return;
    HWND hwnd = glfwGetWin32Window(m_Handle);
    if (!hwnd)
        return;
    LONG_PTR ex = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    if (enable)
    {
        ex |= WS_EX_TOOLWINDOW;
        ex &= ~WS_EX_APPWINDOW;
    }
    else
    {
        ex &= ~WS_EX_TOOLWINDOW;
        // Do not automatically set APPWINDOW here; caller can decide
    }
    SetWindowLongPtr(hwnd, GWL_EXSTYLE, ex);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE);
#else
    (void)enable;
#endif
}

void Window::SetShowInTaskbar(bool show)
{
#if defined(_WIN32)
    if (!m_Handle)
        return;
    HWND hwnd = glfwGetWin32Window(m_Handle);
    if (!hwnd)
        return;
    LONG_PTR ex = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    if (show)
    {
        ex |= WS_EX_APPWINDOW;
    }
    else
    {
        ex &= ~WS_EX_APPWINDOW;
    }
    SetWindowLongPtr(hwnd, GWL_EXSTYLE, ex);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_NOACTIVATE);
#else
    (void)show;
#endif
}

void Window::SetAlwaysOnTop(bool enable)
{
    m_AlwaysOnTop = enable;
    if (!m_Handle)
        return;
#if defined(_WIN32)
    HWND hwnd = glfwGetWin32Window(m_Handle);
    if (!hwnd)
        return;
    SetWindowPos(hwnd, enable ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#elif defined(__APPLE__)
    id nsWindow = glfwGetCocoaWindow(m_Handle);
    if (nsWindow)
        GE_MacOS_SetWindowAlwaysOnTop((void*)nsWindow, enable);
#elif defined(__linux__)
    Display* display = glfwGetX11Display();
    ::Window window = glfwGetX11Window(m_Handle);
    if (!display || !window)
        return;
    
    Atom wmState = XInternAtom(display, "_NET_WM_STATE", False);
    Atom wmStateAbove = XInternAtom(display, "_NET_WM_STATE_ABOVE", False);
    
    XEvent event = {};
    event.type = ClientMessage;
    event.xclient.window = window;
    event.xclient.message_type = wmState;
    event.xclient.format = 32;
    event.xclient.data.l[0] = enable ? 1 : 0; // _NET_WM_STATE_ADD or _NET_WM_STATE_REMOVE
    event.xclient.data.l[1] = (long)wmStateAbove;
    event.xclient.data.l[2] = 0;
    event.xclient.data.l[3] = 1; // Source indication: normal application
    
    XSendEvent(display, DefaultRootWindow(display), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &event);
    XFlush(display);
#else
    (void)enable;
#endif
}

void Window::SetIcon(const unsigned char* pixels, int width, int height)
{
    if (!m_Handle)
        return;

    if (!pixels || width <= 0 || height <= 0)
    {
        // Reset to default icon
        glfwSetWindowIcon(m_Handle, 0, nullptr);
        return;
    }

    GLFWimage image;
    image.width = width;
    image.height = height;
    image.pixels = const_cast<unsigned char*>(pixels);
    glfwSetWindowIcon(m_Handle, 1, &image);
}

void Window::CursorPosThunk(GLFWwindow* win, double x, double y)
{
    if (auto* self = FromGLFW(win))
    {
#if defined(__EMSCRIPTEN__)
        self->m_HasWebDragCursor = false;
#endif
        if (self->m_MouseMove)
            self->m_MouseMove(static_cast<float>(x), static_cast<float>(y));
    }
}

void Window::ScrollThunk(GLFWwindow* win, double xoff, double yoff)
{
    if (auto* self = FromGLFW(win))
    {
        if (self->m_Scroll)
            self->m_Scroll(
                static_cast<float>(xoff), static_cast<float>(yoff),
                GetModifierKeyMask());
    }
}
void Window::WindowPosThunk(GLFWwindow* win, int x, int y)
{
    Window* self = FromGLFW(win);
    if (!self)
        return;
    if (self->m_Position)
        self->m_Position(x, y);
    self->CheckMonitorChanged();
}

void Window::FramebufferSizeThunk(GLFWwindow* win, int width, int height)
{
    if (auto* self = FromGLFW(win))
    {
        if (self->m_FramebufferSize)
            self->m_FramebufferSize(width, height);
        self->CheckMonitorChanged();
        // Cocoa can resize a layer without invalidating its contents. The
        // framebuffer notification is the authoritative live-size change.
        if (width > 0 && height > 0)
            RefreshThunk(win);
    }
}

void Window::CloseThunk(GLFWwindow* win)
{
    auto* self = FromGLFW(win);
    if (!self || !self->m_CloseRequestedHandler)
        return;
    // A close handler can enter a native modal loop or trigger a refresh.
    // Keep the window open until it accepts the request.
    glfwSetWindowShouldClose(win, GLFW_FALSE);
    if (!self->m_CloseRequestedHandler())
        glfwSetWindowShouldClose(win, GLFW_TRUE);
}

void Window::DropThunk(GLFWwindow* win, int count, const char** paths)
{
    auto* self = FromGLFW(win);
    if (!self || !self->m_FileDrop || count <= 0 || !paths)
        return;

#if defined(__EMSCRIPTEN__)
    // Finder/OS drags emit dragover/drop, not mousemove. Apply the last HTML5
    // pointer so the Assets panel hit-test matches where the files were released.
    if (EM_ASM_INT({ return Module.__geDropCursorValid ? 1 : 0; }))
    {
        const float x = static_cast<float>(EM_ASM_DOUBLE({ return Module.__geDropCursorX || 0; }));
        const float y = static_cast<float>(EM_ASM_DOUBLE({ return Module.__geDropCursorY || 0; }));
        self->m_HasWebDragCursor = true;
        self->m_WebDragCursorX = x;
        self->m_WebDragCursorY = y;
        if (self->m_MouseMove)
            self->m_MouseMove(x, y);
    }
#endif

    std::vector<std::filesystem::path> dropped;
    dropped.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
    {
        if (!paths[i] || paths[i][0] == '\0')
            continue;
        std::filesystem::path path{std::u8string_view{reinterpret_cast<const char8_t*>(paths[i])}};
#if defined(__EMSCRIPTEN__)
        path = ResolveWebDroppedPath(std::move(path));
        if (path.empty())
            continue;
#endif
        dropped.push_back(std::move(path));
    }
    if (!dropped.empty())
        self->m_FileDrop(dropped);
}

#if defined(__EMSCRIPTEN__)
void Window::ApplyWebDragCursor()
{
    if (!EM_ASM_INT({ return Module.__geDropCursorFresh ? 1 : 0; }))
        return;
    const float x = static_cast<float>(EM_ASM_DOUBLE({ return Module.__geDropCursorX || 0; }));
    const float y = static_cast<float>(EM_ASM_DOUBLE({ return Module.__geDropCursorY || 0; }));
    EM_ASM({ Module.__geDropCursorFresh = 0; });
    m_HasWebDragCursor = true;
    m_WebDragCursorX = x;
    m_WebDragCursorY = y;
    if (m_MouseMove)
        m_MouseMove(x, y);
}

std::filesystem::path Window::ResolveWebDroppedPath(std::filesystem::path path)
{
    std::error_code ec;
    if (std::filesystem::exists(path, ec))
        return path.lexically_normal();

    const auto name = path.filename();
    if (name.empty())
        return {};

    const std::filesystem::path dropRoot{"/.glfw_dropped_files"};
    if (!std::filesystem::exists(dropRoot, ec))
        return {};

    for (auto it = std::filesystem::recursive_directory_iterator(dropRoot, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); ++it)
    {
        if (it->path().filename() == name)
            return it->path().lexically_normal();
    }
    return {};
}
#endif

void Window::MouseButtonThunk(GLFWwindow* win, int button, int action, int mods)
{
    if (auto* self = FromGLFW(win))
    {
#if !defined(_WIN32)
        // Button events carry client coordinates on AppKit. Apply them to both
        // halves of the gesture so release hit testing uses the release location.
        if (self->m_MouseMove)
        {
            double cx = 0.0;
            double cy = 0.0;
            bool hasPosition = false;
#if defined(__APPLE__)
            hasPosition = GE_MacOS_GetMouseButtonEventPosition(glfwGetCocoaWindow(win), button, &cx, &cy);
#endif
            // Focus changes can emit cursor-leave sentinels before a press.
            if (!hasPosition && action == GLFW_PRESS)
            {
                glfwGetCursorPos(win, &cx, &cy);
                hasPosition = true;
            }
            if (hasPosition)
                self->m_MouseMove(static_cast<float>(cx), static_cast<float>(cy));
        }
#endif
#if defined(__linux__)
        if (action == GLFW_PRESS)
            ReturnWebViewFocus(win);
#endif
        if (self->m_MouseButton)
            self->m_MouseButton(button, action == GLFW_PRESS, mods);
    }
}

void Window::CharThunk(GLFWwindow* win, unsigned int codepoint)
{
    if (auto* self = FromGLFW(win))
    {
        if (self->m_Char)
            self->m_Char(codepoint);
    }
}

void Window::KeyThunk(GLFWwindow* win, int key, int scancode, int action, int mods)
{
    (void)scancode;
    if (auto* self = FromGLFW(win))
    {
        if (self->m_Key)
            self->m_Key(key, action, mods);
    }
}

uint32_t Window::GetScreenPixelColor(int screenX, int screenY)
{
#if defined(_WIN32)
    HDC hdc = GetDC(NULL);
    if (!hdc)
        return 0;
    COLORREF color = GetPixel(hdc, screenX, screenY);
    ReleaseDC(NULL, hdc);
    if (color == CLR_INVALID)
        return 0;
    // COLORREF is 0x00BBGGRR, convert to ARGB 0xAARRGGBB
    uint8_t r = GetRValue(color);
    uint8_t g = GetGValue(color);
    uint8_t b = GetBValue(color);
    return (0xFFu << 24) | (r << 16) | (g << 8) | b;
#elif defined(__APPLE__)
    return GE_MacOS_GetScreenPixelColor(screenX, screenY);
#elif defined(__linux__)
    Display* display = XOpenDisplay(nullptr);
    if (!display)
        return 0;
    
    ::Window root = DefaultRootWindow(display);
    XImage* image = XGetImage(display, root, screenX, screenY, 1, 1, AllPlanes, ZPixmap);
    if (!image)
    {
        XCloseDisplay(display);
        return 0;
    }
    
    unsigned long pixel = XGetPixel(image, 0, 0);
    XDestroyImage(image);
    XCloseDisplay(display);
    
    // Extract RGB from pixel (format depends on visual, assume 24/32-bit RGB)
    uint8_t r = (pixel >> 16) & 0xFF;
    uint8_t g = (pixel >> 8) & 0xFF;
    uint8_t b = pixel & 0xFF;
    return (0xFFu << 24) | (r << 16) | (g << 8) | b;
#else
    (void)screenX;
    (void)screenY;
    return 0;
#endif
}

void Window::SetCursor(CursorType type)
{
    if (!m_Handle)
        return;

#if defined(__EMSCRIPTEN__)
    GeWebSetCanvasCursor(WebCanvasCssCursor(type));
    return;
#endif

    // Destroy previous custom cursor if any
    if (m_Cursor)
    {
        glfwDestroyCursor(m_Cursor);
        m_Cursor = nullptr;
    }

    m_CursorHidden = type == CursorType::Hidden;
    if (!m_CursorLocked)
        glfwSetInputMode(m_Handle, GLFW_CURSOR, m_CursorHidden ? GLFW_CURSOR_HIDDEN : GLFW_CURSOR_NORMAL);
    if (m_CursorHidden)
        return;

    int glfwShape = GLFW_ARROW_CURSOR;
    switch (type)
    {
        case CursorType::Arrow:     glfwShape = GLFW_ARROW_CURSOR; break;
        case CursorType::IBeam:     glfwShape = GLFW_IBEAM_CURSOR; break;
        case CursorType::Crosshair: glfwShape = GLFW_CROSSHAIR_CURSOR; break;
        case CursorType::Hand:      glfwShape = GLFW_HAND_CURSOR; break;
        case CursorType::HResize:   glfwShape = GLFW_HRESIZE_CURSOR; break;
        case CursorType::VResize:   glfwShape = GLFW_VRESIZE_CURSOR; break;
        case CursorType::Grab:
        case CursorType::Grabbing:
            glfwShape = GLFW_HAND_CURSOR;
            break;
        case CursorType::Move:
        case CursorType::NotAllowed:
            glfwShape = GLFW_ARROW_CURSOR;
            break;
#if defined(GLFW_RESIZE_NWSE_CURSOR)
        // 3.4 name; emscripten's GLFW header is 3.3 (crosshair is the closest 3.3 shape).
        case CursorType::NorthwestSoutheastResize: glfwShape = GLFW_RESIZE_NWSE_CURSOR; break;
#else
        case CursorType::NorthwestSoutheastResize: glfwShape = GLFW_CROSSHAIR_CURSOR; break;
#endif
        default: break;
    }

    m_Cursor = glfwCreateStandardCursor(glfwShape);
    if (m_Cursor)
        glfwSetCursor(m_Handle, m_Cursor);
}

void Window::ResetCursor()
{
    if (!m_Handle)
        return;

#if defined(__EMSCRIPTEN__)
    GeWebSetCanvasCursor("default");
    return;
#endif

    if (m_Cursor)
    {
        glfwDestroyCursor(m_Cursor);
        m_Cursor = nullptr;
    }

    m_CursorHidden = false;
    if (!m_CursorLocked)
        glfwSetInputMode(m_Handle, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    glfwSetCursor(m_Handle, nullptr); // reset to default
}

void Window::LockCursor(LockedCursorMotion motion)
{
    if (!m_Handle)
        return;

#if defined(__EMSCRIPTEN__)
    // A browser grants pointer lock only inside a user gesture, which this
    // per-frame call is not.
    (void)motion;
    return;
#endif

    if (!m_CursorLocked)
        glfwSetInputMode(m_Handle, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    m_CursorLocked = true;
    if (glfwRawMouseMotionSupported())
        glfwSetInputMode(m_Handle, GLFW_RAW_MOUSE_MOTION, motion == LockedCursorMotion::Raw ? GLFW_TRUE : GLFW_FALSE);
}

void Window::UnlockCursor()
{
    if (!m_Handle || !m_CursorLocked)
        return;

    m_CursorLocked = false;
    if (glfwRawMouseMotionSupported())
        glfwSetInputMode(m_Handle, GLFW_RAW_MOUSE_MOTION, GLFW_FALSE);
    glfwSetInputMode(m_Handle, GLFW_CURSOR, m_CursorHidden ? GLFW_CURSOR_HIDDEN : GLFW_CURSOR_NORMAL);
}

} // namespace Platform
} // namespace GameEngine
