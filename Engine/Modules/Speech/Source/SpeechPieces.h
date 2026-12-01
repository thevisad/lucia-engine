#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace GameEngine::Speech
{

/// A text cut into the pieces it is made in: sentence by sentence, and the first of a long sentence cut short at a mark or
/// before a joining word, so that its first sound is soon there.
std::vector<std::string> SpeechPieces(std::string_view text);

} // namespace GameEngine::Speech
