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

// Japanese and Chinese marks: the ends of sentences, of clauses, and the closing quotes that may follow them.
constexpr std::array<std::string_view, 3> kWideSentenceEnds = {"。", "！", "？"};
constexpr std::array<std::string_view, 4> kWideClauseEnds = {"、", "，", "；", "："};
constexpr std::array<std::string_view, 4> kWideClosings = {"」", "』", "）", "”"};

// A word, and whether white space follows it: Japanese and Chinese have none between words, so a sentence or clause of
// theirs is a word, which ends after its mark.
struct Word
{
    std::string_view text;
    bool spaced = false;
};

template <std::size_t Count>
std::size_t MarkAt(std::string_view text, std::size_t at, const std::array<std::string_view, Count>& marks)
{
    for (const std::string_view mark : marks)
        if (text.substr(at).starts_with(mark))
            return mark.size();
    return 0;
}

std::vector<Word> Words(std::string_view text)
{
    std::vector<Word> words;
    for (std::size_t at = 0; at < text.size();)
    {
        const std::size_t from = text.find_first_not_of(" \t\r\n", at);
        if (from == std::string_view::npos)
            break;
        std::size_t to = std::min(text.find_first_of(" \t\r\n", from), text.size());
        for (std::size_t inside = from; inside < to; ++inside)
        {
            std::size_t mark = MarkAt(text, inside, kWideSentenceEnds);
            mark = mark > 0 ? mark : MarkAt(text, inside, kWideClauseEnds);
            if (mark == 0)
                continue;
            std::size_t end = inside + mark;
            while (end < to && MarkAt(text, end, kWideClosings) > 0)
                end += MarkAt(text, end, kWideClosings);
            if (end < to)
                to = end;
            break;
        }
        words.push_back({text.substr(from, to - from), to < text.size() && text.find_first_of(" \t\r\n", to) == to});
        at = to;
    }
    return words;
}

bool EndsSentence(std::string_view word)
{
    // Quotes and brackets that close after the mark.
    for (;;)
    {
        const auto closing =
            std::find_if(kWideClosings.begin(), kWideClosings.end(), [&](std::string_view mark) { return word.ends_with(mark); });
        if (closing != kWideClosings.end())
            word.remove_suffix(closing->size());
        else if (!word.empty() && (word.back() == '"' || word.back() == '\'' || word.back() == ')'))
            word.remove_suffix(1);
        else
            break;
    }
    if (std::any_of(kWideSentenceEnds.begin(), kWideSentenceEnds.end(), [&](std::string_view mark) { return word.ends_with(mark); }))
        return true;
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
    return word.ends_with(',') || word.ends_with(';') || word.ends_with(':') || word.ends_with("—") ||
           std::any_of(kWideClauseEnds.begin(), kWideClauseEnds.end(), [&](std::string_view mark) { return word.ends_with(mark); });
}

bool Joins(std::string_view word)
{
    return std::find(kJoining.begin(), kJoining.end(), word) != kJoining.end();
}

std::string Joined(const std::vector<Word>& words, std::size_t from, std::size_t to)
{
    std::string text;
    for (std::size_t index = from; index < to; ++index)
    {
        if (index > from && words[index - 1].spaced)
            text += ' ';
        text += words[index].text;
    }
    return text;
}

// Where the first piece of words [from, to) ends.
std::size_t FirstEnd(const std::vector<Word>& words, std::size_t from, std::size_t to)
{
    if (to - from <= kFirstWords)
        return to;
    for (std::size_t index = from + kFirstWords; index-- > from + kFewestWords - 1;)
        if (EndsClause(words[index].text))
            return index + 1;
    for (std::size_t index = from + kFirstWords; index > from + kFewestWords; --index)
        if (Joins(words[index].text))
            return index;
    return from + kFirstWords;
}
} // namespace

std::vector<std::string> SpeechPieces(std::string_view text)
{
    const std::vector<Word> words = Words(text);
    std::vector<std::string> pieces;
    for (std::size_t from = 0; from < words.size();)
    {
        std::size_t to = from;
        std::size_t characters = 0;
        while (to < words.size())
        {
            characters += words[to].text.size() + 1;
            ++to;
            if (EndsSentence(words[to - 1].text) || characters > kMostCharacters)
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
