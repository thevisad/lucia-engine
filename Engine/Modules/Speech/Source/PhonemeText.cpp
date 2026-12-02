#include "PhonemeText.h"

#include "Types/StringUtils.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace GameEngine::Speech
{

namespace
{
constexpr char32_t kReplacement = 0xFFFD;

// The small letter of a Latin-1 or Latin Extended-A capital, or the same code point.
constexpr char32_t LatinLower(char32_t c)
{
    if ((c >= U'A' && c <= U'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7))
        return c + 32;
    if (c >= 0x100 && c <= 0x137 && c % 2 == 0)
        return c + 1;
    if (c >= 0x14A && c <= 0x177 && c % 2 == 0)
        return c + 1;
    return c;
}

constexpr bool IsLatinLower(char32_t c)
{
    return (c >= U'a' && c <= U'z') || (c >= 0xDF && c <= 0xFF && c != 0xF7) || (c >= 0x100 && c <= 0x17F && LatinLower(c) == c);
}
} // namespace

std::u32string FromUtf8(std::string_view text)
{
    std::u32string points;
    points.reserve(text.size());
    for (std::size_t at = 0; at < text.size();)
    {
        const auto first = static_cast<unsigned char>(text[at]);
        const std::size_t length = first < 0x80 ? 1 : first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 0;
        if (length == 0 || at + length > text.size())
        {
            points.push_back(kReplacement);
            ++at;
            continue;
        }
        char32_t point = length == 1 ? first : first & (0xFFu >> (length + 1));
        for (std::size_t index = 1; index < length; ++index)
            point = (point << 6) | (static_cast<unsigned char>(text[at + index]) & 0x3Fu);
        points.push_back(point);
        at += length;
    }
    return points;
}

std::string ToUtf8(std::u32string_view text)
{
    std::string bytes;
    bytes.reserve(text.size() * 2);
    for (const char32_t c : text)
    {
        if (c < 0x80)
        {
            bytes.push_back(static_cast<char>(c));
        }
        else if (c < 0x800)
        {
            bytes.push_back(static_cast<char>(0xC0 | (c >> 6)));
            bytes.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
        else if (c < 0x10000)
        {
            bytes.push_back(static_cast<char>(0xE0 | (c >> 12)));
            bytes.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            bytes.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
        else
        {
            bytes.push_back(static_cast<char>(0xF0 | (c >> 18)));
            bytes.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            bytes.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            bytes.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return bytes;
}

bool IsUpper(char32_t c)
{
    return LatinLower(c) != c;
}

bool IsLower(char32_t c)
{
    return IsLatinLower(c);
}

bool IsLetter(char32_t c)
{
    return IsUpper(c) || IsLower(c);
}

bool IsDigit(char32_t c)
{
    return c >= U'0' && c <= U'9';
}

char32_t ToLower(char32_t c)
{
    return LatinLower(c);
}

char32_t ToUpper(char32_t c)
{
    return c >= U'a' && c <= U'z' ? c - 32 : c;
}

std::u32string Lower(std::u32string_view text)
{
    std::u32string result(text);
    std::transform(result.begin(), result.end(), result.begin(), ToLower);
    return result;
}

std::u32string Upper(std::u32string_view text)
{
    std::u32string result(text);
    std::transform(result.begin(), result.end(), result.begin(), ToUpper);
    return result;
}

std::u32string Capitalized(std::u32string_view text)
{
    std::u32string result = Lower(text);
    if (!result.empty())
        result[0] = ToUpper(result[0]);
    return result;
}

bool IsDigits(std::u32string_view text)
{
    return !text.empty() && std::all_of(text.begin(), text.end(), IsDigit);
}

bool IsSpace(char32_t c)
{
    return (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x20) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

bool ReadFile(const std::string& path, std::string& bytes)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = file.tellg();
    if (!file || size < 0)
        return false;
    bytes.resize(static_cast<std::size_t>(size));
    file.seekg(0);
    return static_cast<bool>(file.read(bytes.data(), size));
}

std::vector<std::string_view> TextLines(std::string_view text)
{
    std::vector<std::string_view> lines;
    for (std::string_view line : Split(text, '\n'))
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.remove_suffix(1);
        if (!line.empty())
            lines.push_back(line);
    }
    return lines;
}

const std::string* FileNamed(const std::vector<std::string>& files, std::string_view name)
{
    const auto at = std::find_if(files.begin(), files.end(), [&](const std::string& file) { return std::filesystem::path(file).filename() == name; });
    return at == files.end() ? nullptr : &*at;
}

} // namespace GameEngine::Speech
