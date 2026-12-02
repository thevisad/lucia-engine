#pragma once

#include <nlohmann/json_fwd.hpp>

#include <filesystem>
#include <string>

namespace GameEngine::Speech
{

/// The whole path of a file that a part's description names as {"path", "bytes"}: false, with the reason in `error`, for a
/// path that leaves the part's folder, or a file that is not there with the size named.
bool ReadPartFile(const nlohmann::json& entry, const std::filesystem::path& folder, std::string& path, std::string& error);

} // namespace GameEngine::Speech
