#pragma once

#include <string>
#include <string_view>

namespace GameEngine::Speech
{

/// How an English word that no lexicon has is most likely said, from its letters: for names and made-up words.
std::u32string LetterSounds(std::u32string_view word);

} // namespace GameEngine::Speech
