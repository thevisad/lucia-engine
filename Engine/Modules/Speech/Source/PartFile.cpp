#include "PartFile.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>

namespace GameEngine::Speech
{

bool ReadPartFile(const nlohmann::json& entry, const std::filesystem::path& folder, std::string& path, std::string& error)
{
    if (!entry.is_object() || !entry.contains("path") || !entry["path"].is_string())
    {
        error = "a file entry names no path";
        return false;
    }
    const std::filesystem::path named(entry["path"].get<std::string>());
    if (named.is_absolute() || std::any_of(named.begin(), named.end(), [](const auto& part) { return part == ".."; }))
    {
        error = std::format("{} leaves the part's folder", named.string());
        return false;
    }
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(folder / named, ec);
    if (ec || (entry.contains("bytes") && entry["bytes"].is_number_unsigned() && entry["bytes"].get<std::uintmax_t>() != size))
    {
        error = std::format("{} is {}", (folder / named).string(), ec ? "not there" : "not the size it should be");
        return false;
    }
    path = (folder / named).string();
    return true;
}

} // namespace GameEngine::Speech
