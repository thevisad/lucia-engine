#include "MandarinPhonemes.h"

#include "ChineseNumbers.h"
#include "PhonemeText.h"
#include "Types/StringUtils.h"

#include <algorithm>
#include <format>

namespace GameEngine::Speech
{

namespace
{
// The characters misaki reads as Chinese; others pass as they are.
bool IsHan(char32_t c)
{
    return c >= 0x4E00 && c <= 0x9FFF;
}

// misaki's map_punctuation: Chinese marks as the Latin ones Kokoro knows.
std::u32string_view LatinMark(char32_t c)
{
    switch (c)
    {
    case U'、':
    case U'，': return U", ";
    case U'。':
    case U'．': return U". ";
    case U'！': return U"! ";
    case U'：': return U": ";
    case U'；': return U"; ";
    case U'？': return U"? ";
    case U'«':
    case U'《':
    case U'「':
    case U'【': return U" “";
    case U'»':
    case U'》':
    case U'」':
    case U'】': return U"” ";
    case U'（': return U" (";
    case U'）': return U") ";
    default: return {};
    }
}

std::u32string_view Trimmed(std::u32string_view text)
{
    while (!text.empty() && IsSpace(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && IsSpace(text.back()))
        text.remove_suffix(1);
    return text;
}
} // namespace

bool MandarinPhonemes::Load(const std::vector<std::string>& files, std::string& error)
{
    const std::string* words = FileNamed(files, "words.txt");
    const std::string* model = FileNamed(files, "hmm.txt");
    const std::string* phrases = FileNamed(files, "phrases.txt");
    const std::string* characters = FileNamed(files, "characters.txt");
    const std::string* syllables = FileNamed(files, "syllables.txt");
    if (words == nullptr || model == nullptr || phrases == nullptr || characters == nullptr || syllables == nullptr)
    {
        error = "Mandarin needs words.txt, hmm.txt, phrases.txt, characters.txt and syllables.txt";
        return false;
    }
    if (!m_Words.Load(*words, *model, error))
        return false;

    // Each file is lines of a key and its value, apart by a tab.
    const auto read = [&](const std::string& path, auto&& each)
    {
        std::string text;
        if (!ReadFile(path, text))
        {
            error = std::format("{} cannot be read", path);
            return false;
        }
        for (const std::string_view line : TextLines(text))
        {
            const std::vector<std::string_view> fields = Split(line, '\t');
            if (fields.size() != 2 || fields[0].empty())
            {
                error = std::format("{} has a line that is not a key and a value", path);
                return false;
            }
            each(FromUtf8(fields[0]), fields[1]);
        }
        return true;
    };
    std::unordered_map<std::string, std::uint16_t> ids;
    m_Syllables.clear();
    const bool syllablesRead = read(*syllables,
                                    [&](const std::u32string& syllable, std::string_view said)
                                    {
                                        ids.emplace(ToUtf8(syllable), static_cast<std::uint16_t>(m_Syllables.size()));
                                        m_Syllables.push_back(FromUtf8(said));
                                    });
    if (!syllablesRead || m_Syllables.size() >= kUnsaid)
        return false;
    // A reading misaki cannot say is left out, where misaki fails.
    const auto id = [&](std::string_view syllable)
    {
        const auto at = ids.find(std::string(syllable));
        return at == ids.end() ? kUnsaid : at->second;
    };
    m_Phrases.clear();
    const bool phrasesRead = read(*phrases,
                                  [&](const std::u32string& phrase, std::string_view readings)
                                  {
                                      std::vector<std::uint16_t> said;
                                      for (const std::string_view syllable : Split(readings, ' '))
                                          said.push_back(id(syllable));
                                      if (said.size() == phrase.size())
                                          m_Phrases.emplace_back(phrase, std::move(said));
                                  });
    std::sort(m_Phrases.begin(), m_Phrases.end());
    m_Characters.clear();
    return phrasesRead && read(*characters,
                               [&](const std::u32string& character, std::string_view reading)
                               {
                                   if (character.size() == 1)
                                       m_Characters[character[0]] = id(reading);
                               });
}

bool MandarinPhonemes::IsPhrase(std::u32string_view text) const
{
    const auto at = std::lower_bound(m_Phrases.begin(), m_Phrases.end(), text,
                                     [](const auto& phrase, std::u32string_view key) { return phrase.first < key; });
    return at != m_Phrases.end() && at->first == text;
}

bool MandarinPhonemes::StartsPhrase(std::u32string_view text) const
{
    const auto at = std::lower_bound(m_Phrases.begin(), m_Phrases.end(), text,
                                     [](const auto& phrase, std::u32string_view key) { return phrase.first < key; });
    return at != m_Phrases.end() && at->first.starts_with(text);
}

std::u32string MandarinPhonemes::Word(std::u32string_view word) const
{
    // pypinyin's forward maximum match over its phrases, where only a whole phrase counts; then each character alone.
    std::vector<std::u32string_view> pieces;
    for (std::u32string_view rest = word; !rest.empty();)
    {
        std::size_t longest = 0;
        std::size_t length = 1;
        for (; length <= rest.size() && StartsPhrase(rest.substr(0, length)); ++length)
            if (IsPhrase(rest.substr(0, length)))
                longest = length;
        if (longest > 0)
        {
            pieces.push_back(rest.substr(0, longest));
            rest.remove_prefix(longest);
        }
        else if (length <= rest.size())
        {
            pieces.push_back(rest.substr(0, 1));
            rest.remove_prefix(1);
        }
        else
        {
            for (std::size_t index = 0; index < rest.size(); ++index)
                pieces.push_back(rest.substr(index, 1));
            break;
        }
    }

    std::u32string said;
    const auto say = [&](std::uint16_t syllable)
    {
        if (syllable < m_Syllables.size())
            said += m_Syllables[syllable];
    };
    for (const std::u32string_view piece : pieces)
    {
        const auto phrase = std::lower_bound(m_Phrases.begin(), m_Phrases.end(), piece,
                                             [](const auto& entry, std::u32string_view key) { return entry.first < key; });
        if (phrase != m_Phrases.end() && phrase->first == piece)
        {
            std::for_each(phrase->second.begin(), phrase->second.end(), say);
            continue;
        }
        for (const char32_t c : piece)
            if (const auto character = m_Characters.find(c); character != m_Characters.end())
                say(character->second);
    }
    return said;
}

std::u32string MandarinPhonemes::Read(std::string_view text) const
{
    const std::u32string points = FromUtf8(text);
    if (Trimmed(points).empty())
        return {};
    std::u32string marked;
    for (const char32_t c : ChineseNumerals(points))
    {
        const std::u32string_view mark = LatinMark(c);
        if (mark.empty())
            marked += c;
        else
            marked += mark;
    }
    const std::u32string_view plain = Trimmed(marked);

    // Runs of Han in words, each word its syllables, the words apart; the rest as it is.
    std::u32string said;
    for (std::size_t at = 0; at < plain.size();)
    {
        const bool han = IsHan(plain[at]);
        std::size_t end = at;
        while (end < plain.size() && IsHan(plain[end]) == han)
            ++end;
        if (!han)
        {
            said += plain.substr(at, end - at);
        }
        else
        {
            const std::vector<std::u32string> words = m_Words.Cut(plain.substr(at, end - at));
            for (std::size_t index = 0; index < words.size(); ++index)
                said += (index > 0 ? U" " : U"") + Word(words[index]);
        }
        at = end;
    }
    std::erase(said, U'̯');
    return said;
}

} // namespace GameEngine::Speech
