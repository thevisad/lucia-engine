#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace GameEngine::Speech
{

/// A number in words, as they are said: "one hundred twenty three".
std::vector<std::string> CardinalWords(std::uint64_t number);
/// "one hundred twenty third".
std::vector<std::string> OrdinalWords(std::uint64_t number);
/// A year of four digits: "nineteen ninety nine", "two thousand five", "twenty ten", "nineteen oh five".
std::vector<std::string> YearWords(std::uint32_t year);

} // namespace GameEngine::Speech
