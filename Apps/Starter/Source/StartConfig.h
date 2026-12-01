#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Starter {

/// How a version starts: the starter.conf in its folder. "{version}" and "{install}" in an argument or a variable stand for
/// the version's folder and the install folder.
struct StartConfig
{
    /// The program, inside the version's folder.
    std::filesystem::path Program;
    std::vector<std::string> Arguments;
    std::vector<std::pair<std::string, std::string>> Environment;
    /// How long the version may take to say that it started well.
    int ConfirmSeconds = 180;
};

/// Reads the version's starter.conf. Nothing when it names no program in the version's folder.
std::optional<StartConfig> ReadStartConfig(const std::filesystem::path& version, const std::filesystem::path& install);

/// A path as UTF-8, and back.
std::string ToUtf8(const std::filesystem::path& path);
std::filesystem::path FromUtf8(const std::string& text);

} // namespace Starter
