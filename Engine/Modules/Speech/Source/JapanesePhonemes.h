#pragma once

#include "JapaneseTokenizer.h"

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace GameEngine::Speech
{

/// Japanese text to the phonemes Kokoro's Japanese voices were trained on. The rules are those of misaki's Japanese
/// (github.com/hexgrad/misaki, Apache-2.0, ja.py and cutlet.py, after cutlet by Paul O'Leary McCann, MIT): the text is cut
/// into words with UniDic, each word is read from its pronunciation, and the words misaki knows are kept together.
class JapanesePhonemes
{
  public:
    /// Reads the language's files: the dictionary (sys.dic, unk.dic, char.bin, matrix.bin) and misaki's words (words.txt).
    bool Load(const std::vector<std::string>& files, std::string& error);

    /// The phonemes of a text.
    std::u32string Read(std::string_view text) const;

  private:
    struct Word
    {
        std::string surface;
        std::u32string kana;
        int category = 0;
    };

    std::string Normalized(std::string_view text) const;
    std::vector<Word> Words(const std::string& text) const;
    std::u32string Said(const Word& word) const;

    JapaneseTokenizer m_Tokenizer;
    std::string m_WordList;
    std::unordered_set<std::string_view> m_Known;
    int m_Hiragana = -1;
    int m_Katakana = -1;
    int m_Symbol = -1;
};

} // namespace GameEngine::Speech
