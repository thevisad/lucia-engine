#include "StartConfig.h"

#include "Install.h"

#include <algorithm>
#include <charconv>
#include <string_view>

namespace Starter {

namespace fs = std::filesystem;

namespace {

constexpr int kMaxConfirmSeconds = 3600;

std::string Replace(std::string text, std::string_view what, const std::string& with)
{
    for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + with.size()))
        text.replace(at, what.size(), with);
    return text;
}

bool IsInside(const fs::path& relative)
{
    return !relative.empty() && relative.is_relative() && !relative.has_root_name() &&
           std::none_of(relative.begin(), relative.end(), [](const fs::path& part) { return part == ".."; });
}

} // namespace

std::string ToUtf8(const fs::path& path)
{
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

fs::path FromUtf8(const std::string& text)
{
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::optional<StartConfig> ReadStartConfig(const fs::path& version, const fs::path& install)
{
    const auto expand = [&](const std::string& text) {
        return Replace(Replace(text, "{version}", ToUtf8(version)), "{install}", ToUtf8(install));
    };
    StartConfig config;
    for (const auto& [key, value] : ReadPairs(version / "starter.conf"))
    {
        if (key == "program" && IsInside(FromUtf8(value)))
            config.Program = version / FromUtf8(value);
        else if (key == "argument")
            config.Arguments.push_back(expand(value));
        else if (key == "environment" && value.find('=') != std::string::npos)
            config.Environment.emplace_back(value.substr(0, value.find('=')), expand(value.substr(value.find('=') + 1)));
        else if (key == "confirm-seconds")
        {
            int seconds = 0;
            if (std::from_chars(value.data(), value.data() + value.size(), seconds).ec == std::errc{} && seconds > 0)
                config.ConfirmSeconds = std::min(seconds, kMaxConfirmSeconds);
        }
    }
    if (config.Program.empty())
        return std::nullopt;
    return config;
}

} // namespace Starter
