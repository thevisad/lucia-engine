#include "LetterSounds.h"

#include "PhonemeText.h"

#include <algorithm>
#include <array>
#include <vector>

namespace GameEngine::Speech
{

namespace
{
// Letters and their sound, the longest first; '^' is the word's start and '$' its end.
struct Rule
{
    std::u32string_view letters;
    std::u32string_view sound;
};

constexpr std::array kRules = {
    Rule{U"ought", U"ɔt"}, Rule{U"aught", U"ɔt"}, Rule{U"tious", U"ʃəs"}, Rule{U"cious", U"ʃəs"}, Rule{U"ssion", U"ʃən"},
    Rule{U"tion", U"ʃən"}, Rule{U"sion", U"ʒən"}, Rule{U"ture", U"ʧəɹ"}, Rule{U"ight", U"It"}, Rule{U"eigh", U"A"},
    Rule{U"ough", U"O"}, Rule{U"^kn", U"n"}, Rule{U"^wr", U"ɹ"}, Rule{U"^ps", U"s"}, Rule{U"^gn", U"n"},
    Rule{U"^mc", U"mək"}, Rule{U"^x", U"z"}, Rule{U"^y", U"j"}, Rule{U"tch", U"ʧ"}, Rule{U"dge", U"ʤ"},
    Rule{U"igh", U"I"}, Rule{U"sch", U"ʃ"}, Rule{U"eau", U"O"}, Rule{U"ign$", U"In"}, Rule{U"es$", U"z"},
    Rule{U"le$", U"ᵊl"}, Rule{U"ey$", U"i"}, Rule{U"ie$", U"i"}, Rule{U"ee", U"i"}, Rule{U"ea", U"i"},
    Rule{U"oo", U"u"}, Rule{U"ou", U"W"}, Rule{U"ow$", U"O"}, Rule{U"ow", U"W"}, Rule{U"oi", U"Y"},
    Rule{U"oy", U"Y"}, Rule{U"ai", U"A"}, Rule{U"ay", U"A"}, Rule{U"au", U"ɔ"}, Rule{U"aw", U"ɔ"},
    Rule{U"ei", U"A"}, Rule{U"ey", U"A"}, Rule{U"ie", U"i"}, Rule{U"oa", U"O"}, Rule{U"ue", U"u"},
    Rule{U"ew", U"u"}, Rule{U"ar", U"ɑɹ"}, Rule{U"er", U"əɹ"}, Rule{U"ir", U"ɜɹ"}, Rule{U"or", U"ɔɹ"},
    Rule{U"ur", U"ɜɹ"}, Rule{U"sh", U"ʃ"}, Rule{U"ch", U"ʧ"}, Rule{U"th", U"θ"}, Rule{U"ph", U"f"},
    Rule{U"wh", U"w"}, Rule{U"ck", U"k"}, Rule{U"ng", U"ŋ"}, Rule{U"qu", U"kw"}, Rule{U"gh", U"ɡ"},
    Rule{U"zh", U"ʒ"}, Rule{U"a$", U"ə"}, Rule{U"i$", U"i"}, Rule{U"o$", U"O"}, Rule{U"u$", U"u"},
    Rule{U"y$", U"i"}, Rule{U"e$", U""},
};

bool IsVowelLetter(char32_t c)
{
    return c == U'a' || c == U'e' || c == U'i' || c == U'o' || c == U'u' || c == U'y';
}

bool IsVowelSound(char32_t c)
{
    return std::u32string_view(U"AIOQWYaiuæɑɒɔəɛɜɪʊʌᵻᵊ").find(c) != std::u32string_view::npos;
}

bool Matches(const Rule& rule, std::u32string_view word, std::size_t at, std::size_t& length)
{
    std::u32string_view letters = rule.letters;
    if (letters.front() == U'^')
    {
        if (at != 0)
            return false;
        letters.remove_prefix(1);
    }
    const bool atEnd = letters.back() == U'$';
    if (atEnd)
        letters.remove_suffix(1);
    length = letters.size();
    return word.substr(at, length) == letters && (!atEnd || at + length == word.size());
}

std::u32string_view Consonant(std::u32string_view word, std::size_t at)
{
    const char32_t c = word[at];
    const char32_t next = at + 1 < word.size() ? word[at + 1] : U' ';
    const bool soft = next == U'e' || next == U'i' || next == U'y';
    switch (c)
    {
    case U'b': return U"b";
    case U'c': return soft ? U"s" : U"k";
    case U'd': return U"d";
    case U'f': return U"f";
    case U'g': return soft && at > 0 ? U"ʤ" : U"ɡ";
    case U'h': return U"h";
    case U'j': return U"ʤ";
    case U'k': case U'q': return U"k";
    case U'l': return U"l";
    case U'm': return U"m";
    case U'n': return U"n";
    case U'p': return U"p";
    case U'r': return U"ɹ";
    case U's': return at > 0 && IsVowelLetter(word[at - 1]) && IsVowelLetter(next) ? U"z" : U"s";
    case U't': return U"t";
    case U'v': return U"v";
    case U'w': return U"w";
    case U'x': return U"ks";
    case U'z': return U"z";
    default: return U"";
    }
}

std::u32string_view Vowel(std::u32string_view word, std::size_t at)
{
    // One consonant and a final e, or an open syllable's end, make it long.
    const bool longer = at + 2 < word.size() && !IsVowelLetter(word[at + 1]) && word[at + 2] == U'e' && at + 3 == word.size();
    switch (word[at])
    {
    case U'a': return longer ? U"A" : U"æ";
    case U'e': return longer ? U"i" : U"ɛ";
    case U'i': case U'y': return longer ? U"I" : U"ɪ";
    case U'o': return longer ? U"O" : U"ɑ";
    default: return longer ? U"u" : U"ʌ";
    }
}
} // namespace

std::u32string LetterSounds(std::u32string_view spelled)
{
    const std::u32string word = Lower(spelled);
    std::u32string sounds;
    for (std::size_t at = 0; at < word.size();)
    {
        bool ruled = false;
        for (const Rule& rule : kRules)
        {
            std::size_t length = 0;
            if (!Matches(rule, word, at, length))
                continue;
            // A final e or vowel rule needs a vowel before it, or the word has none.
            if (rule.sound.empty() && std::none_of(sounds.begin(), sounds.end(), IsVowelSound))
                continue;
            sounds += rule.sound;
            at += length;
            ruled = true;
            break;
        }
        if (ruled)
            continue;
        if (IsVowelLetter(word[at]))
            sounds += Vowel(word, at);
        else if (at == 0 || word[at] != word[at - 1])
            sounds += Consonant(word, at);
        ++at;
    }
    // The main stress is on the first vowel of a short word and the last but one of a long one.
    std::vector<std::size_t> vowels;
    for (std::size_t at = 0; at < sounds.size(); ++at)
        if (IsVowelSound(sounds[at]) && sounds[at] != U'ᵊ')
            vowels.push_back(at);
    if (!vowels.empty())
        sounds.insert(vowels.size() < 3 ? vowels.front() : vowels[vowels.size() - 2], 1, U'ˈ');
    return sounds;
}

} // namespace GameEngine::Speech
