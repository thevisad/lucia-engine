#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace GameEngine::Speech
{

/// English text to the phonemes Kokoro's voices were trained on. The rules and the lexicons' form are those of misaki
/// (github.com/hexgrad/misaki, Apache-2.0, en.py), without its part-of-speech tagger: a word said differently as a noun
/// and as a verb is told by the words beside it. A word no lexicon has is said from its letters.
class EnglishPhonemes
{
  public:
    /// Adds a lexicon file: a JSON object of words to phonemes, or to phonemes by part of speech. An earlier one wins;
    /// `sure` is for the lexicons whose entries may be capitals read as words.
    bool AddLexicon(const std::string& path, bool sure, std::string& error);

    /// The phonemes of a text.
    std::u32string Read(std::string_view text) const;

  private:
    enum class Tag
    {
        Unknown,
        Noun,
        Verb,
        Adjective,
        Adverb,
        Past,
        Participle,
        Determiner,
    };

    struct Entry
    {
        std::u32string sound;
        // By part of speech, as the lexicon names them; "None" is for the end of a phrase.
        std::vector<std::pair<std::string, std::optional<std::u32string>>> byTag;
    };

    struct Lexicon
    {
        std::unordered_map<std::u32string, Entry> words;
        bool sure = false;
    };

    // What comes after a word, as the words are read from the end.
    struct Context
    {
        std::optional<bool> vowel;
        bool to = false;
    };

    // A piece of text: a word, part of one, or a mark.
    struct Piece
    {
        std::u32string text;
        bool space = false;
        bool head = true;
        bool apart = false; // said with a pause of a space before it
        bool done = false;
        std::u32string sound;
        char32_t currency = 0;
        Tag tag = Tag::Unknown;
    };

    struct Said
    {
        std::u32string sound;
        bool known = false;
    };

    static std::vector<Piece> Split(std::u32string_view text);
    static void SplitWord(std::u32string_view word, bool space, std::vector<Piece>& pieces);
    static void TagPieces(std::vector<Piece>& pieces);
    static Context After(const Context& context, const std::u32string& sound, const std::u32string& text);

    const Entry* FindIn(const Lexicon& lexicon, const std::u32string& word) const;
    const Entry* Sure(const std::u32string& word) const;
    const Entry* Unsure(const std::u32string& word) const;
    bool IsKnown(const std::u32string& word) const;
    Said Spell(std::u32string_view word) const;
    Said Special(const std::u32string& word, Tag tag, const Context& context) const;
    Said Lookup(std::u32string word, Tag tag, std::optional<double> stress, const Context* context) const;
    Said Plural(const std::u32string& word, Tag tag, std::optional<double> stress, const Context* context) const;
    Said Pasted(const std::u32string& word, Tag tag, std::optional<double> stress, const Context* context) const;
    Said Going(const std::u32string& word, Tag tag, std::optional<double> stress, const Context* context) const;
    Said Word(std::u32string word, Tag tag, std::optional<double> stress, const Context& context) const;
    Said NumberSound(std::u32string word, char32_t currency, bool head) const;
    Said Piecewise(const std::u32string& text, Tag tag, char32_t currency, bool head, const Context& context) const;
    void Resolve(std::vector<Piece>& group) const;
    std::u32string Words(const std::vector<std::string>& words) const;

    std::vector<Lexicon> m_Lexicons;
};

} // namespace GameEngine::Speech
