#include "EnglishPhonemes.h"

#include "EnglishNumbers.h"
#include "LetterSounds.h"
#include "PhonemeText.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <utility>

namespace GameEngine::Speech
{

namespace
{
constexpr std::u32string_view kVowels = U"AIOQWYaiuæɑɒɔəɛɜɪʊʌᵻ";
constexpr std::u32string_view kConsonants = U"bdfhjklmnpstvwzðŋɡɹɾʃʒʤʧθ";
constexpr std::u32string_view kTaus = U"AIOWYiuæɑəɛɪɹʊʌ";
constexpr std::u32string_view kDiphthongs = U"AIOQWYʤʧ";
constexpr std::u32string_view kMarks = U";:,.!?—…\"“”";
constexpr std::u32string_view kPauses = U";:,.!?—…";
constexpr std::u32string_view kJunk = U"',-._‘’/";
constexpr char32_t kPrimary = U'ˈ';
constexpr char32_t kSecondary = U'ˌ';

bool Has(std::u32string_view set, char32_t c)
{
    return set.find(c) != std::u32string_view::npos;
}

bool HasStress(std::u32string_view sound)
{
    return Has(sound, kPrimary) || Has(sound, kSecondary);
}

bool HasVowel(std::u32string_view sound)
{
    return std::any_of(sound.begin(), sound.end(), [](char32_t c) { return Has(kVowels, c); });
}

void Remove(std::u32string& sound, char32_t c)
{
    std::erase(sound, c);
}

// Puts a stress mark right before the first vowel after it.
std::u32string Stressed(char32_t mark, std::u32string_view sound)
{
    const std::size_t vowel = sound.find_first_of(kVowels);
    std::u32string result(sound);
    result.insert(vowel == std::u32string_view::npos ? 0 : vowel, 1, mark);
    return result;
}

std::u32string WithStress(std::u32string sound, std::optional<double> stress)
{
    if (!stress)
        return sound;
    const bool primary = Has(sound, kPrimary);
    if (*stress < -1.0)
    {
        Remove(sound, kPrimary);
        Remove(sound, kSecondary);
        return sound;
    }
    if (*stress == -1.0 || ((*stress == 0.0 || *stress == -0.5) && primary))
    {
        Remove(sound, kSecondary);
        std::replace(sound.begin(), sound.end(), kPrimary, kSecondary);
        return sound;
    }
    if (*stress >= 0.0 && *stress <= 1.0 && !HasStress(sound))
        return HasVowel(sound) ? Stressed(kSecondary, sound) : sound;
    if (*stress >= 1.0 && !primary && Has(sound, kSecondary))
    {
        std::replace(sound.begin(), sound.end(), kSecondary, kPrimary);
        return sound;
    }
    if (*stress > 1.0 && !HasStress(sound))
        return HasVowel(sound) ? Stressed(kPrimary, sound) : sound;
    return sound;
}

int Weight(std::u32string_view sound)
{
    int weight = 0;
    for (const char32_t c : sound)
        weight += Has(kDiphthongs, c) ? 2 : 1;
    return weight;
}

bool IsWordLike(std::u32string_view word)
{
    return std::all_of(word.begin(), word.end(),
                       [](char32_t c) { return (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z') || c == U'\'' || c == U'-'; });
}

bool IsAlpha(std::u32string_view word)
{
    return !word.empty() && std::all_of(word.begin(), word.end(), IsLetter);
}

bool EndsWith(std::u32string_view word, std::u32string_view end)
{
    return word.size() >= end.size() && word.substr(word.size() - end.size()) == end;
}

std::u32string Without(const std::u32string& word, std::size_t count)
{
    return word.substr(0, word.size() - count);
}

template <std::size_t Count>
bool OneOf(std::u32string_view word, const std::array<std::u32string_view, Count>& words)
{
    return std::find(words.begin(), words.end(), word) != words.end();
}

std::u32string PluralSound(std::u32string stem)
{
    if (stem.empty())
        return stem;
    if (Has(U"ptkfθ", stem.back()))
        return stem + U"s";
    if (Has(U"szʃʒʧʤ", stem.back()))
        return stem + U"ᵻz";
    return stem + U"z";
}

std::u32string PastSound(std::u32string stem)
{
    if (stem.empty())
        return stem;
    const char32_t last = stem.back();
    if (Has(U"pkfθʃsʧ", last))
        return stem + U"t";
    if (last == U'd')
        return stem + U"ᵻd";
    if (last != U't')
        return stem + U"d";
    if (stem.size() < 2)
        return stem + U"ɪd";
    if (Has(kTaus, stem[stem.size() - 2]))
        return Without(stem, 1) + U"ɾᵻd";
    return stem + U"ᵻd";
}

std::u32string GoingSound(std::u32string stem)
{
    if (stem.size() > 1 && stem.back() == U't' && Has(kTaus, stem[stem.size() - 2]))
        return Without(stem, 1) + U"ɾɪŋ";
    return stem.empty() ? stem : stem + U"ɪŋ";
}

std::optional<std::uint64_t> Integer(std::u32string_view digits)
{
    if (digits.empty() || digits.size() > 18)
        return std::nullopt;
    std::uint64_t value = 0;
    for (const char32_t c : digits)
    {
        if (!IsDigit(c))
            return std::nullopt;
        value = value * 10 + (c - U'0');
    }
    return value;
}
} // namespace

bool EnglishPhonemes::AddLexicon(const std::string& path, bool sure, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    const nlohmann::json read = nlohmann::json::parse(file, nullptr, /*allow_exceptions=*/false);
    if (!read.is_object())
    {
        error = path + " is not a lexicon";
        return false;
    }
    Lexicon& lexicon = m_Lexicons.emplace_back();
    lexicon.sure = sure;
    lexicon.words.reserve(read.size());
    for (const auto& [word, value] : read.items())
    {
        Entry entry;
        if (value.is_string())
        {
            entry.sound = FromUtf8(value.get<std::string>());
        }
        else if (value.is_object() && value.contains("DEFAULT") && value["DEFAULT"].is_string())
        {
            entry.sound = FromUtf8(value["DEFAULT"].get<std::string>());
            for (const auto& [tag, sound] : value.items())
                if (tag != "DEFAULT")
                    entry.byTag.emplace_back(tag, sound.is_string() ? std::optional(FromUtf8(sound.get<std::string>())) : std::nullopt);
        }
        else
        {
            continue;
        }
        lexicon.words.emplace(FromUtf8(word), std::move(entry));
    }
    return true;
}

const EnglishPhonemes::Entry* EnglishPhonemes::FindIn(const Lexicon& lexicon, const std::u32string& word) const
{
    if (const auto at = lexicon.words.find(word); at != lexicon.words.end())
        return &at->second;
    if (word.size() < 2)
        return nullptr;
    // A small word is found capitalized, at a sentence's start, and a name in small letters.
    const std::u32string lower = Lower(word);
    if (word == lower)
    {
        const auto at = lexicon.words.find(Capitalized(word));
        return at != lexicon.words.end() ? &at->second : nullptr;
    }
    if (word != Capitalized(lower))
        return nullptr;
    const auto at = lexicon.words.find(lower);
    return at != lexicon.words.end() ? &at->second : nullptr;
}

const EnglishPhonemes::Entry* EnglishPhonemes::Sure(const std::u32string& word) const
{
    for (const Lexicon& lexicon : m_Lexicons)
        if (lexicon.sure)
            if (const Entry* entry = FindIn(lexicon, word))
                return entry;
    return nullptr;
}

const EnglishPhonemes::Entry* EnglishPhonemes::Unsure(const std::u32string& word) const
{
    for (const Lexicon& lexicon : m_Lexicons)
        if (!lexicon.sure)
            if (const Entry* entry = FindIn(lexicon, word))
                return entry;
    return nullptr;
}

bool EnglishPhonemes::IsKnown(const std::u32string& word) const
{
    if (word.empty())
        return false;
    if (Sure(word) != nullptr || Unsure(word) != nullptr || word == U"%" || word == U"&" || word == U"+" || word == U"@")
        return true;
    if (!IsAlpha(word) || !IsWordLike(word))
        return false;
    if (word.size() == 1)
        return true;
    if (word == Upper(word) && Sure(Lower(word)) != nullptr)
        return true;
    return std::u32string_view(word).substr(1) == Upper(std::u32string_view(word).substr(1));
}

// The word's letters, one by one, the last one stressed.
EnglishPhonemes::Said EnglishPhonemes::Spell(std::u32string_view word) const
{
    std::u32string sound;
    for (const char32_t c : word)
    {
        if (!IsLetter(c))
            continue;
        const Entry* letter = Sure(std::u32string(1, ToUpper(c)));
        if (letter == nullptr)
            return {};
        sound += letter->sound;
    }
    if (sound.empty())
        return {};
    sound = WithStress(std::move(sound), 0.0);
    if (const std::size_t last = sound.rfind(kSecondary); last != std::u32string::npos)
        sound[last] = kPrimary;
    return {std::move(sound), true};
}

EnglishPhonemes::Said EnglishPhonemes::Special(const std::u32string& word, Tag tag, const Context& context) const
{
    if (word == U"%")
        return Lookup(U"percent", Tag::Unknown, std::nullopt, &context);
    if (word == U"&")
        return Lookup(U"and", Tag::Unknown, std::nullopt, &context);
    if (word == U"+")
        return Lookup(U"plus", Tag::Unknown, std::nullopt, &context);
    if (word == U"@")
        return Lookup(U"at", Tag::Unknown, std::nullopt, &context);
    const std::size_t dot = word.find(U'.');
    if (dot != std::u32string::npos && dot + 1 < word.size() && dot > 0)
    {
        // U.S., e.g.: letters with dots between.
        std::size_t longest = 0, run = 0;
        bool letters = true;
        for (const char32_t c : word)
        {
            run = c == U'.' ? 0 : run + 1;
            longest = std::max(longest, run);
            letters &= c == U'.' || IsLetter(c);
        }
        if (letters && longest < 3)
            return Spell(word);
    }
    const std::u32string lower = Lower(word);
    if (lower == U"a")
        return {context.vowel.has_value() || word == U"a" ? U"ɐ" : U"ˈA", true};
    if (lower == U"am" && Sure(U"am") != nullptr)
        return {!context.vowel.has_value() || word != U"am" ? Sure(U"am")->sound : U"ɐm", true};
    if (lower == U"an")
        return {U"ɐn", true};
    if (word == U"I")
        return {U"ˌI", true};
    if ((lower == U"to") && Sure(U"to") != nullptr)
        return {!context.vowel.has_value() ? Sure(U"to")->sound : *context.vowel ? U"tʊ" : U"tə", true};
    if (lower == U"in")
        return {!context.vowel.has_value() ? U"ˈɪn" : U"ɪn", true};
    if (lower == U"the")
        return {context.vowel.value_or(false) ? U"ði" : U"ðə", true};
    if (lower == U"vs" || lower == U"vs.")
        return Lookup(U"versus", Tag::Unknown, std::nullopt, &context);
    if (lower == U"used" && Sure(U"used") != nullptr)
    {
        const Entry& used = *Sure(U"used");
        for (const auto& [name, sound] : used.byTag)
            if (name == "VBD" && context.to && sound && tag != Tag::Noun)
                return {*sound, true};
        return {used.sound, true};
    }
    return {};
}

EnglishPhonemes::Said EnglishPhonemes::Lookup(std::u32string word, Tag tag, std::optional<double> stress, const Context* context) const
{
    if (word == Upper(word) && Sure(word) == nullptr)
        word = Lower(word);
    const Entry* entry = Sure(word);
    if (entry == nullptr)
        entry = Unsure(word);
    if (entry == nullptr)
        return Spell(word);
    std::optional<std::u32string> sound = entry->sound;
    if (!entry->byTag.empty())
    {
        std::string_view name;
        switch (tag)
        {
        case Tag::Noun: name = "NOUN"; break;
        case Tag::Verb: name = "VERB"; break;
        case Tag::Adjective: name = "ADJ"; break;
        case Tag::Adverb: name = "ADV"; break;
        case Tag::Past: name = "VBD"; break;
        case Tag::Participle: name = "VBN"; break;
        case Tag::Determiner: name = "DT"; break;
        case Tag::Unknown: break;
        }
        const auto named = [&](std::string_view wanted)
        { return std::find_if(entry->byTag.begin(), entry->byTag.end(), [&](const auto& one) { return one.first == wanted; }); };
        auto at = entry->byTag.end();
        if (context != nullptr && !context->vowel.has_value())
            at = named("None");
        if (at == entry->byTag.end())
            at = named(name);
        if (at == entry->byTag.end() && (tag == Tag::Past || tag == Tag::Participle))
            at = named("VERB");
        // A noun's entry without a sound is an abbreviation, spelled; only capitals are one.
        if (at != entry->byTag.end() && (at->second.has_value() || word == Upper(word)))
            sound = at->second;
    }
    if (!sound)
        return Spell(word);
    return {WithStress(*sound, stress), true};
}

EnglishPhonemes::Said EnglishPhonemes::Plural(const std::u32string& word, Tag tag, std::optional<double> stress, const Context* context) const
{
    if (word.size() < 3 || word.back() != U's')
        return {};
    std::u32string stem;
    if (!EndsWith(word, U"ss") && IsKnown(Without(word, 1)))
        stem = Without(word, 1);
    else if ((EndsWith(word, U"'s") || (word.size() > 4 && EndsWith(word, U"es") && !EndsWith(word, U"ies"))) && IsKnown(Without(word, 2)))
        stem = Without(word, 2);
    else if (word.size() > 4 && EndsWith(word, U"ies") && IsKnown(Without(word, 3) + U"y"))
        stem = Without(word, 3) + U"y";
    else
        return {};
    Said said = Lookup(stem, tag, stress, context);
    said.sound = PluralSound(std::move(said.sound));
    return said;
}

EnglishPhonemes::Said EnglishPhonemes::Pasted(const std::u32string& word, Tag tag, std::optional<double> stress, const Context* context) const
{
    if (word.size() < 4 || word.back() != U'd')
        return {};
    std::u32string stem;
    if (!EndsWith(word, U"dd") && IsKnown(Without(word, 1)))
        stem = Without(word, 1);
    else if (word.size() > 4 && EndsWith(word, U"ed") && !EndsWith(word, U"eed") && IsKnown(Without(word, 2)))
        stem = Without(word, 2);
    else
        return {};
    Said said = Lookup(stem, tag, stress, context);
    said.sound = PastSound(std::move(said.sound));
    return said;
}

EnglishPhonemes::Said EnglishPhonemes::Going(const std::u32string& word, Tag tag, std::optional<double> stress, const Context* context) const
{
    if (word.size() < 5 || !EndsWith(word, U"ing"))
        return {};
    const bool doubled = word.size() > 5 && word[word.size() - 4] == word[word.size() - 5] && Has(U"bcdgklmnprstvxz", word[word.size() - 4]);
    std::u32string stem;
    if (word.size() > 5 && IsKnown(Without(word, 3)))
        stem = Without(word, 3);
    else if (IsKnown(Without(word, 3) + U"e"))
        stem = Without(word, 3) + U"e";
    else if (word.size() > 5 && (doubled || EndsWith(word, U"cking")) && IsKnown(Without(word, 4)))
        stem = Without(word, 4);
    else
        return {};
    Said said = Lookup(stem, tag, stress, context);
    said.sound = GoingSound(std::move(said.sound));
    return said;
}

EnglishPhonemes::Said EnglishPhonemes::Word(std::u32string word, Tag tag, std::optional<double> stress, const Context& context) const
{
    if (Said special = Special(word, tag, context); special.known)
        return special;
    const std::u32string lower = Lower(word);
    std::u32string letters = word;
    std::erase(letters, U'\'');
    const std::u32string_view tail = std::u32string_view(word).substr(std::min<std::size_t>(1, word.size()));
    if (word.size() > 1 && IsAlpha(letters) && word != lower && Sure(word) == nullptr && Unsure(word) == nullptr &&
        (word == Upper(word) || tail == Lower(tail)) &&
        (Sure(lower) != nullptr || Unsure(lower) != nullptr || Plural(lower, tag, stress, &context).known ||
         Pasted(lower, tag, stress, &context).known || Going(lower, tag, stress, &context).known))
        word = lower;
    if (IsKnown(word))
        return Lookup(word, tag, stress, &context);
    if (EndsWith(word, U"s'") && IsKnown(Without(word, 2) + U"'s"))
        return Lookup(Without(word, 2) + U"'s", tag, stress, &context);
    if (EndsWith(word, U"'") && IsKnown(Without(word, 1)))
        return Lookup(Without(word, 1), tag, stress, &context);
    if (Said said = Plural(word, tag, stress, &context); said.known)
        return said;
    if (Said said = Pasted(word, tag, stress, &context); said.known)
        return said;
    return Going(word, tag, stress ? stress : std::optional(0.5), &context);
}

std::u32string EnglishPhonemes::Words(const std::vector<std::string>& words) const
{
    std::u32string sounds;
    for (const std::string& word : words)
    {
        if (!sounds.empty())
            sounds += U' ';
        sounds += word == "oh" ? WithStress(Lookup(U"O", Tag::Unknown, std::nullopt, nullptr).sound, -2.0)
                               : Lookup(FromUtf8(word), Tag::Unknown, std::nullopt, nullptr).sound;
    }
    return sounds;
}

// A number: whole, with decimals, an ordinal (3rd), a year, money, with -s, and digit by digit inside a word.
EnglishPhonemes::Said EnglishPhonemes::NumberSound(std::u32string word, char32_t currency, bool head) const
{
    std::size_t end = word.size();
    while (end > 0 && (IsLower(word[end - 1]) || word[end - 1] == U'\''))
        --end;
    const std::u32string suffix = word.substr(end);
    word.resize(end);
    if (word.empty())
        return {};
    std::vector<std::string> words;
    if (word.front() == U'-')
    {
        words.emplace_back("minus");
        word.erase(0, 1);
    }
    std::u32string plain = word;
    std::erase(plain, U',');
    const std::size_t dot = plain.find(U'.');
    const std::u32string whole = plain.substr(0, dot);
    const auto add = [&](const std::vector<std::string>& more) { words.insert(words.end(), more.begin(), more.end()); };
    const auto digits = [&](std::u32string_view text)
    {
        for (const char32_t c : text)
            if (IsDigit(c))
                add(CardinalWords(c - U'0'));
    };
    const std::optional<std::uint64_t> value = Integer(whole);
    const bool ordinal = suffix == U"st" || suffix == U"nd" || suffix == U"rd" || suffix == U"th";
    if (dot != std::u32string::npos && plain.find(U'.', dot + 1) != std::u32string::npos)
    {
        // A version or an address: part by part.
        std::size_t from = 0;
        while (from <= plain.size())
        {
            const std::size_t to = std::min(plain.find(U'.', from), plain.size());
            if (const std::optional<std::uint64_t> part = Integer(std::u32string_view(plain).substr(from, to - from)))
            {
                if (!words.empty())
                    words.emplace_back("point");
                add(CardinalWords(*part));
            }
            from = to + 1;
        }
    }
    else if (currency != 0 && value)
    {
        const std::optional<std::uint64_t> cents =
            dot != std::u32string::npos ? Integer(std::u32string_view((plain.substr(dot + 1) + U"00")).substr(0, 2)) : std::nullopt;
        const std::string unit = currency == U'$' ? "dollar" : currency == U'£' ? "pound" : currency == U'¥' ? "yen" : "euro";
        const std::string part = currency == U'£' ? "pence" : "cent";
        if (*value > 0 || !cents || *cents == 0)
        {
            add(CardinalWords(*value));
            words.push_back(*value == 1 || unit == "yen" ? unit : unit + "s");
        }
        if (cents && *cents > 0)
        {
            if (*value > 0)
                words.emplace_back("and");
            add(CardinalWords(*cents));
            words.push_back(*cents == 1 || part == "pence" ? part : part + "s");
        }
    }
    else if (ordinal && value && dot == std::u32string::npos)
    {
        add(OrdinalWords(*value));
    }
    else if (dot != std::u32string::npos)
    {
        if (value)
            add(CardinalWords(*value));
        words.emplace_back("point");
        digits(std::u32string_view(plain).substr(dot + 1));
    }
    else if (!value)
    {
        digits(plain);
    }
    else if (!head && (plain.size() > 3 || plain.front() == U'0'))
    {
        digits(plain);
    }
    else if (!head && plain.size() == 3 && !EndsWith(plain, U"00"))
    {
        digits(plain.substr(0, 1));
        if (plain[1] == U'0')
            words.emplace_back("oh");
        add(CardinalWords(*Integer(std::u32string_view(plain).substr(plain[1] == U'0' ? 2 : 1))));
    }
    else if (word.size() == 4 && IsDigits(word) && *value >= 1100 && *value < 2100)
    {
        add(YearWords(static_cast<std::uint32_t>(*value)));
    }
    else if (plain.size() > 1 && plain.front() == U'0')
    {
        digits(plain);
    }
    else
    {
        add(CardinalWords(*value));
    }
    if (words.empty())
        return {};
    std::u32string sound = Words(words);
    if (suffix == U"s" || suffix == U"'s")
        sound = PluralSound(std::move(sound));
    else if (suffix == U"ed" || suffix == U"'d")
        sound = PastSound(std::move(sound));
    else if (suffix == U"ing")
        sound = GoingSound(std::move(sound));
    return {std::move(sound), true};
}

EnglishPhonemes::Said EnglishPhonemes::Piecewise(const std::u32string& text, Tag tag, char32_t currency, bool head, const Context& context) const
{
    std::u32string word = text;
    std::replace(word.begin(), word.end(), U'‘', U'\'');
    std::replace(word.begin(), word.end(), U'’', U'\'');
    const std::optional<double> stress = word == Lower(word) ? std::nullopt : std::optional(word == Upper(word) ? 2.0 : 0.5);
    if (Said said = Word(word, tag, stress, context); said.known)
        return said;
    const bool digits = std::any_of(word.begin(), word.end(), IsDigit);
    const bool numeric = digits && std::all_of(word.begin(), word.end(), [](char32_t c)
                                               { return IsDigit(c) || c == U',' || c == U'.' || c == U'-' || IsLower(c) || c == U'\''; }) &&
                         (IsDigit(word.front()) || word.front() == U'-' || word.front() == U'.');
    if (numeric)
    {
        std::size_t end = word.size();
        while (end > 0 && (IsLower(word[end - 1]) || word[end - 1] == U'\''))
            --end;
        const std::u32string_view suffix = std::u32string_view(word).substr(end);
        constexpr std::array<std::u32string_view, 10> kSuffixes = {U"", U"st", U"nd", U"rd", U"th", U"s", U"'s", U"ed", U"'d", U"ing"};
        if (OneOf(suffix, kSuffixes))
            return NumberSound(word, currency, head);
    }
    return {};
}

void EnglishPhonemes::SplitWord(std::u32string_view word, bool space, std::vector<Piece>& pieces)
{
    const std::size_t first = pieces.size();
    const auto add = [&](std::u32string_view text)
    {
        Piece piece;
        piece.text = std::u32string(text);
        piece.head = pieces.size() == first;
        pieces.push_back(std::move(piece));
    };
    const auto quote = [](char32_t c) { return c == U'\'' || c == U'‘' || c == U'’'; };
    for (std::size_t at = 0; at < word.size();)
    {
        std::size_t to = at + 1;
        const char32_t c = word[at];
        if (IsDigit(c) || (c == U'.' && to < word.size() && IsDigit(word[to])) ||
            (c == U'-' && at == 0 && to < word.size() && IsDigit(word[to])))
        {
            while (to < word.size() && (IsDigit(word[to]) || ((word[to] == U'.' || word[to] == U',') && to + 1 < word.size() && IsDigit(word[to + 1]))))
                ++to;
            // 3rd, 1990s, 5's
            std::size_t letters = to;
            while (letters < word.size() && (IsLower(word[letters]) || quote(word[letters])))
                ++letters;
            const std::u32string_view suffix = word.substr(to, letters - to);
            constexpr std::array<std::u32string_view, 5> kSuffixes = {U"st", U"nd", U"rd", U"th", U"s"};
            if (letters == word.size() || !IsLetter(word[letters]))
                if (OneOf(suffix, kSuffixes))
                    to = letters;
        }
        else if (IsLetter(c))
        {
            while (to < word.size())
            {
                const bool letter = IsLetter(word[to]);
                const bool inside = quote(word[to]) && to + 1 < word.size() && IsLetter(word[to + 1]);
                // U.S., e.g.
                const bool dotted = word[to] == U'.' && to - at == 1 && to + 1 < word.size() && IsLetter(word[to + 1]);
                const bool dottedOn = word[to] == U'.' && to >= 2 && word[to - 2] == U'.';
                if (!letter && !inside && !dotted && !dottedOn)
                    break;
                // camelCase
                if (letter && IsLower(word[to - 1]) && IsUpper(word[to]))
                    break;
                ++to;
            }
            // A possessive's own apostrophe: dogs'
            if (to < word.size() && quote(word[to]) && to + 1 == word.size() && word[to - 1] == U's')
                ++to;
        }
        else if (c == U'-' || c == U'_')
        {
            while (to < word.size() && (word[to] == U'-' || word[to] == U'_'))
                ++to;
        }
        add(word.substr(at, to - at));
        at = to;
    }
    if (pieces.size() > first)
        pieces.back().space = space;
}

std::vector<EnglishPhonemes::Piece> EnglishPhonemes::Split(std::u32string_view text)
{
    constexpr std::array<std::u32string_view, 11> kAbbreviations = {U"mr.", U"mrs.", U"ms.", U"dr.",  U"st.", U"vs.",
                                                                    U"etc.", U"jr.", U"sr.", U"prof.", U"approx."};
    std::vector<Piece> pieces;
    bool open = false;
    const auto mark = [&](std::u32string sound, bool space)
    {
        Piece piece;
        piece.text = sound;
        piece.sound = std::move(sound);
        piece.done = true;
        piece.space = space;
        pieces.push_back(std::move(piece));
    };
    for (std::size_t at = 0; at < text.size();)
    {
        if (text[at] == U' ' || text[at] == U'\n' || text[at] == U'\t' || text[at] == U'\r')
        {
            if (!pieces.empty())
                pieces.back().space = true;
            ++at;
            continue;
        }
        std::size_t to = at;
        while (to < text.size() && text[to] != U' ' && text[to] != U'\n' && text[to] != U'\t' && text[to] != U'\r')
            ++to;
        std::u32string_view word = text.substr(at, to - at);
        at = to;
        // Marks before the word.
        while (!word.empty() && Has(U"\"“”([{‘*_~", word.front()) && word.size() > 0)
        {
            if (word.front() == U'"')
                open = !open;
            if (Has(U"\"“", word.front()))
                mark(U"“", false);
            else if (Has(U"([{", word.front()))
                mark(U"(", false);
            word.remove_prefix(1);
        }
        // Marks after it, kept for after the word.
        std::u32string after;
        while (!word.empty())
        {
            const char32_t last = word.back();
            const bool abbreviation = last == U'.' && (OneOf(Lower(word), kAbbreviations) || (word.size() > 2 && word[word.size() - 3] == U'.' && IsLetter(word[word.size() - 2])));
            if (abbreviation || !Has(U";:,.!?—…\"“”)]}*_~", last))
                break;
            after.insert(after.begin(), last);
            word.remove_suffix(1);
        }
        if (word == U"-" || word == U"–" || word == U"--")
            mark(U"—", false);
        else if (!word.empty())
            SplitWord(word, false, pieces);
        for (const char32_t c : after)
        {
            if (Has(U"\"“”", c))
            {
                mark(c == U'“' ? U"“" : U"”", false);
                open = false;
            }
            else if (Has(U")]}", c))
                mark(U")", false);
            else if (Has(kMarks, c))
                mark(std::u32string(1, c), false);
        }
        if (!pieces.empty() && to < text.size())
            pieces.back().space = true;
    }
    return pieces;
}

// The parts of speech that matter, from the words beside.
void EnglishPhonemes::TagPieces(std::vector<Piece>& pieces)
{
    constexpr std::array<std::u32string_view, 40> kBeforeVerb = {
        U"to",    U"will",  U"would", U"can",    U"could",  U"should", U"shall",  U"may",    U"might",  U"must",
        U"do",    U"does",  U"did",   U"don't",  U"doesn't", U"didn't", U"won't", U"can't",  U"couldn't", U"wouldn't",
        U"shouldn't", U"let's", U"i'll", U"you'll", U"we'll", U"they'll", U"i",   U"you",    U"we",     U"they",
        U"please", U"cannot", U"i'd", U"you'd",  U"we'd",   U"who",    U"gonna",  U"always", U"never",  U"help"};
    constexpr std::array<std::u32string_view, 34> kBeforeNoun = {
        U"a",    U"an",   U"the",   U"this",  U"that", U"these", U"those", U"my",   U"your", U"his", U"her", U"its",
        U"our",  U"their", U"some", U"any",   U"no",   U"every", U"each",  U"of",   U"in",   U"on",  U"at",  U"for",
        U"with", U"from", U"by",    U"new",   U"good", U"first", U"another", U"more", U"much", U"which"};
    constexpr std::array<std::u32string_view, 14> kBeforeParticiple = {
        U"have", U"has", U"had", U"i've", U"you've", U"we've", U"they've", U"was", U"were", U"been", U"is", U"are", U"be", U"it's"};
    constexpr std::array<std::u32string_view, 12> kObjects = {U"the", U"a", U"an", U"this", U"that", U"my", U"your", U"it", U"me", U"them", U"him", U"us"};
    // "that" joins a clause on after these, or before its subject; else it points at something.
    constexpr std::array<std::u32string_view, 34> kBeforeClause = {
        U"so",     U"know",  U"think", U"say",   U"said",  U"hope",      U"glad",      U"sure",       U"means",  U"thing", U"way", U"things",
        U"one",    U"ones",  U"anything", U"something", U"everything", U"happy", U"believe", U"feel", U"see", U"remember", U"guess",
        U"tell",   U"told",  U"heard", U"noticed", U"wish", U"promise", U"sad", U"day", U"moment", U"place", U"idea"};
    constexpr std::array<std::u32string_view, 24> kSubjects = {
        U"i",   U"you",  U"he",    U"she",   U"it",     U"we",     U"they",  U"i'm", U"you're", U"he's", U"she's", U"it's",
        U"we're", U"they're", U"i'll", U"you'll", U"the", U"a", U"an", U"my", U"your", U"there", U"there's", U"everyone"};
    const std::u32string none;
    for (std::size_t at = 0; at < pieces.size(); ++at)
    {
        if (pieces[at].done)
            continue;
        const std::u32string before = at > 0 && !pieces[at - 1].done ? Lower(pieces[at - 1].text) : none;
        const std::u32string after = at + 1 < pieces.size() && !pieces[at + 1].done ? Lower(pieces[at + 1].text) : none;
        std::u32string word = before;
        std::replace(word.begin(), word.end(), U'’', U'\'');
        const std::u32string self = Lower(pieces[at].text);
        std::u32string next = after;
        std::replace(next.begin(), next.end(), U'’', U'\'');
        if (self == U"that" || self == U"that's" || self == U"that’s")
            pieces[at].tag = !before.empty() && !next.empty() && (OneOf(word, kBeforeClause) || OneOf(next, kSubjects)) ? Tag::Unknown : Tag::Determiner;
        else if (OneOf(word, kBeforeParticiple))
            pieces[at].tag = Tag::Participle;
        else if (OneOf(word, kBeforeVerb))
            pieces[at].tag = Tag::Verb;
        else if (OneOf(word, kBeforeNoun) || EndsWith(word, U"'s"))
            // An adjective has a word after it that it belongs to.
            pieces[at].tag = Tag::Noun;
        else if (before.empty() && OneOf(after, kObjects))
            pieces[at].tag = Tag::Verb;
    }
}

EnglishPhonemes::Context EnglishPhonemes::After(const Context& context, const std::u32string& sound, const std::u32string& text)
{
    Context next;
    next.vowel = context.vowel;
    for (const char32_t c : sound)
    {
        if (Has(kPauses, c))
            next.vowel = std::nullopt;
        else if (Has(kVowels, c))
            next.vowel = true;
        else if (Has(kConsonants, c))
            next.vowel = false;
        else
            continue;
        break;
    }
    next.to = Lower(text) == U"to";
    return next;
}

// The stresses of a word of several pieces: half of them, the weakest, are lowered.
void EnglishPhonemes::Resolve(std::vector<Piece>& group) const
{
    int kinds = 0;
    bool letters = false, digits = false, others = false;
    for (const Piece& piece : group)
        for (const char32_t c : piece.text)
            if (!Has(kJunk, c))
                (IsLetter(c) ? letters : IsDigit(c) ? digits : others) = true;
    kinds = (letters ? 1 : 0) + (digits ? 1 : 0) + (others ? 1 : 0);
    const bool apart = kinds > 1 || std::any_of(group.begin(), group.end(), [](const Piece& piece) { return Has(piece.text, U'/'); });
    for (std::size_t index = 0; index < group.size(); ++index)
    {
        Piece& piece = group[index];
        if (piece.done)
        {
            piece.apart = index > 0 && apart;
            continue;
        }
        if (std::all_of(piece.text.begin(), piece.text.end(), [](char32_t c) { return Has(kJunk, c); }))
            piece.sound.clear();
        else if (piece.text.size() == 1 && Has(kPauses, piece.text[0]))
            piece.sound = piece.text;
        else if (std::any_of(piece.text.begin(), piece.text.end(), IsLetter))
            piece.sound = LetterSounds(piece.text);
        piece.apart = index > 0 && apart;
        piece.done = true;
    }
    if (apart)
        return;
    std::vector<std::tuple<bool, int, std::size_t>> said;
    for (std::size_t index = 0; index < group.size(); ++index)
        if (!group[index].sound.empty())
            said.emplace_back(Has(group[index].sound, kPrimary), Weight(group[index].sound), index);
    if (said.size() == 2 && group[std::get<2>(said[0])].text.size() == 1)
    {
        Piece& second = group[std::get<2>(said[1])];
        second.sound = WithStress(second.sound, -0.5);
        return;
    }
    const std::size_t stressed = static_cast<std::size_t>(std::count_if(said.begin(), said.end(), [](const auto& one) { return std::get<0>(one); }));
    if (said.size() < 2 || stressed <= (said.size() + 1) / 2)
        return;
    std::sort(said.begin(), said.end());
    said.resize(said.size() / 2);
    for (const auto& one : said)
    {
        Piece& weak = group[std::get<2>(one)];
        weak.sound = WithStress(weak.sound, -0.5);
    }
}

std::u32string EnglishPhonemes::Read(std::string_view utf8) const
{
    std::vector<Piece> pieces = Split(FromUtf8(utf8));
    // Money, percents, times: a sign before a number, or numbers with a colon.
    for (std::size_t at = 0; at + 1 < pieces.size(); ++at)
        if (!pieces[at].done && pieces[at].text.size() == 1 && Has(U"$£€¥", pieces[at].text[0]) && IsDigit(pieces[at + 1].text.front()))
        {
            pieces[at + 1].currency = pieces[at].text[0];
            pieces[at + 1].head = true;
            pieces[at].done = true;
        }
    for (std::size_t at = 0; at + 2 < pieces.size(); ++at)
        if (!pieces[at].done && IsDigits(pieces[at].text) && pieces[at].text.size() <= 2 && pieces[at + 1].text == U":" &&
            IsDigits(pieces[at + 2].text) && pieces[at + 2].text.size() == 2)
        {
            Piece& hour = pieces[at];
            Piece& minutes = pieces[at + 2];
            const std::uint64_t past = *Integer(minutes.text);
            hour.sound = Words(CardinalWords(*Integer(hour.text)));
            if (past > 0 && past < 10)
                hour.sound += U' ' + Words({"oh"}) + U' ' + Words(CardinalWords(past));
            else if (past >= 10)
                hour.sound += U' ' + Words(CardinalWords(past));
            hour.done = true;
            hour.space = minutes.space;
            pieces.erase(pieces.begin() + static_cast<std::ptrdiff_t>(at) + 1, pieces.begin() + static_cast<std::ptrdiff_t>(at) + 3);
        }
    TagPieces(pieces);

    // From the end, word by word: how a word is said may hang on the sound after it.
    Context context;
    for (std::size_t end = pieces.size(); end > 0;)
    {
        // The pieces of one word, with no space between.
        std::size_t begin = end - 1;
        while (begin > 0 && !pieces[begin].done && !pieces[begin - 1].done && !pieces[begin - 1].space)
            --begin;
        if (pieces[end - 1].done)
        {
            context = After(context, pieces[end - 1].sound, pieces[end - 1].text);
            --end;
            continue;
        }
        std::vector<Piece> group(pieces.begin() + static_cast<std::ptrdiff_t>(begin), pieces.begin() + static_cast<std::ptrdiff_t>(end));
        // The longest runs of pieces a lexicon has, from the end.
        std::size_t left = 0, right = group.size();
        while (left < right)
        {
            std::u32string joined;
            for (std::size_t index = left; index < right; ++index)
                joined += group[index].text;
            const Said said = Piecewise(joined, group[left].tag, group[left].currency, begin + left == 0 || group[left].head, context);
            if (said.known)
            {
                for (std::size_t index = left; index < right; ++index)
                {
                    group[index].done = true;
                    group[index].sound = index == left ? said.sound : std::u32string();
                }
                context = After(context, said.sound, joined);
                right = left;
                left = 0;
            }
            else if (left + 1 < right)
            {
                ++left;
            }
            else
            {
                --right;
                left = 0;
            }
        }
        // A word of letters no lexicon has, whole, is said from its letters.
        Resolve(group);
        for (const Piece& piece : group)
            if (!piece.sound.empty())
            {
                context = After(context, piece.sound, piece.text);
                break;
            }
        std::copy(group.begin(), group.end(), pieces.begin() + static_cast<std::ptrdiff_t>(begin));
        end = begin;
    }

    std::u32string sounds;
    for (const Piece& piece : pieces)
    {
        if (piece.apart && !sounds.empty() && sounds.back() != U' ' && !piece.sound.empty())
            sounds += U' ';
        sounds += piece.sound;
        if (piece.space && !sounds.empty() && sounds.back() != U' ')
            sounds += U' ';
    }
    while (!sounds.empty() && sounds.back() == U' ')
        sounds.pop_back();
    // Kokoro's own symbols for a flap and a glottal stop.
    std::replace(sounds.begin(), sounds.end(), U'ɾ', U'T');
    std::replace(sounds.begin(), sounds.end(), U'ʔ', U't');
    return sounds;
}

} // namespace GameEngine::Speech
