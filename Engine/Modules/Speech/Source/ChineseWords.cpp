#include "ChineseWords.h"

#include "PhonemeText.h"
#include "Types/StringUtils.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>

namespace GameEngine::Speech
{

namespace
{
// jieba's states, in the order it tries them; on a tie it keeps the state whose letter comes last.
constexpr std::array<char, 4> kStateLetters = {'B', 'M', 'E', 'S'};
constexpr std::size_t kBegin = 0, kMiddle = 1, kEnd = 2, kSingle = 3;
// The states each state may follow.
constexpr std::array<std::array<std::size_t, 2>, 4> kBefore = {{{kEnd, kSingle}, {kMiddle, kBegin}, {kBegin, kMiddle}, {kSingle, kEnd}}};
constexpr double kNever = -3.14e100;

// The run of characters jieba cuts by its dictionary; others in a run of Han are words of one character each.
bool IsCutHan(char32_t c)
{
    return c >= 0x4E00 && c <= 0x9FD5;
}

std::size_t StateOf(char letter)
{
    const auto at = std::find(kStateLetters.begin(), kStateLetters.end(), letter);
    return static_cast<std::size_t>(at - kStateLetters.begin());
}

} // namespace

bool ChineseWords::Load(const std::string& dictionary, const std::string& model, std::string& error)
{
    if (!ReadFile(dictionary, m_Dictionary))
    {
        error = std::format("{} cannot be read", dictionary);
        return false;
    }
    // A word's count is its last line's; the total counts every line.
    std::uint64_t total = 0;
    m_Entries.clear();
    for (const std::string_view line : TextLines(m_Dictionary))
    {
        const std::vector<std::string_view> fields = Split(line, ' ');
        std::uint64_t count = 0;
        if (fields.size() < 2 || std::from_chars(fields[1].data(), fields[1].data() + fields[1].size(), count).ec != std::errc())
        {
            error = std::format("{} is not a jieba dictionary", dictionary);
            return false;
        }
        m_Entries.push_back({fields[0], count});
        total += count;
    }
    std::stable_sort(m_Entries.begin(), m_Entries.end(), [](const Entry& a, const Entry& b) { return a.word < b.word; });
    std::vector<Entry> last;
    for (const Entry& entry : m_Entries)
        if (!last.empty() && last.back().word == entry.word)
            last.back() = entry;
        else
            last.push_back(entry);
    m_Entries = std::move(last);
    m_LogTotal = std::log(static_cast<double>(total));

    std::string read;
    if (!ReadFile(model, read))
    {
        error = std::format("{} cannot be read", model);
        return false;
    }
    for (std::array<double, kStates>& row : m_Transition)
        row.fill(kNever);
    m_Start.fill(kNever);
    for (const std::string_view line : TextLines(read))
    {
        const std::vector<std::string_view> fields = Split(line, '\t');
        double value = 0.0;
        if (fields.size() != 3 || fields[1].empty() ||
            std::from_chars(fields[2].data(), fields[2].data() + fields[2].size(), value).ec != std::errc() ||
            StateOf(fields[1][0]) >= kStates)
        {
            error = std::format("{} is not a jieba word model", model);
            return false;
        }
        const std::size_t state = StateOf(fields[1][0]);
        const std::u32string rest = FromUtf8(fields[1].substr(1));
        if (fields[0] == "start" && rest.empty())
            m_Start[state] = value;
        else if (fields[0] == "trans" && rest.size() == 1 && StateOf(static_cast<char>(rest[0])) < kStates)
            m_Transition[state][StateOf(static_cast<char>(rest[0]))] = value;
        else if (fields[0] == "emit" && rest.size() == 1)
            m_Emission[state][rest[0]] = value;
        else
        {
            error = std::format("{} is not a jieba word model", model);
            return false;
        }
    }
    return true;
}

std::uint64_t ChineseWords::Count(std::string_view word) const
{
    const auto at = std::lower_bound(m_Entries.begin(), m_Entries.end(), word, [](const Entry& entry, std::string_view key) { return entry.word < key; });
    return at != m_Entries.end() && at->word == word ? at->count : 0;
}

bool ChineseWords::Starts(std::string_view word) const
{
    const auto at = std::lower_bound(m_Entries.begin(), m_Entries.end(), word, [](const Entry& entry, std::string_view key) { return entry.word < key; });
    return at != m_Entries.end() && at->word.starts_with(word);
}

double ChineseWords::Emitted(std::size_t state, char32_t c) const
{
    const auto at = m_Emission[state].find(c);
    return at == m_Emission[state].end() ? kNever : at->second;
}

std::vector<std::u32string> ChineseWords::Cut(std::u32string_view text) const
{
    std::vector<std::u32string> words;
    for (std::size_t at = 0; at < text.size();)
    {
        if (!IsCutHan(text[at]))
        {
            words.emplace_back(1, text[at++]);
            continue;
        }
        std::size_t end = at;
        while (end < text.size() && IsCutHan(text[end]))
            ++end;
        CutBlock(text.substr(at, end - at), words);
        at = end;
    }
    return words;
}

void ChineseWords::CutBlock(std::u32string_view text, std::vector<std::u32string>& words) const
{
    // Offsets in UTF-8, where the dictionary's words are.
    const std::string bytes = ToUtf8(text);
    std::vector<std::size_t> offsets{0};
    for (const char32_t c : text)
        offsets.push_back(offsets.back() + ToUtf8(std::u32string_view(&c, 1)).size());
    const auto piece = [&](std::size_t from, std::size_t to) { return std::string_view(bytes).substr(offsets[from], offsets[to] - offsets[from]); };

    // The last character of each word that starts at a character, or the character alone.
    const std::size_t count = text.size();
    std::vector<std::vector<std::size_t>> ends(count);
    for (std::size_t from = 0; from < count; ++from)
    {
        for (std::size_t to = from; to < count && Starts(piece(from, to + 1)); ++to)
            if (Count(piece(from, to + 1)) > 0)
                ends[from].push_back(to);
        if (ends[from].empty())
            ends[from].push_back(from);
    }
    // The most likely route from each character to the end; on a tie, the longer word.
    std::vector<std::pair<double, std::size_t>> route(count + 1, {0.0, 0});
    for (std::size_t from = count; from-- > 0;)
    {
        std::pair<double, std::size_t> best{0.0, 0};
        bool first = true;
        for (const std::size_t to : ends[from])
        {
            const std::uint64_t found = Count(piece(from, to + 1));
            const std::pair<double, std::size_t> option{std::log(static_cast<double>(found > 0 ? found : 1)) - m_LogTotal + route[to + 1].first, to};
            if (first || option > best)
                best = option;
            first = false;
        }
        route[from] = best;
    }

    std::u32string single;
    const auto flush = [&]
    {
        if (single.size() == 1)
            words.push_back(single);
        else if (!single.empty() && Count(ToUtf8(single)) == 0)
            CutUnknown(single, words);
        else
            for (const char32_t c : single)
                words.emplace_back(1, c);
        single.clear();
    };
    for (std::size_t from = 0; from < count;)
    {
        const std::size_t to = route[from].second + 1;
        if (to - from == 1)
        {
            single += text[from];
        }
        else
        {
            flush();
            words.emplace_back(text.substr(from, to - from));
        }
        from = to;
    }
    flush();
}

void ChineseWords::CutUnknown(std::u32string_view text, std::vector<std::u32string>& words) const
{
    // Viterbi over the states B (begins a word), M (inside one), E (ends one) and S (a word alone).
    const std::size_t count = text.size();
    std::vector<std::array<double, kStates>> score(count);
    std::vector<std::array<std::size_t, kStates>> from(count);
    for (std::size_t state = 0; state < kStates; ++state)
        score[0][state] = m_Start[state] + Emitted(state, text[0]);
    for (std::size_t at = 1; at < count; ++at)
        for (std::size_t state = 0; state < kStates; ++state)
        {
            const double emitted = Emitted(state, text[at]);
            std::pair<double, char> best{0.0, 0};
            for (std::size_t index = 0; index < kBefore[state].size(); ++index)
            {
                const std::size_t before = kBefore[state][index];
                const std::pair<double, char> option{score[at - 1][before] + m_Transition[before][state] + emitted, kStateLetters[before]};
                if (index == 0 || option > best)
                    best = option;
            }
            score[at][state] = best.first;
            from[at][state] = StateOf(best.second);
        }
    std::size_t state = std::pair{score[count - 1][kEnd], 'E'} > std::pair{score[count - 1][kSingle], 'S'} ? kEnd : kSingle;
    std::vector<std::size_t> path(count);
    for (std::size_t at = count; at-- > 0;)
    {
        path[at] = state;
        state = from[at][state];
    }

    std::size_t begin = 0, next = 0;
    for (std::size_t at = 0; at < count; ++at)
    {
        if (path[at] == kBegin)
            begin = at;
        else if (path[at] == kEnd)
        {
            words.emplace_back(text.substr(begin, at + 1 - begin));
            next = at + 1;
        }
        else if (path[at] == kSingle)
        {
            words.emplace_back(1, text[at]);
            next = at + 1;
        }
    }
    if (next < count)
        words.emplace_back(text.substr(next));
}

} // namespace GameEngine::Speech
