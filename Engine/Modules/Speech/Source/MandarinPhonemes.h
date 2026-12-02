#pragma once

#include "ChineseWords.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace GameEngine::Speech
{

/// Mandarin text to the phonemes Kokoro's Mandarin voices were trained on (Kokoro v1.0). The rules are those of misaki's
/// Chinese for that model (github.com/hexgrad/misaki, Apache-2.0, zh.py): numbers in Chinese numerals as cn2an writes
/// them, words as jieba cuts them, each word's syllables as pypinyin reads them (MIT) and each syllable in phonemes with
/// its tone as an arrow. Simplified and Traditional characters are both read; text in other scripts is kept as it is.
class MandarinPhonemes
{
  public:
    /// Reads the language's files: jieba's words.txt and hmm.txt, the readings phrases.txt and characters.txt, and the
    /// phonemes of each reading, syllables.txt.
    bool Load(const std::vector<std::string>& files, std::string& error);

    /// The phonemes of a text.
    std::u32string Read(std::string_view text) const;

  private:
    static constexpr std::uint16_t kUnsaid = 0xFFFF;

    std::u32string Word(std::u32string_view word) const;
    bool IsPhrase(std::u32string_view text) const;
    bool StartsPhrase(std::u32string_view text) const;

    ChineseWords m_Words;
    std::vector<std::pair<std::u32string, std::vector<std::uint16_t>>> m_Phrases;
    std::unordered_map<char32_t, std::uint16_t> m_Characters;
    std::vector<std::u32string> m_Syllables;
};

} // namespace GameEngine::Speech
