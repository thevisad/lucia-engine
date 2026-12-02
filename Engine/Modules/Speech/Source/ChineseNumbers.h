#pragma once

#include <string>
#include <string_view>

namespace GameEngine::Speech
{

/// A Chinese text with its Arabic numbers in Chinese numerals, as cn2an's transform(text, "an2cn") writes them (cn2an by
/// Ailln, MIT): ranges before a measure word, dates, fractions, percentages, degrees Celsius, then every other number.
/// "2023年12月25日" is 二零二三年十二月二十五日, "50%" 百分之五十, "12.5" 十二点五.
std::u32string ChineseNumerals(std::u32string_view text);

} // namespace GameEngine::Speech
