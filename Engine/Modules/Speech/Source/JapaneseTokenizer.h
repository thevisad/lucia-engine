#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace GameEngine::Speech
{

/// Japanese text cut into words as MeCab cuts it (taku910.github.io/mecab, BSD-3-Clause), with a dictionary in MeCab's
/// binary form: sys.dic (the words), unk.dic (how runs of characters no word covers are taken), char.bin (the
/// categories of the characters) and matrix.bin (what it costs for one word to follow another). The cut is the path of
/// least cost through every word the dictionary has at each place and the unknown runs, with MeCab's order for equal
/// costs, so that it is the cut misaki's Japanese reads.
class JapaneseTokenizer
{
  public:
    struct Morpheme
    {
        std::string_view surface;
        /// The dictionary's feature string; empty for a word the dictionary does not have.
        std::string_view feature;
        /// The category of the word's first character, as char.bin numbers them.
        std::uint32_t category = 0;
        bool known = true;
    };

    bool Load(const std::string& words, const std::string& unknown, const std::string& categories, const std::string& costs,
              std::string& error);
    /// The number char.bin gives a category, such as "KATAKANA"; -1 for a category it does not have.
    int Category(std::string_view name) const;
    std::vector<Morpheme> Cut(std::string_view text) const;

  private:
    // MeCab's Token and its Darts unit, as the files hold them.
    struct Token
    {
        std::uint16_t left;
        std::uint16_t right;
        std::uint16_t part;
        std::int16_t cost;
        std::uint32_t feature;
        std::uint32_t compound;
    };

    struct Unit
    {
        std::int32_t base;
        std::uint32_t check;
    };

    struct Dictionary
    {
        std::vector<Unit> units;
        std::vector<Token> tokens;
        std::string features;

        bool Read(const std::string& path, std::string& error);
        /// The tokens of each word the text starts with, shortest first: (first token, count, length in bytes).
        void Prefixes(std::string_view text, std::vector<std::uint32_t>& found) const;
        /// The tokens of a whole key, or none.
        std::pair<std::uint32_t, std::uint32_t> Exact(std::string_view key) const;
    };

    // char.bin's bit fields: type 18, default_type 8, length 4, group 1, invoke 1, from the low bit.
    struct CharacterInfo
    {
        std::uint32_t type = 0;
        std::uint32_t category = 0;
        std::uint32_t length = 0;
        bool group = false;
        bool invoke = false;
    };

    struct Node;

    CharacterInfo InfoAt(std::string_view text, std::size_t at, std::size_t& bytes) const;
    void Lookup(std::string_view text, std::size_t at, std::vector<Node>& nodes, std::vector<std::uint32_t>& found) const;

    Dictionary m_Words;
    Dictionary m_Unknown;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> m_UnknownTokens;
    std::vector<std::string> m_Categories;
    std::vector<std::uint32_t> m_Characters;
    std::vector<std::int16_t> m_Costs;
    std::uint32_t m_Left = 0;
};

} // namespace GameEngine::Speech
