#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Starter {

/// A complete application version on disk.
struct Version
{
    std::string Label;
    /// The sequence of the index that installed it: the highest is the newest.
    std::int64_t Sequence = 0;
    std::filesystem::path Folder;
};

/// The installed versions and how they started, in the layout of GameEngine.Updates (InstallLayout).
class Install
{
public:
    explicit Install(std::filesystem::path root);

    const std::filesystem::path& GetRoot() const { return m_Root; }

    /// The complete versions, newest first.
    std::vector<Version> GetVersions() const;

    /// The version said that it started well.
    bool IsConfirmed(const std::string& label) const;

    /// The version did not start, and another was started instead.
    bool HasFailed(const std::string& label) const;
    void MarkFailed(const std::string& label, std::string_view why) const;

    /// How often the version was started without saying that it started well. Kept on disk before each try, so a try that
    /// takes the computer down counts.
    int GetTries(const std::string& label) const;
    void SetTries(const std::string& label, int tries) const;

private:
    std::filesystem::path HealthFile(const std::string& label, std::string_view kind) const;

    std::filesystem::path m_Root;
};

/// "key=value" lines, in order. '#' starts a comment line.
std::vector<std::pair<std::string, std::string>> ReadPairs(const std::filesystem::path& file);

/// Whether text is a version label: letters, digits, '.' and '-', one digit at least, no '.' or '-' at either end.
bool IsLabel(std::string_view text);

} // namespace Starter
