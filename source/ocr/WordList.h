#pragma once

// ============================================================================
// WordList - the words of a language, and how often they are written
// ============================================================================
// The network says for each column of a picture which signs may stand there. Of all that can be
// put together from that, find() gives what is a word. A list of 120,000 words takes 600 KB, and
// is used as it is in the file (tools/words/make.py says how it looks).
//
// Usable on any thread after it was made.
// ============================================================================

#include <QString>

#include <cstdint>
#include <memory>
#include <vector>

class WordList
{
public:
    /// None if it isn't such a file, or a broken one. The bytes needn't stay.
    static std::unique_ptr<WordList> make(const unsigned char* data, size_t size);

    /// What may stand in a column: a small letter, or 0 for nothing
    struct Letter {
        char16_t letter;
        float sure;
    };
    using Column = std::vector<Letter>;

    struct Found {
        QString word;       ///< In small letters
        double seen = 0;    ///< How well it fits the columns, natural logarithm
        double usual = 0;   ///< How often it is written, natural logarithm of its share
    };
    /// Words that the columns may say from first to last, in no order
    std::vector<Found> find(const std::vector<Column>& columns) const;
    /// How often a word is written, as in Found. 1 if it isn't in the list
    double usual(QStringView word) const;
    /// How well any word fits, as in Found
    static double seen(const std::vector<Column>& columns, QStringView word);

private:
    WordList() = default;
    /// The edge that leads from a node by a letter, or -1. Counts the words that come before it.
    int follow(uint32_t node, int letter, uint32_t& before) const;
    int numberOf(char16_t letter) const;
    bool count();

    std::vector<char16_t> m_letters;
    std::vector<uint32_t> m_edges;
    std::vector<uint32_t> m_words;   ///< How many words begin with each edge
    std::vector<uint8_t> m_rare;     ///< Of each word, in the order in which one meets them
};
