#include "SpeechPieces.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace GameEngine::Speech
{

namespace
{
constexpr std::size_t kFirstWords = 8;
constexpr std::size_t kFewestWords = 2;
constexpr std::size_t kMostCharacters = 280;

constexpr std::array<std::string_view, 22> kJoining = {"and",  "but",   "or",     "so",   "because", "that", "which", "who",
                                                       "when", "while", "if",     "then", "with",    "for",  "to",    "in",
                                                       "on",   "at",    "from",   "before", "after", "until"};

std::vector<std::string_view> Words(std::string_view text)
{
    std::vector<std::string_view> words;
    for (std::size_t at = 0; at < text.size();)
    {
        const std::size_t from = text.find_first_not_of(" \t\r\n", at);
        if (from == std::string_view::npos)
            break;
        const std::size_t to = std::min(text.find_first_of(" \t\r\n", from), text.size());
        words.push_back(text.substr(from, to - from));
        at = to;
    }
    return words;
}

bool EndsSentence(std::string_view word)
{
    while (!word.empty() && (word.back() == '"' || word.back() == '\'' || word.back() == ')'))
        word.remove_suffix(1);
    if (word.empty() || (word.back() != '.' && word.back() != '!' && word.back() != '?' && !word.ends_with("…")))
        return false;
    // Mr., e.g., U.S.
    constexpr std::array<std::string_view, 6> kAbbreviations = {"Mr.", "Mrs.", "Ms.", "Dr.", "St.", "vs."};
    if (std::find(kAbbreviations.begin(), kAbbreviations.end(), word) != kAbbreviations.end())
        return false;
    return !(word.size() >= 4 && word.back() == '.' && word[word.size() - 3] == '.' && word[word.size() - 2] != '.');
}

bool EndsClause(std::string_view word)
{
    return word.ends_with(',') || word.ends_with(';') || word.ends_with(':') || word.ends_with("—");
}

bool Joins(std::string_view word)
{
    return std::find(kJoining.begin(), kJoining.end(), word) != kJoining.end();
}

std::string Joined(const std::vector<std::string_view>& words, std::size_t from, std::size_t to)
{
    std::string text;
    for (std::size_t index = from; index < to; ++index)
    {
        if (!text.empty())
            text += ' ';
        text += words[index];
    }
    return text;
}

// Where the first piece of words [from, to) ends.
std::size_t FirstEnd(const std::vector<std::string_view>& words, std::size_t from, std::size_t to)
{
    if (to - from <= kFirstWords)
        return to;
    for (std::size_t index = from + kFirstWords; index-- > from + kFewestWords - 1;)
        if (EndsClause(words[index]))
            return index + 1;
    for (std::size_t index = from + kFirstWords; index > from + kFewestWords; --index)
        if (Joins(words[index]))
            return index;
    return from + kFirstWords;
}
} // namespace

std::vector<std::string> SpeechPieces(std::string_view text)
{
    const std::vector<std::string_view> words = Words(text);
    std::vector<std::string> pieces;
    for (std::size_t from = 0; from < words.size();)
    {
        std::size_t to = from;
        std::size_t characters = 0;
        while (to < words.size())
        {
            characters += words[to].size() + 1;
            ++to;
            if (EndsSentence(words[to - 1]) || characters > kMostCharacters)
                break;
        }
        if (pieces.empty())
            to = FirstEnd(words, from, to);
        pieces.push_back(Joined(words, from, to));
        from = to;
    }
    return pieces;
}

} // namespace GameEngine::Speech
