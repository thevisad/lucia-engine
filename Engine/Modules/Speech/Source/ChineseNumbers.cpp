#include "ChineseNumbers.h"

#include "PhonemeText.h"

#include <array>
#include <functional>
#include <optional>

namespace GameEngine::Speech
{

namespace
{
constexpr std::u32string_view kNumerals = U"零一二三四五六七八九";
constexpr std::array<std::u32string_view, 16> kUnits = {U"",  U"十", U"百", U"千", U"万", U"十", U"百", U"千",
                                                        U"亿", U"十", U"百", U"千", U"万", U"十", U"百", U"千"};
constexpr std::array<std::u32string_view, 34> kMeasureWords = {
    U"斤", U"克", U"千克", U"公斤", U"吨", U"米", U"厘米", U"毫米", U"公里", U"升", U"毫升", U"元", U"角", U"分", U"个", U"只", U"条",
    U"张", U"块", U"瓶", U"杯", U"份", U"本", U"辆", U"台", U"匹", U"头", U"位", U"亩", U"小时", U"分钟", U"秒", U"天", U"半"};
constexpr std::size_t kMostDecimals = 16;

// Python's str.replace: each match from the left, not overlapping.
std::u32string Replaced(std::u32string_view text, std::u32string_view from, std::u32string_view to)
{
    std::u32string result;
    for (std::size_t at = 0;;)
    {
        const std::size_t found = text.find(from, at);
        if (found == std::u32string_view::npos)
            return result.append(text.substr(at));
        result.append(text.substr(at, found - at)).append(to);
        at = found + from.size();
    }
}

std::size_t DigitsFrom(std::u32string_view text, std::size_t at)
{
    while (at < text.size() && IsDigit(text[at]))
        ++at;
    return at;
}

std::optional<std::u32string> Integer(std::u32string_view digits)
{
    while (digits.size() > 1 && digits[0] == U'0')
        digits.remove_prefix(1);
    if (digits.empty() || digits.size() > kUnits.size())
        return std::nullopt;
    const std::size_t count = digits.size();
    std::u32string said;
    for (std::size_t index = 0; index < count; ++index)
    {
        const std::size_t place = count - index - 1;
        if (digits[index] != U'0')
        {
            said += kNumerals[digits[index] - U'0'];
            said += kUnits[place];
            continue;
        }
        if (place % 4 == 0)
        {
            said += U'零';
            said += kUnits[place];
        }
        if (index > 0 && said.back() != U'零')
            said += U'零';
    }
    for (const auto& [from, to] : {std::pair{U"零零", U"零"}, {U"零万", U"万"}, {U"零亿", U"亿"}, {U"亿万", U"亿"}})
        said = Replaced(said, from, to);
    const std::size_t first = said.find_first_not_of(U'零');
    said = first == std::u32string::npos ? std::u32string() : said.substr(first, said.find_last_not_of(U'零') - first + 1);
    // 万零三千 is 万三千.
    for (std::size_t at = 0; at + 3 < said.size(); ++at)
        if ((said[at] == U'万' || said[at] == U'亿') && said[at + 1] == U'零' &&
            std::u32string_view(U"一二三四五六七八九壹贰叁肆伍陆柒捌玖").find(said[at + 2]) != std::u32string_view::npos &&
            (said[at + 3] == U'千' || said[at + 3] == U'仟'))
            said.erase(at + 1, 1);
    if (said.starts_with(U"一十"))
        said.erase(0, 1);
    return said.empty() ? std::u32string(U"零") : said;
}

// cn2an's an2cn: "low" in numerals with their units, "direct" digit by digit. None when it refuses the number.
std::optional<std::u32string> Numerals(std::u32string_view number, bool direct)
{
    std::u32string said;
    if (!number.empty() && number[0] == U'-')
    {
        said = U"负";
        number.remove_prefix(1);
    }
    if (direct)
    {
        for (const char32_t c : number)
            said += c == U'.' ? U'点' : kNumerals[c - U'0'];
        return said;
    }
    const std::size_t point = number.find(U'.');
    if (point != std::u32string_view::npos && number.find(U'.', point + 1) != std::u32string_view::npos)
        return std::nullopt;
    const std::optional<std::u32string> whole = Integer(number.substr(0, point));
    if (!whole)
        return std::nullopt;
    said += *whole;
    if (point != std::u32string_view::npos && point + 1 < number.size())
    {
        said += U'点';
        for (const char32_t c : number.substr(point + 1, kMostDecimals))
            said += kNumerals[c - U'0'];
    }
    return said;
}

std::u32string LowOr(std::u32string_view number)
{
    return Numerals(number, false).value_or(std::u32string(number));
}

bool MeasureWordAt(std::u32string_view text, std::size_t at)
{
    for (const std::u32string_view word : kMeasureWords)
        if (text.substr(at).starts_with(word))
            return true;
    return false;
}

// The end of `-?(\d+\.)?\d+` matched at `at`, or 0; `percent` wants a % after it.
std::size_t NumberEnd(std::u32string_view text, std::size_t at, bool percent)
{
    std::size_t start = at;
    if (start < text.size() && text[start] == U'-')
        ++start;
    const std::size_t whole = DigitsFrom(text, start);
    if (whole == start)
        return 0;
    if (whole < text.size() && text[whole] == U'.')
    {
        const std::size_t part = DigitsFrom(text, whole + 1);
        if (part > whole + 1 && (!percent || (part < text.size() && text[part] == U'%')))
            return percent ? part + 1 : part;
    }
    if (percent)
        return whole < text.size() && text[whole] == U'%' ? whole + 1 : 0;
    return whole;
}

// Python's re.sub: the first match from each place on is replaced, and the search goes on after it.
std::u32string Substituted(std::u32string_view text, const std::function<std::size_t(std::size_t)>& match,
                           const std::function<std::u32string(std::u32string_view)>& replace)
{
    std::u32string result;
    for (std::size_t at = 0; at < text.size();)
    {
        const std::size_t end = match(at);
        if (end <= at)
        {
            result += text[at++];
            continue;
        }
        result += replace(text.substr(at, end - at));
        at = end;
    }
    return result;
}

std::u32string Ranges(std::u32string_view text)
{
    const auto match = [&](std::size_t at) -> std::size_t
    {
        const std::size_t first = NumberEnd(text, at, false);
        if (first == 0 || text[at] == U'-' || first >= text.size() || text[first] != U'-')
            return 0;
        const std::size_t whole = DigitsFrom(text, first + 1);
        if (whole == first + 1)
            return 0;
        const std::size_t second = NumberEnd(text, first + 1, false);
        return MeasureWordAt(text, second) ? second : MeasureWordAt(text, whole) ? whole : 0;
    };
    const auto replace = [](std::u32string_view range)
    {
        const std::size_t dash = range.find(U'-');
        const std::optional<std::u32string> from = Numerals(range.substr(0, dash), false);
        const std::optional<std::u32string> to = Numerals(range.substr(dash + 1), false);
        return from && to ? *from + U"到" + *to : std::u32string(range);
    };
    return Substituted(text, match, replace);
}

std::u32string Dates(std::u32string_view text)
{
    // (\d{2,4}年)?(\d{1,2}月)?(\d{1,2}日)?: as many digits as fit before each.
    const auto part = [&](std::size_t at, std::size_t fewest, std::size_t most, char32_t unit) -> std::size_t
    {
        for (std::size_t count = most; count >= fewest; --count)
            if (at + count < text.size() && DigitsFrom(text, at) >= at + count && text[at + count] == unit)
                return at + count + 1;
        return at;
    };
    const auto match = [&](std::size_t at) { return part(part(part(at, 2, 4, U'年'), 1, 2, U'月'), 1, 2, U'日'); };
    const auto replace = [](std::u32string_view date)
    {
        std::u32string said;
        for (std::size_t at = 0; at < date.size();)
        {
            const std::size_t end = DigitsFrom(date, at);
            if (end == at)
            {
                said += date[at++];
                continue;
            }
            const bool year = end < date.size() && date[end] == U'年';
            said += Numerals(date.substr(at, end - at), year).value_or(std::u32string(date.substr(at, end - at)));
            at = end;
        }
        return said;
    };
    return Substituted(text, match, replace);
}

std::u32string Fractions(std::u32string_view text)
{
    const auto match = [&](std::size_t at) -> std::size_t
    {
        const std::size_t top = DigitsFrom(text, at);
        if (top == at || top >= text.size() || text[top] != U'/')
            return 0;
        const std::size_t bottom = DigitsFrom(text, top + 1);
        return bottom > top + 1 ? bottom : 0;
    };
    const auto replace = [](std::u32string_view fraction)
    {
        const std::size_t slash = fraction.find(U'/');
        return LowOr(fraction.substr(slash + 1)) + U"分之" + LowOr(fraction.substr(0, slash));
    };
    return Substituted(text, match, replace);
}

std::u32string Percentages(std::u32string_view text)
{
    const auto match = [&](std::size_t at) { return NumberEnd(text, at, true); };
    const auto replace = [](std::u32string_view percent)
    {
        const std::optional<std::u32string> said = Numerals(percent.substr(0, percent.size() - 1), false);
        return said ? U"百分之" + *said : std::u32string(percent);
    };
    return Substituted(text, match, replace);
}

std::u32string Degrees(std::u32string_view text)
{
    const auto match = [&](std::size_t at) -> std::size_t
    {
        const std::size_t end = DigitsFrom(text, at);
        return end > at && end < text.size() && text[end] == U'℃' ? end + 1 : 0;
    };
    const auto replace = [](std::u32string_view degrees)
    {
        const std::optional<std::u32string> said = Numerals(degrees.substr(0, degrees.size() - 1), false);
        return said ? *said + U"摄氏度" : std::u32string(degrees);
    };
    return Substituted(text, match, replace);
}
} // namespace

std::u32string ChineseNumerals(std::u32string_view text)
{
    std::u32string digits(text);
    for (char32_t& c : digits)
        if (c >= U'０' && c <= U'９')
            c = c - U'０' + U'0';
    std::u32string said = Degrees(Percentages(Fractions(Dates(Ranges(digits)))));
    const auto number = [&](std::size_t at) { return NumberEnd(said, at, false); };
    return Substituted(said, number, LowOr);
}

} // namespace GameEngine::Speech
