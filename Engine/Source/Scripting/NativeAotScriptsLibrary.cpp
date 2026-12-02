#include "Scripting/NativeAotScriptsLibrary.h"

#include "Core/ApplicationPaths.h"

#if defined(__ANDROID__)
#include <dlfcn.h>
#endif

namespace GameEngine
{

std::filesystem::path NativeAotScriptsLibraryPath()
{
#if defined(__ANDROID__)
    // The installer extracts every library of the APK into one directory; the engine library is one of them.
    Dl_info engineLibrary{};
    if (dladdr(reinterpret_cast<const void*>(&NativeAotScriptsLibraryPath), &engineLibrary) == 0 ||
        engineLibrary.dli_fname == nullptr)
        return {};
    return std::filesystem::path(engineLibrary.dli_fname).parent_path() / kNativeAotScriptsLibraryName;
#else
    return ApplicationPaths::GetExecutableDirectory() / kNativeAotScriptsLibraryName;
#endif
}

} // namespace GameEngine
