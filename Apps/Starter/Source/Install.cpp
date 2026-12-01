#include "Install.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <system_error>

namespace Starter {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kLabelLimit = 64;
constexpr std::string_view kPartialSuffix = ".partial";

bool IsDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool IsLabelCharacter(char c)
{
    return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-';
}

std::string_view Trim(std::string_view text)
{
    const auto first = text.find_first_not_of(" \t\r\xEF\xBB\xBF");
    if (first == std::string_view::npos)
        return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

template <typename T> bool ParseNumber(std::string_view text, T& number)
{
    const auto result = std::from_chars(text.data(), text.data() + text.size(), number);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

void WriteFile(const fs::path& file, std::string_view text)
{
    std::error_code ignored;
    fs::create_directories(file.parent_path(), ignored);
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

} // namespace

std::vector<std::pair<std::string, std::string>> ReadPairs(const fs::path& file)
{
    std::vector<std::pair<std::string, std::string>> pairs;
    std::ifstream stream(file, std::ios::binary);
    std::string line;
    while (std::getline(stream, line))
    {
        const std::string_view text = Trim(line);
        const auto equals = text.find('=');
        if (text.empty() || text.front() == '#' || equals == std::string_view::npos || equals == 0)
            continue;
        pairs.emplace_back(Trim(text.substr(0, equals)), Trim(text.substr(equals + 1)));
    }
    return pairs;
}

bool IsLabel(std::string_view text)
{
    return !text.empty() && text.size() <= kLabelLimit && std::all_of(text.begin(), text.end(), IsLabelCharacter) &&
           std::any_of(text.begin(), text.end(), IsDigit) && text.find("..") == std::string_view::npos && text.front() != '.' &&
           text.front() != '-' && text.back() != '.' && text.back() != '-' && !text.ends_with(kPartialSuffix);
}

Install::Install(fs::path root)
    : m_Root(std::move(root))
{
}

std::vector<Version> Install::GetVersions() const
{
    std::vector<Version> versions;
    std::error_code ignored;
    for (fs::directory_iterator entry(m_Root / "versions", ignored), end; entry != end; entry.increment(ignored))
    {
        Version version{entry->path().filename().string(), 0, entry->path()};
        if (!IsLabel(version.Label))
            continue;
        for (const auto& [key, value] : ReadPairs(version.Folder / "installed.txt"))
            if (key == "sequence" && ParseNumber(value, version.Sequence) && version.Sequence > 0)
            {
                versions.push_back(version);
                break;
            }
    }
    std::sort(versions.begin(), versions.end(), [](const Version& a, const Version& b) {
        return a.Sequence != b.Sequence ? a.Sequence > b.Sequence : a.Label > b.Label;
    });
    return versions;
}

bool Install::IsConfirmed(const std::string& label) const
{
    std::error_code ignored;
    return fs::exists(HealthFile(label, "confirmed"), ignored);
}

bool Install::HasFailed(const std::string& label) const
{
    std::error_code ignored;
    return fs::exists(HealthFile(label, "failed"), ignored);
}

void Install::MarkFailed(const std::string& label, std::string_view why) const
{
    WriteFile(HealthFile(label, "failed"), std::string(why) + "\n");
    SetTries(label, 0);
}

int Install::GetTries(const std::string& label) const
{
    std::ifstream stream(HealthFile(label, "starting"), std::ios::binary);
    int tries = 0;
    return stream >> tries && tries > 0 ? tries : 0;
}

void Install::SetTries(const std::string& label, int tries) const
{
    std::error_code ignored;
    if (tries > 0)
        WriteFile(HealthFile(label, "starting"), std::to_string(tries));
    else
        fs::remove(HealthFile(label, "starting"), ignored);
}

fs::path Install::HealthFile(const std::string& label, std::string_view kind) const
{
    return m_Root / "state" / "health" / (label + "." + std::string(kind));
}

} // namespace Starter
