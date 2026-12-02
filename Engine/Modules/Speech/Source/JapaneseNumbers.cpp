#include "JapaneseNumbers.h"

#include <array>

namespace GameEngine::Speech
{

namespace
{
constexpr std::array<std::string_view, 10> kDigits = {"ゼロ", "いち", "に", "さん", "よん", "ご", "ろく", "なな", "はち", "きゅう"};
constexpr std::string_view kTen = "じゅう";
constexpr std::string_view kHundred = "ひゃく";
constexpr std::string_view kThousand = "せん";
constexpr std::string_view kTenThousand = "まん";
constexpr std::string_view kHundredMillion = "おく";

std::string Digit(char digit)
{
    return std::string(kDigits[static_cast<std::size_t>(digit - '0')]);
}

// The functions of num2kana, by how many digits there are.
std::string Two(std::string_view number)
{
    if (number[0] == '0')
        return Digit(number[1]);
    if (number == "10")
        return std::string(kTen);
    if (number[0] == '1')
        return std::string(kTen) + Digit(number[1]);
    if (number[1] == '0')
        return Digit(number[0]) + std::string(kTen);
    return Digit(number[0]) + std::string(kTen) + Digit(number[1]);
}

std::string Three(std::string_view number)
{
    std::string said;
    switch (number[0])
    {
    case '1': said = kHundred; break;
    case '3': said = "さんびゃく"; break;
    case '6': said = "ろっぴゃく"; break;
    case '8': said = "はっぴゃく"; break;
    default: said = Digit(number[0]) + std::string(kHundred); break;
    }
    if (number.substr(1) == "00")
        return said;
    return said + (number[1] == '0' ? Digit(number[2]) : Two(number.substr(1)));
}

std::string Four(std::string_view number, bool alone)
{
    if (number == "0000")
        return {};
    while (number[0] == '0')
        number.remove_prefix(1);
    if (number.size() == 1)
        return Digit(number[0]);
    if (number.size() == 2)
        return Two(number);
    if (number.size() == 3)
        return Three(number);
    std::string said;
    switch (number[0])
    {
    case '1': said = alone ? kThousand : "いっせん"; break;
    case '3': said = "さんぜん"; break;
    case '8': said = "はっせん"; break;
    default: said = Digit(number[0]) + std::string(kThousand); break;
    }
    if (number.substr(1) == "000")
        return said;
    return said + (number[1] == '0' ? Two(number.substr(2)) : Three(number.substr(1)));
}

std::string Longer(std::string_view number)
{
    const std::string_view head = number.substr(0, number.size() - 4);
    std::string said;
    switch (head.size())
    {
    case 1: said = Digit(head[0]) + std::string(kTenThousand); break;
    case 2: said = Two(head) + std::string(kTenThousand); break;
    case 3: said = Three(head) + std::string(kTenThousand); break;
    case 4: said = Four(head, false) + std::string(kTenThousand); break;
    default:
        said = Digit(head[0]) + std::string(kHundredMillion) + Four(head.substr(1, 4), false);
        if (head.substr(1, 4) != "0000")
            said += kTenThousand;
        break;
    }
    return said + Four(number.substr(number.size() - 4), false);
}
} // namespace

std::string JapaneseNumberKana(std::string_view digits)
{
    while (digits.size() > 1 && digits[0] == '0')
        digits.remove_prefix(1);
    if (digits.empty())
        return {};
    if (digits.size() > 9)
    {
        std::string said;
        for (const char digit : digits)
            said += Digit(digit);
        return said;
    }
    switch (digits.size())
    {
    case 1: return Digit(digits[0]);
    case 2: return Two(digits);
    case 3: return Three(digits);
    case 4: return Four(digits, true);
    default: return Longer(digits);
    }
}

} // namespace GameEngine::Speech
