#include "JapaneseTokenizer.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>

namespace GameEngine::Speech
{

namespace
{
constexpr std::uint32_t kDictionaryMagic = 0xEF718F77u;
constexpr std::uint32_t kDictionaryVersion = 102;
constexpr std::size_t kHeaderWords = 10;
constexpr std::size_t kCharsetBytes = 32;
constexpr std::size_t kCategoryNameBytes = 32;
constexpr std::size_t kCharacterCount = 0xFFFF;
// MeCab's defaults: the longest group of one category taken as one unknown word, and the most bytes a word is looked for in.
constexpr std::size_t kMostGrouped = 24;
constexpr std::size_t kMostLookedAt = 65535;
// MeCab's start for the cost of the best path to a node.
constexpr std::int64_t kNoPath = 2147483647;

template <typename Value>
bool ReadValues(std::ifstream& file, std::vector<Value>& values, std::size_t bytes)
{
    values.resize(bytes / sizeof(Value));
    return static_cast<bool>(file.read(reinterpret_cast<char*>(values.data()), static_cast<std::streamsize>(bytes)));
}

std::uintmax_t FileSize(const std::string& path)
{
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    return ec ? 0 : size;
}
} // namespace

struct JapaneseTokenizer::Node
{
    std::size_t begin = 0;
    std::size_t length = 0;
    // Where the node ends, with the spaces before it: where the next node starts.
    std::size_t end = 0;
    Token token{};
    std::uint32_t category = 0;
    bool known = true;
    std::int64_t total = 0;
    std::int32_t previous = -1;
    // The next node that ends where this one does, in MeCab's order.
    std::int32_t nextEnding = -1;
};

bool JapaneseTokenizer::Dictionary::Read(const std::string& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    std::array<std::uint32_t, kHeaderWords> header{};
    std::array<char, kCharsetBytes> charset{};
    const std::uintmax_t size = FileSize(path);
    if (!file.read(reinterpret_cast<char*>(header.data()), sizeof(header)) || !file.read(charset.data(), charset.size()) ||
        (header[0] ^ kDictionaryMagic) != size || header[1] != kDictionaryVersion)
    {
        error = std::format("{} is not a MeCab dictionary", path);
        return false;
    }
    const std::uint32_t unitBytes = header[6], tokenBytes = header[7], featureBytes = header[8];
    if (unitBytes % sizeof(Unit) != 0 || tokenBytes % sizeof(Token) != 0 ||
        sizeof(header) + charset.size() + unitBytes + tokenBytes + featureBytes != size || !ReadValues(file, units, unitBytes) ||
        !ReadValues(file, tokens, tokenBytes))
    {
        error = std::format("{} is broken", path);
        return false;
    }
    features.resize(featureBytes);
    if (!file.read(features.data(), featureBytes) ||
        std::any_of(tokens.begin(), tokens.end(), [&](const Token& token) { return token.feature >= featureBytes; }))
    {
        error = std::format("{} is broken", path);
        return false;
    }
    return true;
}

void JapaneseTokenizer::Dictionary::Prefixes(std::string_view text, std::vector<std::uint32_t>& found) const
{
    // Darts' common prefix search: a value is a node whose base is negative and whose check is its parent's base.
    found.clear();
    std::int32_t base = units.empty() ? 0 : units[0].base;
    const auto value = [&](std::size_t length)
    {
        const auto at = static_cast<std::uint32_t>(base);
        if (at < units.size() && units[at].check == static_cast<std::uint32_t>(base) && units[at].base < 0)
        {
            const auto entry = static_cast<std::uint32_t>(-units[at].base - 1);
            found.insert(found.end(), {entry >> 8, entry & 0xFFu, static_cast<std::uint32_t>(length)});
        }
    };
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        value(index);
        const std::uint32_t at = static_cast<std::uint32_t>(base) + static_cast<unsigned char>(text[index]) + 1u;
        if (at >= units.size() || units[at].check != static_cast<std::uint32_t>(base))
            return;
        base = units[at].base;
    }
    value(text.size());
}

std::pair<std::uint32_t, std::uint32_t> JapaneseTokenizer::Dictionary::Exact(std::string_view key) const
{
    std::int32_t base = units.empty() ? 0 : units[0].base;
    for (const char c : key)
    {
        const std::uint32_t at = static_cast<std::uint32_t>(base) + static_cast<unsigned char>(c) + 1u;
        if (at >= units.size() || units[at].check != static_cast<std::uint32_t>(base))
            return {0, 0};
        base = units[at].base;
    }
    const auto at = static_cast<std::uint32_t>(base);
    if (at >= units.size() || units[at].check != static_cast<std::uint32_t>(base) || units[at].base >= 0)
        return {0, 0};
    const auto entry = static_cast<std::uint32_t>(-units[at].base - 1);
    return {entry >> 8, entry & 0xFFu};
}

bool JapaneseTokenizer::Load(const std::string& words, const std::string& unknown, const std::string& categories,
                             const std::string& costs, std::string& error)
{
    if (!m_Words.Read(words, error) || !m_Unknown.Read(unknown, error))
        return false;

    std::ifstream characters(categories, std::ios::binary);
    std::uint32_t count = 0;
    if (!characters.read(reinterpret_cast<char*>(&count), sizeof(count)) ||
        FileSize(categories) != sizeof(count) + count * kCategoryNameBytes + kCharacterCount * sizeof(std::uint32_t))
    {
        error = std::format("{} is not a MeCab character table", categories);
        return false;
    }
    m_Categories.clear();
    for (std::uint32_t index = 0; index < count; ++index)
    {
        std::array<char, kCategoryNameBytes> name{};
        characters.read(name.data(), name.size());
        m_Categories.emplace_back(name.begin(), std::find(name.begin(), name.end(), '\0'));
    }
    if (!ReadValues(characters, m_Characters, kCharacterCount * sizeof(std::uint32_t)))
    {
        error = std::format("{} is broken", categories);
        return false;
    }

    std::ifstream matrix(costs, std::ios::binary);
    std::array<std::uint16_t, 2> sides{};
    if (!matrix.read(reinterpret_cast<char*>(sides.data()), sizeof(sides)) ||
        FileSize(costs) != sizeof(sides) + std::size_t{sides[0]} * sides[1] * sizeof(std::int16_t) ||
        !ReadValues(matrix, m_Costs, std::size_t{sides[0]} * sides[1] * sizeof(std::int16_t)))
    {
        error = std::format("{} is not a MeCab connection matrix", costs);
        return false;
    }
    m_Left = sides[0];
    const auto fits = [&](const Token& token) { return token.right < sides[0] && token.left < sides[1]; };
    if (!std::all_of(m_Words.tokens.begin(), m_Words.tokens.end(), fits) ||
        !std::all_of(m_Unknown.tokens.begin(), m_Unknown.tokens.end(), fits))
    {
        error = std::format("{} does not fit the dictionary", costs);
        return false;
    }

    m_UnknownTokens.clear();
    for (const std::string& name : m_Categories)
    {
        const auto [first, tokens] = m_Unknown.Exact(name);
        if (tokens == 0 || first + tokens > m_Unknown.tokens.size())
        {
            error = std::format("{} has no unknown word of the category {}", unknown, name);
            return false;
        }
        m_UnknownTokens.emplace_back(first, tokens);
    }
    return true;
}

int JapaneseTokenizer::Category(std::string_view name) const
{
    const auto at = std::find(m_Categories.begin(), m_Categories.end(), name);
    return at == m_Categories.end() ? -1 : static_cast<int>(at - m_Categories.begin());
}

JapaneseTokenizer::CharacterInfo JapaneseTokenizer::InfoAt(std::string_view text, std::size_t at, std::size_t& bytes) const
{
    // MeCab's UTF-8 reading: a character beyond the first 65535, or a broken one, takes the category of U+0000.
    const std::size_t left = text.size() - at;
    const auto byte = [&](std::size_t index) { return static_cast<std::uint32_t>(static_cast<unsigned char>(text[at + index])); };
    std::uint32_t point = 0;
    bytes = 1;
    if (byte(0) < 0x80)
        point = byte(0);
    else if (left >= 2 && (byte(0) & 0xE0) == 0xC0)
    {
        bytes = 2;
        point = ((byte(0) & 0x1F) << 6) | (byte(1) & 0x3F);
    }
    else if (left >= 3 && (byte(0) & 0xF0) == 0xE0)
    {
        bytes = 3;
        point = ((byte(0) & 0x0F) << 12) | ((byte(1) & 0x3F) << 6) | (byte(2) & 0x3F);
    }
    else if (left >= 4 && (byte(0) & 0xF8) == 0xF0)
        bytes = 4;
    else if (left >= 5 && (byte(0) & 0xFC) == 0xF8)
        bytes = 5;
    else if (left >= 6 && (byte(0) & 0xFE) == 0xFC)
        bytes = 6;
    const std::uint32_t raw = m_Characters[point < m_Characters.size() ? point : 0];
    return {raw & 0x3FFFFu, (raw >> 18) & 0xFFu, (raw >> 26) & 0xFu, ((raw >> 30) & 1u) != 0, ((raw >> 31) & 1u) != 0};
}

void JapaneseTokenizer::Lookup(std::string_view text, std::size_t at, std::vector<Node>& nodes, std::vector<std::uint32_t>& found) const
{
    const std::string_view window = text.substr(0, std::min(text.size(), at + kMostLookedAt));
    std::size_t bytes = 0;
    // The spaces before a word are part of it, but not of its surface.
    std::size_t begin = at;
    CharacterInfo info{};
    for (CharacterInfo kind = InfoAt(" ", 0, bytes); begin != window.size(); begin += bytes, kind = info)
    {
        info = InfoAt(window, begin, bytes);
        if ((kind.type & info.type) == 0)
            break;
    }
    if (begin == window.size())
        return;
    const std::size_t first = nodes.size();

    m_Words.Prefixes(window.substr(begin), found);
    for (std::size_t index = 0; index < found.size(); index += 3)
        for (std::uint32_t token = found[index]; token < found[index] + found[index + 1] && token < m_Words.tokens.size(); ++token)
            nodes.push_back({begin, found[index + 2], begin + found[index + 2], m_Words.tokens[token], info.category, true});
    if (nodes.size() > first && !info.invoke)
        return;

    const auto unknown = [&](std::size_t stop)
    {
        if (info.category >= m_UnknownTokens.size())
            return;
        const auto [token, count] = m_UnknownTokens[info.category];
        for (std::uint32_t index = token; index < token + count; ++index)
            nodes.push_back({begin, stop - begin, stop, m_Unknown.tokens[index], info.category, false});
    };
    std::size_t stop = begin + bytes;
    std::size_t groupStop = std::string_view::npos;
    if (info.group)
    {
        std::size_t run = stop, more = 0, step = 0;
        for (CharacterInfo kind = info; run != window.size(); run += step, ++more)
        {
            const CharacterInfo next = InfoAt(window, run, step);
            if ((kind.type & next.type) == 0)
                break;
            kind = next;
        }
        if (more <= kMostGrouped)
            unknown(run);
        groupStop = run;
    }
    for (std::uint32_t length = 1; length <= info.length; ++length)
    {
        if (stop == groupStop)
            continue;
        unknown(stop);
        if (stop == window.size() || (info.type & InfoAt(window, stop, bytes).type) == 0)
            break;
        stop += bytes;
    }
    if (nodes.size() == first)
        unknown(stop);
}

std::vector<JapaneseTokenizer::Morpheme> JapaneseTokenizer::Cut(std::string_view text) const
{
    std::vector<Node> nodes(1);
    std::vector<std::int32_t> ending(text.size() + 1, -1);
    ending[0] = 0;
    std::vector<std::uint32_t> found;
    const auto connect = [&](std::size_t at, Node& node)
    {
        std::int64_t best = kNoPath;
        for (std::int32_t left = ending[at]; left >= 0; left = nodes[static_cast<std::size_t>(left)].nextEnding)
        {
            const Node& before = nodes[static_cast<std::size_t>(left)];
            const std::int64_t cost = before.total + m_Costs[before.token.right + std::size_t{m_Left} * node.token.left] + node.token.cost;
            if (cost < best)
            {
                best = cost;
                node.previous = left;
            }
        }
        node.total = best;
    };
    for (std::size_t at = 0; at < text.size(); ++at)
    {
        if (ending[at] < 0)
            continue;
        const std::size_t first = nodes.size();
        Lookup(text, at, nodes, found);
        // MeCab keeps the words found at a place last made first, and puts each at the head of the list where it ends.
        for (std::size_t index = nodes.size(); index-- > first;)
        {
            connect(at, nodes[index]);
            if (nodes[index].previous < 0 || nodes[index].end > text.size())
                continue;
            nodes[index].nextEnding = ending[nodes[index].end];
            ending[nodes[index].end] = static_cast<std::int32_t>(index);
        }
    }
    Node last;
    for (std::size_t at = text.size() + 1; at-- > 0;)
        if (ending[at] >= 0)
        {
            connect(at, last);
            break;
        }

    std::vector<Morpheme> morphemes;
    for (std::int32_t index = last.previous; index > 0; index = nodes[static_cast<std::size_t>(index)].previous)
    {
        const Node& node = nodes[static_cast<std::size_t>(index)];
        const std::string_view feature =
            node.known ? std::string_view(m_Words.features.data() + node.token.feature) : std::string_view();
        morphemes.push_back({text.substr(node.begin, node.length), feature, node.category, node.known});
    }
    std::reverse(morphemes.begin(), morphemes.end());
    return morphemes;
}

} // namespace GameEngine::Speech
