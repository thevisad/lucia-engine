#include "EnglishNumbers.h"

#include <array>
#include <utility>

namespace GameEngine::Speech
{

namespace
{
constexpr std::array<const char*, 20> kSmall = {"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
                                                "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen",
                                                "seventeen", "eighteen", "nineteen"};
constexpr std::array<const char*, 10> kTens = {"", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};
constexpr std::array<std::pair<std::uint64_t, const char*>, 6> kLarge = {{{1'000'000'000'000'000'000u, "quintillion"},
                                                                          {1'000'000'000'000'000u, "quadrillion"},
                                                                          {1'000'000'000'000u, "trillion"},
                                                                          {1'000'000'000u, "billion"},
                                                                          {1'000'000u, "million"},
                                                                          {1'000u, "thousand"}}};

void AddBelowThousand(std::uint64_t number, std::vector<std::string>& words)
{
    if (number >= 100)
    {
        words.emplace_back(kSmall[number / 100]);
        words.emplace_back("hundred");
        number %= 100;
        if (number == 0)
            return;
    }
    if (number >= 20)
    {
        words.emplace_back(kTens[number / 10]);
        number %= 10;
        if (number == 0)
            return;
    }
    words.emplace_back(kSmall[number]);
}

std::string Ordinal(const std::string& word)
{
    constexpr std::array<std::pair<const char*, const char*>, 7> kOdd = {{{"one", "first"},
                                                                          {"two", "second"},
                                                                          {"three", "third"},
                                                                          {"five", "fifth"},
                                                                          {"eight", "eighth"},
                                                                          {"nine", "ninth"},
                                                                          {"twelve", "twelfth"}}};
    for (const auto& [cardinal, ordinal] : kOdd)
        if (word == cardinal)
            return ordinal;
    if (word.back() == 'y')
        return word.substr(0, word.size() - 1) + "ieth";
    return word + "th";
}
} // namespace

std::vector<std::string> CardinalWords(std::uint64_t number)
{
    std::vector<std::string> words;
    if (number == 0)
        return {kSmall[0]};
    for (const auto& [size, name] : kLarge)
    {
        if (number < size)
            continue;
        AddBelowThousand(number / size, words);
        words.emplace_back(name);
        number %= size;
    }
    if (number > 0)
        AddBelowThousand(number, words);
    return words;
}

std::vector<std::string> OrdinalWords(std::uint64_t number)
{
    std::vector<std::string> words = CardinalWords(number);
    words.back() = Ordinal(words.back());
    return words;
}

std::vector<std::string> YearWords(std::uint32_t year)
{
    const std::uint32_t high = year / 100, low = year % 100;
    if (high % 10 == 0 && low < 10)
        return CardinalWords(year);
    std::vector<std::string> words = CardinalWords(high);
    if (low == 0)
    {
        words.emplace_back("hundred");
        return words;
    }
    if (low < 10)
        words.emplace_back("oh");
    const std::vector<std::string> rest = CardinalWords(low);
    words.insert(words.end(), rest.begin(), rest.end());
    return words;
}

} // namespace GameEngine::Speech
