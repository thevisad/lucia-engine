#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace GameEngine::Speech
{

/// Chinese text cut into words as jieba cuts it in its default mode (github.com/fxsjy/jieba, MIT): the most likely path
/// through the words of its dictionary, and its hidden Markov model for a run of characters no word of more than one
/// character covers.
class ChineseWords
{
  public:
    /// Reads jieba's dictionary (a word, its count and its part of speech on each line) and its model of words it does
    /// not know ("start", "trans" and "emit" lines of log probabilities, for the states B, M, E and S).
    bool Load(const std::string& dictionary, const std::string& model, std::string& error);

    /// The words of a run of Han characters (U+4E00 to U+9FFF), as jieba.lcut gives them.
    std::vector<std::u32string> Cut(std::u32string_view text) const;

  private:
    struct Entry
    {
        std::string_view word;
        std::uint64_t count = 0;
    };

    static constexpr std::size_t kStates = 4;

    /// A word's count; 0 for a word the dictionary does not have.
    std::uint64_t Count(std::string_view word) const;
    /// Whether the dictionary has a word that starts with this.
    bool Starts(std::string_view word) const;
    void CutBlock(std::u32string_view text, std::vector<std::u32string>& words) const;
    void CutUnknown(std::u32string_view text, std::vector<std::u32string>& words) const;
    double Emitted(std::size_t state, char32_t c) const;

    std::string m_Dictionary;
    std::vector<Entry> m_Entries;
    double m_LogTotal = 0.0;
    std::array<double, kStates> m_Start{};
    std::array<std::array<double, kStates>, kStates> m_Transition{};
    std::array<std::unordered_map<char32_t, double>, kStates> m_Emission;
};

} // namespace GameEngine::Speech
