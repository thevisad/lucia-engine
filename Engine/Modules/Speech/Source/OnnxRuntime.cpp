#include "OnnxRuntime.h"

#include "Logger/Logger.h"

#include <cstdlib>
#include <filesystem>
#include <format>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace GameEngine::Speech
{

namespace
{
#if defined(_WIN32)
constexpr const char* kLibrary = "onnxruntime.dll";
constexpr const char* kGpuLibrary = "onnxruntime_providers_webgpu.dll";
#elif defined(__APPLE__)
constexpr const char* kLibrary = "libonnxruntime.1.dylib";
constexpr const char* kGpuLibrary = "libonnxruntime_providers_webgpu.dylib";
#else
constexpr const char* kLibrary = "libonnxruntime.so.1";
constexpr const char* kGpuLibrary = "libonnxruntime_providers_webgpu.so";
#endif
constexpr const char* kGpuProvider = "WebGPU";

// A function of this module, to find the folder it is in.
void Here()
{
}

#ifdef _WIN32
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

using ApiBase = const OrtApiBase*(ORT_API_CALL*)();

ApiBase OpenLibrary(const std::filesystem::path& path, std::string& error)
{
    const HMODULE handle = LoadLibraryW(path.c_str());
    if (handle == nullptr)
        error = std::format("{} cannot be loaded (error {})", path.string(), GetLastError());
    return handle == nullptr ? nullptr : reinterpret_cast<ApiBase>(reinterpret_cast<void*>(GetProcAddress(handle, "OrtGetApiBase")));
}
#else
std::filesystem::path Folder()
{
    Dl_info information{};
    if (dladdr(reinterpret_cast<const void*>(&Here), &information) == 0 || information.dli_fname == nullptr)
        return {};
    return std::filesystem::path(information.dli_fname).parent_path();
}

using ApiBase = const OrtApiBase* (*)();

ApiBase OpenLibrary(const std::filesystem::path& path, std::string& error)
{
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr)
        error = std::format("ONNX Runtime cannot be loaded ({})", dlerror());
    return handle == nullptr ? nullptr : reinterpret_cast<ApiBase>(dlsym(handle, "OrtGetApiBase"));
}
#endif

void ORT_API_CALL Log(void*, OrtLoggingLevel level, const char*, const char*, const char*, const char* message)
{
    if (level >= ORT_LOGGING_LEVEL_ERROR)
        Logger::Log::Error("Speech: {}", std::string_view(message));
}
} // namespace

bool OnnxRuntime::Ok(OrtStatus* status, std::string& error) const
{
    if (status == nullptr)
        return true;
    error = m_Api->GetErrorMessage(status);
    m_Api->ReleaseStatus(status);
    return false;
}

bool OnnxRuntime::LoadFrom(std::string& error)
{
    const std::filesystem::path path = Folder() / kLibrary;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
    {
        error = std::format("ONNX Runtime is not installed beside the game ({})", path.string());
        return false;
    }
    const ApiBase base = OpenLibrary(path, error);
    if (base == nullptr)
    {
        if (error.empty())
            error = std::format("{} is not ONNX Runtime", path.string());
        return false;
    }
    m_Api = base()->GetApi(ORT_API_VERSION);
    if (m_Api == nullptr)
    {
        error = std::format("ONNX Runtime {} is older than {}", base()->GetVersionString(), ORT_API_VERSION);
        return false;
    }
    if (!Ok(m_Api->CreateEnvWithCustomLogger(&Log, nullptr, ORT_LOGGING_LEVEL_WARNING, "engine", &m_Environment), error))
        return false;
    // Some builds of the runtime report their use to its maker. This one does not, and is told not to.
    std::string ignored;
    Ok(m_Api->DisableTelemetryEvents(m_Environment), ignored);
    FindGpu();
    return true;
}

void OnnxRuntime::FindGpu()
{
    if (const char* setting = std::getenv("GE_SPEECH_GPU"); setting != nullptr && std::string_view(setting) == "0")
        return;
    const std::filesystem::path path = Folder() / kGpuLibrary;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        return;
    std::string error;
    if (!Ok(m_Api->RegisterExecutionProviderLibrary(m_Environment, kGpuProvider, path.c_str()), error))
    {
        Logger::Log::Warning("Speech: no GPU: {}", error);
        return;
    }
    const OrtEpDevice* const* devices = nullptr;
    std::size_t count = 0;
    if (!Ok(m_Api->GetEpDevices(m_Environment, &devices, &count), error))
        return;
    for (std::size_t index = 0; index < count; ++index)
    {
        const OrtHardwareDevice* hardware = m_Api->EpDevice_Device(devices[index]);
        if (std::string_view(m_Api->EpDevice_EpName(devices[index])).find("WebGpu") == std::string_view::npos ||
            m_Api->HardwareDevice_Type(hardware) != OrtHardwareDeviceType_GPU)
            continue;
        const char* said = m_Api->GetKeyValue(m_Api->HardwareDevice_Metadata(hardware), "Discrete");
        // An integrated GPU draws the game, and is no faster than the processor at this.
        if (said != nullptr && std::string_view(said) == "1")
        {
            m_Gpu = devices[index];
            return;
        }
    }
}

const OnnxRuntime* OnnxRuntime::Load(std::string& error)
{
    struct Loaded
    {
        OnnxRuntime runtime;
        std::string error;
    };
    // Never destroyed: its library and its sessions may outlive the engine's own globals.
    static const Loaded* loaded = []
    {
        auto* made = new Loaded();
        if (!made->runtime.LoadFrom(made->error) && made->error.empty())
            made->error = "ONNX Runtime cannot be used";
        return made;
    }();
    error = loaded->error;
    return loaded->error.empty() ? &loaded->runtime : nullptr;
}

} // namespace GameEngine::Speech
