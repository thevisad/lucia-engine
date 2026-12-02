#pragma once

#include <filesystem>
#include <string_view>

namespace GameEngine {

/// File name of the NativeAOT-compiled C# gameplay library in a packaged game.
///
/// The build pipeline stages it next to the Player executable (Contents/MacOS
/// inside a mac bundle). Its presence there is what makes the Player skip
/// CoreCLR, and ManagedSystemBridge loads it by this name. On Android it is one
/// of the APK's native libraries, which the package installer extracts only when
/// the name has the lib prefix.
#if defined(_WIN32)
inline constexpr std::string_view kNativeAotScriptsLibraryName = "GameEngine.Scripts.native.dll";
#elif defined(__APPLE__)
inline constexpr std::string_view kNativeAotScriptsLibraryName = "GameEngine.Scripts.native.dylib";
#elif defined(__ANDROID__)
inline constexpr std::string_view kNativeAotScriptsLibraryName = "libGameEngine.Scripts.native.so";
#else
inline constexpr std::string_view kNativeAotScriptsLibraryName = "GameEngine.Scripts.native.so";
#endif

/// Where the Player looks for the NativeAOT scripts library: the executable's directory, or on
/// Android the app's native library directory (the directory of the engine library), because an
/// app may not map code from its writable data directory. Empty when the directory is unknown.
std::filesystem::path NativeAotScriptsLibraryPath();

} // namespace GameEngine
