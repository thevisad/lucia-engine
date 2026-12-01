#include "Platform/DesktopWindows.h"

#if defined(_WIN32)
#include <windows.h>

#include <dwmapi.h>
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#include <CoreGraphics/CoreGraphics.h>

#include <unistd.h>
#endif
#elif defined(__linux__) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
#include <X11/Xatom.h>
#include <X11/Xlib.h>

#include <algorithm>
#include <cstring>
#include <unistd.h>
#endif

namespace GameEngine::Platform
{

#if defined(_WIN32)

namespace
{
BOOL CALLBACK CollectWindow(HWND window, LPARAM out)
{
    if (!IsWindowVisible(window) || IsIconic(window))
        return TRUE;
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (process == GetCurrentProcessId())
        return TRUE;
    // Tool windows, the shell's own and windows of another virtual desktop (cloaked) are none the user sees as one.
    if ((GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) != 0 || GetWindowTextLengthW(window) == 0)
        return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked != 0)
        return TRUE;
    wchar_t name[64] = {};
    GetClassNameW(window, name, 64);
    if (wcscmp(name, L"Progman") == 0 || wcscmp(name, L"WorkerW") == 0 || wcscmp(name, L"Shell_TrayWnd") == 0)
        return TRUE;
    RECT rect{};
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof rect)) && !GetWindowRect(window, &rect))
        return TRUE;
    if (rect.right > rect.left && rect.bottom > rect.top)
        reinterpret_cast<std::vector<DesktopWindow>*>(out)->push_back({rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top});
    return TRUE;
}
} // namespace

std::vector<DesktopWindow> EnumerateDesktopWindows()
{
    std::vector<DesktopWindow> windows;
    EnumWindows(&CollectWindow, reinterpret_cast<LPARAM>(&windows)); // top to bottom
    return windows;
}

#elif defined(__APPLE__) && TARGET_OS_OSX

std::vector<DesktopWindow> EnumerateDesktopWindows()
{
    std::vector<DesktopWindow> windows;
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (list == nullptr)
        return windows;
    const auto number = [](CFDictionaryRef info, CFStringRef key)
    {
        int value = -1;
        if (const auto ref = static_cast<CFNumberRef>(CFDictionaryGetValue(info, key)))
            CFNumberGetValue(ref, kCFNumberIntType, &value);
        return value;
    };
    for (CFIndex i = 0; i < CFArrayGetCount(list); ++i)
    {
        const auto info = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(list, i));
        // Layer 0 holds ordinary windows; menus, the Dock and status items are on others.
        if (number(info, kCGWindowLayer) != 0 || number(info, kCGWindowOwnerPID) == static_cast<int>(getpid()))
            continue;
        const auto bounds = static_cast<CFDictionaryRef>(CFDictionaryGetValue(info, kCGWindowBounds));
        CGRect rect{};
        if (bounds != nullptr && CGRectMakeWithDictionaryRepresentation(bounds, &rect) && rect.size.width >= 1 && rect.size.height >= 1)
            windows.push_back({static_cast<int>(rect.origin.x), static_cast<int>(rect.origin.y), static_cast<int>(rect.size.width),
                               static_cast<int>(rect.size.height)});
    }
    CFRelease(list);
    return windows;
}

#elif defined(__linux__) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)

namespace
{
// A window may close while it is asked about; that is no error here.
int IgnoreXError(Display*, XErrorEvent*) { return 0; }

struct Property
{
    unsigned char* data = nullptr;
    unsigned long count = 0;
    Property(Display* display, ::Window window, const char* name, Atom type)
    {
        Atom actual = None;
        int format = 0;
        unsigned long left = 0;
        const Atom atom = XInternAtom(display, name, True);
        if (atom != None && XGetWindowProperty(display, window, atom, 0, 4096, False, type, &actual, &format, &count, &left, &data) != Success)
            count = 0;
        if (format != 32)
            count = 0;
    }
    ~Property()
    {
        if (data != nullptr)
            XFree(data);
    }
    Property(const Property&) = delete;
    Property& operator=(const Property&) = delete;
    // Format 32 is an array of long, whatever a long's size.
    long operator[](unsigned long i) const { return reinterpret_cast<const long*>(data)[i]; }
    bool Has(Atom atom) const
    {
        for (unsigned long i = 0; i < count; ++i)
            if (static_cast<Atom>((*this)[i]) == atom)
                return atom != None;
        return false;
    }
};

bool IsOrdinary(Display* display, ::Window window)
{
    const Property state(display, window, "_NET_WM_STATE", XA_ATOM);
    if (state.Has(XInternAtom(display, "_NET_WM_STATE_HIDDEN", True)))
        return false;
    const Property type(display, window, "_NET_WM_WINDOW_TYPE", XA_ATOM);
    return type.count == 0 || type.Has(XInternAtom(display, "_NET_WM_WINDOW_TYPE_NORMAL", True)) ||
           type.Has(XInternAtom(display, "_NET_WM_WINDOW_TYPE_DIALOG", True));
}
} // namespace

std::vector<DesktopWindow> EnumerateDesktopWindows()
{
    std::vector<DesktopWindow> windows;
    static Display* s_Display = XOpenDisplay(nullptr);
    if (s_Display == nullptr)
        return windows;
    Display* display = s_Display;
    XErrorHandler previous = XSetErrorHandler(&IgnoreXError);
    const ::Window root = DefaultRootWindow(display);
    const Property stack(display, root, "_NET_CLIENT_LIST_STACKING", XA_WINDOW);
    for (unsigned long i = stack.count; i-- > 0;) // the list is bottom to top
    {
        const auto window = static_cast<::Window>(stack[i]);
        const Property process(display, window, "_NET_WM_PID", XA_CARDINAL);
        if (process.count > 0 && process[0] == static_cast<long>(getpid()))
            continue;
        XWindowAttributes attributes{};
        if (XGetWindowAttributes(display, window, &attributes) == 0 || attributes.map_state != IsViewable || !IsOrdinary(display, window))
            continue;
        int x = 0, y = 0;
        ::Window child = None;
        if (XTranslateCoordinates(display, window, root, 0, 0, &x, &y, &child) == False)
            continue;
        DesktopWindow found{x, y, attributes.width, attributes.height};
        // The window manager's frame is around the client area; a client that draws its own frame draws its shadow too.
        if (const Property frame(display, window, "_NET_FRAME_EXTENTS", XA_CARDINAL); frame.count >= 4)
        {
            found.x -= static_cast<int>(frame[0]);
            found.y -= static_cast<int>(frame[2]);
            found.width += static_cast<int>(frame[0] + frame[1]);
            found.height += static_cast<int>(frame[2] + frame[3]);
        }
        if (const Property shadow(display, window, "_GTK_FRAME_EXTENTS", XA_CARDINAL); shadow.count >= 4)
        {
            found.x += static_cast<int>(shadow[0]);
            found.y += static_cast<int>(shadow[2]);
            found.width -= static_cast<int>(shadow[0] + shadow[1]);
            found.height -= static_cast<int>(shadow[2] + shadow[3]);
        }
        if (found.width > 0 && found.height > 0)
            windows.push_back(found);
    }
    XSync(display, False);
    XSetErrorHandler(previous);
    return windows;
}

#else

std::vector<DesktopWindow> EnumerateDesktopWindows()
{
    return {};
}

#endif

} // namespace GameEngine::Platform
