#include "JapanesePhonemes.h"

#include "JapaneseNumbers.h"
#include "PhonemeText.h"

#include <unicode/normalizer2.h>
#include <unicode/unistr.h>

#include <algorithm>
#include <format>
#include <unordered_map>

namespace GameEngine::Speech
{

namespace
{
using Table = std::unordered_map<std::u32string, std::u32string>;

// cutlet's HEPBURN as misaki has it: kana, pairs of kana, and marks to phonemes.
const Table& Kana()
{
    static const Table table = {
    {U"ぁ", U"a"}, {U"あ", U"a"}, {U"ぃ", U"i"}, {U"い", U"i"}, {U"ぅ", U"ɯ"}, {U"う", U"ɯ"}, {U"ぇ", U"e"}, {U"え", U"e"},
    {U"ぉ", U"o"}, {U"お", U"o"}, {U"か", U"ka"}, {U"が", U"ɡa"}, {U"き", U"kʲi"}, {U"ぎ", U"ɡʲi"}, {U"く", U"kɯ"},
    {U"ぐ", U"ɡɯ"}, {U"け", U"ke"}, {U"げ", U"ɡe"}, {U"こ", U"ko"}, {U"ご", U"ɡo"}, {U"さ", U"sa"}, {U"ざ", U"ʣa"},
    {U"し", U"ɕi"}, {U"じ", U"ʥi"}, {U"す", U"sɨ"}, {U"ず", U"zɨ"}, {U"せ", U"se"}, {U"ぜ", U"ʣe"}, {U"そ", U"so"},
    {U"ぞ", U"ʣo"}, {U"た", U"ta"}, {U"だ", U"da"}, {U"ち", U"ʨi"}, {U"ぢ", U"ʥi"}, {U"つ", U"ʦɨ"}, {U"づ", U"zɨ"},
    {U"て", U"te"}, {U"で", U"de"}, {U"と", U"to"}, {U"ど", U"do"}, {U"な", U"na"}, {U"に", U"ɲi"}, {U"ぬ", U"nɯ"},
    {U"ね", U"ne"}, {U"の", U"no"}, {U"は", U"ha"}, {U"ば", U"ba"}, {U"ぱ", U"pa"}, {U"ひ", U"çi"}, {U"び", U"bʲi"},
    {U"ぴ", U"pʲi"}, {U"ふ", U"ɸɯ"}, {U"ぶ", U"bɯ"}, {U"ぷ", U"pɯ"}, {U"へ", U"he"}, {U"べ", U"be"}, {U"ぺ", U"pe"},
    {U"ほ", U"ho"}, {U"ぼ", U"bo"}, {U"ぽ", U"po"}, {U"ま", U"ma"}, {U"み", U"mʲi"}, {U"む", U"mɯ"}, {U"め", U"me"},
    {U"も", U"mo"}, {U"ゃ", U"ja"}, {U"や", U"ja"}, {U"ゅ", U"jɯ"}, {U"ゆ", U"jɯ"}, {U"ょ", U"jo"}, {U"よ", U"jo"},
    {U"ら", U"ɾa"}, {U"り", U"ɾʲi"}, {U"る", U"ɾɯ"}, {U"れ", U"ɾe"}, {U"ろ", U"ɾo"}, {U"ゎ", U"βa"}, {U"わ", U"βa"},
    {U"ゐ", U"i"}, {U"ゑ", U"e"}, {U"を", U"o"}, {U"ゔ", U"vɯ"}, {U"ゕ", U"ka"}, {U"ゖ", U"ke"}, {U"ヷ", U"va"}, {U"ヸ", U"vʲi"},
    {U"ヹ", U"ve"}, {U"ヺ", U"vo"}, {U"いぇ", U"je"}, {U"うぃ", U"βi"}, {U"うぇ", U"βe"}, {U"うぉ", U"βo"}, {U"きぇ", U"kʲe"},
    {U"きゃ", U"kʲa"}, {U"きゅ", U"kʲɨ"}, {U"きょ", U"kʲo"}, {U"ぎゃ", U"ɡʲa"}, {U"ぎゅ", U"ɡʲɨ"}, {U"ぎょ", U"ɡʲo"},
    {U"くぁ", U"kᵝa"}, {U"くぃ", U"kᵝi"}, {U"くぇ", U"kᵝe"}, {U"くぉ", U"kᵝo"}, {U"ぐぁ", U"ɡᵝa"}, {U"ぐぃ", U"ɡᵝi"},
    {U"ぐぇ", U"ɡᵝe"}, {U"ぐぉ", U"ɡᵝo"}, {U"しぇ", U"ɕe"}, {U"しゃ", U"ɕa"}, {U"しゅ", U"ɕɨ"}, {U"しょ", U"ɕo"}, {U"じぇ", U"ʥe"},
    {U"じゃ", U"ʥa"}, {U"じゅ", U"ʥɨ"}, {U"じょ", U"ʥo"}, {U"ちぇ", U"ʨe"}, {U"ちゃ", U"ʨa"}, {U"ちゅ", U"ʨɨ"}, {U"ちょ", U"ʨo"},
    {U"ぢゃ", U"ʥa"}, {U"ぢゅ", U"ʥɨ"}, {U"ぢょ", U"ʥo"}, {U"つぁ", U"ʦa"}, {U"つぃ", U"ʦʲi"}, {U"つぇ", U"ʦe"}, {U"つぉ", U"ʦo"},
    {U"てぃ", U"tʲi"}, {U"てゅ", U"tʲɨ"}, {U"でぃ", U"dʲi"}, {U"でゅ", U"dʲɨ"}, {U"とぅ", U"tɯ"}, {U"どぅ", U"dɯ"}, {U"にぇ", U"ɲe"},
    {U"にゃ", U"ɲa"}, {U"にゅ", U"ɲɨ"}, {U"にょ", U"ɲo"}, {U"ひぇ", U"çe"}, {U"ひゃ", U"ça"}, {U"ひゅ", U"çɨ"}, {U"ひょ", U"ço"},
    {U"びゃ", U"bʲa"}, {U"びゅ", U"bʲɨ"}, {U"びょ", U"bʲo"}, {U"ぴゃ", U"pʲa"}, {U"ぴゅ", U"pʲɨ"}, {U"ぴょ", U"pʲo"}, {U"ふぁ", U"ɸa"},
    {U"ふぃ", U"ɸʲi"}, {U"ふぇ", U"ɸe"}, {U"ふぉ", U"ɸo"}, {U"ふゅ", U"ɸʲɨ"}, {U"ふょ", U"ɸʲo"}, {U"みゃ", U"mʲa"}, {U"みゅ", U"mʲɨ"},
    {U"みょ", U"mʲo"}, {U"りゃ", U"ɾʲa"}, {U"りゅ", U"ɾʲɨ"}, {U"りょ", U"ɾʲo"}, {U"ゔぁ", U"va"}, {U"ゔぃ", U"vʲi"}, {U"ゔぇ", U"ve"},
    {U"ゔぉ", U"vo"}, {U"ゔゅ", U"bʲɨ"}, {U"ゔょ", U"bʲo"}, {U"。", U"."}, {U"、", U","}, {U"？", U"?"}, {U"！", U"!"},
    {U"「", U"“"}, {U"」", U"”"}, {U"『", U"“"}, {U"』", U"”"}, {U"：", U":"}, {U"；", U";"}, {U"（", U"("}, {U"）", U")"},
    {U"《", U"("}, {U"》", U")"}, {U"【", U"["}, {U"】", U"]"}, {U"・", U" "}, {U"，", U","}, {U"～", U"—"}, {U"〜", U"—"},
    {U"—", U"—"}, {U"«", U"“"}, {U"»", U"”"}, {U"\u309A", U""}, {U"\u3099", U""},
    };
    return table;
}

constexpr std::u32string_view kSmallKana = U"ゃゅょぁぃぅぇぉ";
constexpr std::u32string_view kRepeatMarks = U"〃々ゝゞヽ";
constexpr std::u32string_view kPlain = U"かきくけこさしすせそたちつてとはひふへほ";
constexpr std::u32string_view kVoiced = U"がぎぐげござじずぜぞだぢづでどばびぶべぼ";
// The small katakana of Ainu, as the katakana they are said as.
constexpr std::u32string_view kAinuSmall = U"ㇰㇱㇲㇳㇴㇵㇶㇷㇸㇹㇺㇻㇼㇽㇾㇿ";
constexpr std::u32string_view kAinuSaid = U"クシストヌハヒフヘホムラリルレロ";

bool Has(std::u32string_view text, char32_t c)
{
    return text.find(c) != std::u32string_view::npos;
}

// Python's `part in text`, which the empty string always is.
bool Within(std::u32string_view part, std::u32string_view text)
{
    return text.find(part) != std::u32string_view::npos;
}

const std::u32string* Find(const Table& table, std::u32string_view key)
{
    const auto at = table.find(std::u32string(key));
    return at == table.end() ? nullptr : &at->second;
}

std::u32string Got(const Table& table, std::u32string_view key)
{
    const std::u32string* found = Find(table, key);
    return found != nullptr ? *found : std::u32string();
}

bool IsAnyDigit(char32_t c)
{
    return IsDigit(c) || (c >= U'０' && c <= U'９');
}

std::u32string Hiragana(std::u32string text)
{
    for (char32_t& c : text)
        if (c >= 0x30A1 && c <= 0x30F6)
            c -= 0x60;
        else if (c == U'ヽ' || c == U'ヾ')
            c -= 0x60;
    return text;
}

std::string Nfkc(const std::string& text)
{
    UErrorCode status = U_ZERO_ERROR;
    const icu::Normalizer2* normalizer = icu::Normalizer2::getNFKCInstance(status);
    if (U_FAILURE(status))
        return text;
    const icu::UnicodeString normalized =
        normalizer->normalize(icu::UnicodeString::fromUTF8(icu::StringPiece(text.data(), static_cast<int32_t>(text.size()))), status);
    if (U_FAILURE(status))
        return text;
    std::string result;
    normalized.toUTF8String(result);
    return result;
}

// One kana with the ones beside it (0 for none), as cutlet says it.
std::u32string SaidKana(char32_t before, char32_t kana, char32_t after)
{
    const Table& table = Kana();
    if (Has(kRepeatMarks, kana))
    {
        if (kana == U'ゝ' || kana == U'ヽ')
            return before != 0 ? std::u32string(1, before) : std::u32string();
        if (kana == U'ゞ' || kana == U'ヾ')
        {
            const std::size_t plain = before != 0 ? kPlain.find(before) : std::u32string_view::npos;
            return plain != std::u32string_view::npos ? Got(table, kVoiced.substr(plain, 1)) : std::u32string();
        }
        return {};
    }
    if (before != 0)
        if (const std::u32string* pair = Find(table, std::u32string{before, kana}))
            return *pair;
    if (after != 0 && Find(table, std::u32string{kana, after}) != nullptr)
        return {};
    if (after != 0 && Has(kSmallKana, after))
    {
        if (kana == U'っ')
            return {};
        std::u32string said = Got(table, std::u32string(1, kana));
        if (!said.empty())
            said.pop_back();
        return said + Got(table, std::u32string(1, after));
    }
    if (Has(kSmallKana, kana))
        return {};
    if (kana == U'ー')
        return U"ː";
    if (kana == U'っ')
        return U"ʔ";
    if (kana == U'ん')
    {
        // As it is said before the next sound: m, ŋ, ɲ, n, or ɴ.
        const std::u32string next = after != 0 ? Got(table, std::u32string(1, after)) : std::u32string();
        if (!next.empty())
        {
            if (Has(U"mpb", next[0]))
                return U"m";
            if (Has(U"kɡ", next[0]))
                return U"ŋ";
            if (next.starts_with(U"ɲ") || next.starts_with(U"ʨ") || next.starts_with(U"ʥ"))
                return U"ɲ";
            if (Has(U"ntdɾz", next[0]))
                return U"n";
        }
        return U"ɴ";
    }
    return Got(table, std::u32string(1, kana));
}

} // namespace

bool JapanesePhonemes::Load(const std::vector<std::string>& files, std::string& error)
{
    const std::string* words = FileNamed(files, "sys.dic");
    const std::string* unknown = FileNamed(files, "unk.dic");
    const std::string* categories = FileNamed(files, "char.bin");
    const std::string* costs = FileNamed(files, "matrix.bin");
    const std::string* known = FileNamed(files, "words.txt");
    if (words == nullptr || unknown == nullptr || categories == nullptr || costs == nullptr || known == nullptr)
    {
        error = "Japanese needs sys.dic, unk.dic, char.bin, matrix.bin and words.txt";
        return false;
    }
    if (!m_Tokenizer.Load(*words, *unknown, *categories, *costs, error))
        return false;
    m_Hiragana = m_Tokenizer.Category("HIRAGANA");
    m_Katakana = m_Tokenizer.Category("KATAKANA");
    m_Symbol = m_Tokenizer.Category("SYMBOL");
    if (m_Hiragana < 0 || m_Katakana < 0 || m_Symbol < 0)
    {
        error = std::format("{} has no HIRAGANA, KATAKANA or SYMBOL category", *categories);
        return false;
    }
    if (!ReadFile(*known, m_WordList))
    {
        error = std::format("{} cannot be read", *known);
        return false;
    }
    const std::vector<std::string_view> lines = TextLines(m_WordList);
    m_Known = std::unordered_set<std::string_view>(lines.begin(), lines.end());
    return true;
}

std::string JapanesePhonemes::Normalized(std::string_view text) const
{
    std::u32string points = FromUtf8(text);
    std::u32string before;
    for (std::size_t index = 0; index < points.size(); ++index)
    {
        const char32_t c = points[index];
        if ((c == U'〜' || c == U'～') && index + 1 < points.size() && IsAnyDigit(points[index + 1]))
            before += U"から";
        else if (const std::size_t small = kAinuSmall.find(c); small != std::u32string_view::npos)
            before += kAinuSaid[small];
        else
            before += c;
    }
    std::u32string normalized = FromUtf8(Nfkc(ToUtf8(before)));
    // mojimoji's zen_to_han, after NFKC, changes only these.
    for (char32_t& c : normalized)
        c = c == U'‘' ? U'`' : c == U'’' ? U'\'' : c == U'”' ? U'"' : c;
    // A number is read in kana, after a space.
    std::string result;
    for (std::size_t index = 0; index < normalized.size();)
    {
        std::size_t end = index;
        while (end < normalized.size() && IsDigit(normalized[end]))
            ++end;
        if (end == index)
        {
            result += ToUtf8(std::u32string_view(normalized).substr(index, 1));
            ++index;
            continue;
        }
        result += ' ' + JapaneseNumberKana(ToUtf8(std::u32string_view(normalized).substr(index, end - index)));
        index = end;
    }
    return result;
}

std::vector<JapanesePhonemes::Word> JapanesePhonemes::Words(const std::string& text) const
{
    std::vector<Word> words;
    for (const JapaneseTokenizer::Morpheme& morpheme : m_Tokenizer.Cut(text))
    {
        // A known word is read from its pronunciation, and an unknown run of katakana as it is written.
        const std::string_view read = morpheme.known && !morpheme.feature.empty() ? morpheme.feature : morpheme.surface;
        const int category = static_cast<int>(morpheme.category);
        words.push_back({std::string(morpheme.surface), Hiragana(FromUtf8(read)),
                         category == m_Katakana || morpheme.known ? m_Hiragana : category});
    }
    // A run of words of one category that misaki knows as one word is one word.
    std::vector<Word> grouped;
    for (std::size_t first = 0; first < words.size();)
    {
        std::size_t run = first + 1;
        while (run < words.size() && words[run].category == words[first].category)
            ++run;
        std::size_t last = first + 1;
        for (std::size_t end = run; end > first; --end)
        {
            std::string joined;
            for (std::size_t index = first; index < end; ++index)
                joined += words[index].surface;
            if (m_Known.contains(joined))
            {
                last = end;
                break;
            }
        }
        Word& word = grouped.emplace_back(words[first]);
        for (std::size_t index = first + 1; index < last; ++index)
        {
            word.surface += words[index].surface;
            word.kana += words[index].kana;
        }
        first = last;
    }
    return grouped;
}

std::u32string JapanesePhonemes::Said(const Word& word) const
{
    if (std::all_of(word.surface.begin(), word.surface.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; }))
        return FromUtf8(word.surface);
    if (word.category == m_Symbol)
    {
        std::u32string said;
        for (const char32_t c : FromUtf8(word.surface))
        {
            const std::u32string* mark = Find(Kana(), std::u32string(1, c));
            said += mark != nullptr ? *mark : std::u32string(1, c);
        }
        return said;
    }
    if (word.category != m_Hiragana)
        return {};
    std::u32string said;
    for (std::size_t index = 0; index < word.kana.size(); ++index)
        said += SaidKana(index > 0 ? word.kana[index - 1] : 0, word.kana[index], index + 1 < word.kana.size() ? word.kana[index + 1] : 0);
    return said;
}

std::u32string JapanesePhonemes::Read(std::string_view text) const
{
    if (text.empty())
        return {};
    struct Token
    {
        std::u32string said;
        bool space = false;
    };
    std::vector<Token> tokens;
    for (const Word& word : Words(Normalized(text)))
    {
        Token token{Said(word)};
        const std::u32string surface = FromUtf8(word.surface);
        // Spaces around marks as cutlet puts them; a word said as nothing counts as an opening mark.
        if (Within(surface, U"「『«") || Within(token.said, U"(["))
        {
            if (!tokens.empty())
                tokens.back().space = true;
        }
        else if (Within(surface, U"」』»") || Within(token.said, U"]).,?!:"))
        {
            if (!tokens.empty())
                tokens.back().space = false;
            token.space = true;
        }
        else
        {
            token.space = token.said != U" ";
        }
        tokens.push_back(std::move(token));
    }
    std::u32string joined;
    for (Token& token : tokens)
    {
        std::erase(token.said, U'っ');
        joined += token.said;
        if (token.space)
            joined += U' ';
    }

    // White space trimmed and each run of it one space; brackets as guillemets.
    std::u32string said;
    const auto first = std::find_if_not(joined.begin(), joined.end(), IsSpace);
    const auto last = std::find_if_not(joined.rbegin(), joined.rend(), IsSpace).base();
    for (auto at = first; at < last; ++at)
    {
        if (!IsSpace(*at))
            said += *at == U'(' ? U'«' : *at == U')' ? U'»' : *at;
        else if (said.empty() || said.back() != U' ')
            said += U' ';
    }
    // No space beside a glottal stop, but after a mark before it, or before a quote after it.
    std::u32string result;
    for (std::size_t index = 0; index < said.size(); ++index)
    {
        if (said[index] == U' ')
        {
            const char32_t before = index > 0 ? said[index - 1] : 0;
            const char32_t after = index + 1 < said.size() ? said[index + 1] : 0;
            const bool beforeStop = after == U'ʔ' && (before == 0 || !Has(U"!\",.:;?»—…”", before));
            const bool afterStop = before == U'ʔ' && (after == 0 || !Has(U"\"«“", after));
            if (beforeStop || afterStop)
                continue;
        }
        result += said[index];
    }
    return result;
}

} // namespace GameEngine::Speech
