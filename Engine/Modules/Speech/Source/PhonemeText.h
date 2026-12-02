#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace GameEngine::Speech
{

/// Text as Unicode code points, which phonemes are counted in.
std::u32string FromUtf8(std::string_view text);
std::string ToUtf8(std::u32string_view text);

bool IsLetter(char32_t c);
bool IsUpper(char32_t c);
bool IsLower(char32_t c);
bool IsDigit(char32_t c);
char32_t ToLower(char32_t c);
char32_t ToUpper(char32_t c);
std::u32string Lower(std::u32string_view text);
std::u32string Upper(std::u32string_view text);
/// The first letter large, the others small.
std::u32string Capitalized(std::u32string_view text);
bool IsDigits(std::u32string_view text);
/// White space as Unicode has it: the characters Python's str.isspace takes, which misaki's rules trim and join.
bool IsSpace(char32_t c);

/// A whole file's bytes.
bool ReadFile(const std::string& path, std::string& bytes);
/// The lines of a text that are not empty, without the carriage returns and spaces at their ends.
std::vector<std::string_view> TextLines(std::string_view text);
/// The path among `files` whose file name is `name`, or null.
const std::string* FileNamed(const std::vector<std::string>& files, std::string_view name);

} // namespace GameEngine::Speech
