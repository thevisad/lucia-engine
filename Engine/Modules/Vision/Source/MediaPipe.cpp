#include "MediaPipe.h"

#include "Logger/Logger.h"

#include <filesystem>
#include <format>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace GameEngine::Vision
{

namespace
{
#if defined(_WIN32)
constexpr const char* kLibrary = "mediapipe_vision.dll";
#elif defined(__APPLE__)
constexpr const char* kLibrary = "libmediapipe_vision.dylib";
#else
constexpr const char* kLibrary = "libmediapipe_vision.so";
#endif

// A function of this module, to find the folder it is in.
void Here()
{
}

#ifdef _WIN32
using Handle = HMODULE;

std::filesystem::path Folder()
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&Here), &module))
        return {};
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    return std::filesystem::path(std::wstring(path, length)).parent_path();
}

Handle OpenLibrary(const std::filesystem::path& path, std::string& error)
{
    const Handle handle = LoadLibraryW(path.c_str());
    if (handle == nullptr)
        error = std::format("{} cannot be loaded (error {})", path.string(), GetLastError());
    return handle;
}

void* Find(Handle library, const char* name)
{
    return reinterpret_cast<void*>(GetProcAddress(library, name));
}
#else
using Handle = void*;

std::filesystem::path Folder()
{
    Dl_info information{};
    if (dladdr(reinterpret_cast<const void*>(&Here), &information) == 0 || information.dli_fname == nullptr)
        return {};
    return std::filesystem::path(information.dli_fname).parent_path();
}

Handle OpenLibrary(const std::filesystem::path& path, std::string& error)
{
    const Handle handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr)
        error = std::format("MediaPipe cannot be loaded ({})", dlerror());
    return handle;
}

void* Find(Handle library, const char* name)
{
    return dlsym(library, name);
}
#endif

template <typename Function>
void Bind(Handle library, const char* name, Function& function, std::string& missing)
{
    function = reinterpret_cast<Function>(Find(library, name));
    if (function == nullptr)
        missing = name;
}

struct Loaded
{
    MediaPipe library;
    std::string error;
};

Loaded LoadOnce()
{
    Loaded loaded;
    MediaPipe& made = loaded.library;
    const std::filesystem::path path = Folder() / kLibrary;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
    {
        loaded.error = std::format("MediaPipe is not installed beside the game ({})", path.string());
        return loaded;
    }
    const Handle library = OpenLibrary(path, loaded.error);
    if (library == nullptr)
        return loaded;
    std::string missing;
    Bind(library, "MpErrorFree", made.ErrorFree, missing);
    Bind(library, "MpImageCreateFromUint8Data", made.ImageCreate, missing);
    Bind(library, "MpImageFree", made.ImageFree, missing);
    Bind(library, "MpFaceLandmarkerCreate", made.FaceCreate, missing);
    Bind(library, "MpFaceLandmarkerDetectForVideo", made.FaceDetect, missing);
    Bind(library, "MpFaceLandmarkerCloseResult", made.FaceCloseResult, missing);
    Bind(library, "MpFaceLandmarkerClose", made.FaceClose, missing);
    Bind(library, "MpGestureRecognizerCreate", made.HandCreate, missing);
    Bind(library, "MpGestureRecognizerRecognizeForVideo", made.HandDetect, missing);
    Bind(library, "MpGestureRecognizerCloseResult", made.HandCloseResult, missing);
    Bind(library, "MpGestureRecognizerClose", made.HandClose, missing);
    Bind(library, "MpPoseLandmarkerCreate", made.BodyCreate, missing);
    Bind(library, "MpPoseLandmarkerDetectForVideo", made.BodyDetect, missing);
    Bind(library, "MpPoseLandmarkerCloseResult", made.BodyCloseResult, missing);
    Bind(library, "MpPoseLandmarkerClose", made.BodyClose, missing);
    Bind(library, "MpObjectDetectorCreate", made.ObjectCreate, missing);
    Bind(library, "MpObjectDetectorDetectForVideo", made.ObjectDetect, missing);
    Bind(library, "MpObjectDetectorCloseResult", made.ObjectCloseResult, missing);
    Bind(library, "MpObjectDetectorClose", made.ObjectClose, missing);
    if (!missing.empty())
        loaded.error = std::format("{} has no {}", path.string(), missing);
    return loaded;
}
} // namespace

const MediaPipe* MediaPipe::Load(std::string& error)
{
    static const Loaded loaded = LoadOnce();
    error = loaded.error;
    return loaded.error.empty() ? &loaded.library : nullptr;
}

} // namespace GameEngine::Vision
