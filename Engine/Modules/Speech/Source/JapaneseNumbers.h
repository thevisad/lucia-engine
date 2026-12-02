#pragma once

#include <string>
#include <string_view>

namespace GameEngine::Speech
{

/// A number of ASCII digits in hiragana, as misaki's num2kana says it (from Convert-Numbers-to-Japanese, MIT): "123" is
/// ひゃくにじゅうさん. Up to nine digits; a longer one is said digit by digit.
std::string JapaneseNumberKana(std::string_view digits);

} // namespace GameEngine::Speech
