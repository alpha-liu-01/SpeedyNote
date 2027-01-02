#pragma once

// ============================================================================
// LineWords - what the letters of a line mean
// ============================================================================
// The network looks at shapes only, and takes "abtiehen" for "abziehen" when a z has a bar
// through it. Here the words of some languages help: of all that the columns may say, what is
// a word, and how usual is it? All words of a line are in the same language, whichever fits
// best. What isn't in any list, like a name, stays unless the network was in doubt. So does
// a line in a language that has no list.
//
// Words that ran together are parted, and those with a gap in them joined.
// The lists are for writing with Latin letters. In Chinese it is the pairs of signs that are
// usual or not. All are in resources/ocr/words (tools/words).
// Not for more than one thread at a time.
// ============================================================================

#include "SignPairs.h"
#include "WordList.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>
#include <vector>

class LineWords
{
public:
    /// A sign that may stand in a column, as its number in the network. 0 is nothing
    struct Choice {
        int sign;
        float sure;
    };
    struct Sign {
        QString text;
        int first = 0, last = 0;  ///< Columns
        double sure = 1;
    };
    /// A piece of a line
    struct Part {
        const std::vector<std::vector<Choice>>* columns;
        std::vector<Sign> signs;  ///< The likeliest of each column
    };
    struct Word {
        int part = 0, from = 0, to = 0;  ///< Which signs
        bool isNew = false;              ///< Something else than those: `signs` takes their place. May have a space in it
        std::vector<Sign> signs;
        QStringList others;              ///< What else it may be, the likeliest first
        bool isKnown = false;            ///< In the list. Or a Chinese sign among others
        double sure = 1;
    };

    /// The signs of the network, by their numbers. Loads the lists
    explicit LineWords(const QStringList& signs);
    /// From left to right. Of Chinese, each sign is a word
    std::vector<Word> of(const std::vector<Part>& line) const;

private:
    struct Piece;
    std::vector<Word> latin(const std::vector<Part>& line) const;
    void addChinese(const std::vector<Part>& line, std::vector<Word>& words) const;
    struct Guess {
        double score = -1e18;
        QString text;
        bool isKnown = false;
    };
    WordList::Column column(const std::vector<Choice>& choices) const;
    double space(const std::vector<Choice>& choices) const;
    static std::vector<Guess> guesses(const WordList& list, const std::vector<WordList::Column>& columns, const QString& own, double seen);
    std::vector<Sign> signsOf(const QString& text, const std::vector<std::vector<Choice>>& columns, int begin, int end, bool isLarge) const;

    std::vector<char16_t> m_small;  ///< Of each sign, as a small letter. 0: it isn't a letter
    std::vector<bool> m_isLarge;
    int m_space = -1;
    std::vector<char16_t> m_chinese; ///< Of each sign, if it is one
    std::vector<std::unique_ptr<WordList>> m_lists;
    std::unique_ptr<SignPairs> m_pairs;
};
