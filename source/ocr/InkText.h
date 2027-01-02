#pragma once

// ============================================================================
// InkText - what the handwriting of a page or tile says
// ============================================================================
// It belongs to the ink, not to an object: lines of writing, each with its strokes,
// its words, and where those are along the line. Lines may be slanted.
//
// It is made by InkReader and can be made again at any time, so it is only kept beside
// the page, in its .ocr.json (docs/FORMAT_V4.md). What a person typed is in the strokes
// (Says) and only shows here.
// ============================================================================

#include <QByteArray>
#include <QJsonObject>
#include <QMetaType>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <utility>

class Page;

/// A word, or a single character of Chinese and Japanese
struct InkWord {
    QString text;
    double from = 0, to = 0;  ///< Along the line, from its beginning
    QVector<double> cuts;     ///< Where its characters begin, and the end of the last. Empty: not known
    double sure = 1;          ///< 0 to 1
    QStringList others;       ///< What else it may be, the likeliest first
    bool typed = false;       ///< By a person

    bool operator==(const InkWord& o) const
    {
        return text == o.text && from == o.from && to == o.to && cuts == o.cuts && sure == o.sure && others == o.others && typed == o.typed;
    }
};

/// What the large model said about a piece of a line (ThoroughReader). It takes long, so it is kept,
/// and holds as long as the ink is the same
struct InkThorough {
    QString ink;              ///< Which strokes, see InkReader
    QString text;             ///< With formulas as $…$. Empty: it had nothing better to say
    QByteArray sure;          ///< Of each character, '0' to '9'

    bool operator==(const InkThorough& o) const { return ink == o.ink && text == o.text && sure == o.sure; }
};

struct InkLine {
    QPointF at;                     ///< Its beginning, in the middle of its height
    double slope = 0;               ///< Down for each step to the right
    double top = 0, bottom = 0;     ///< From the middle, across the line; top is negative
    bool math = false;              ///< It looks like a formula
    QVector<InkWord> words;         ///< Along the line
    QVector<QString> strokes;       ///< Ids, of those in the same page or tile
    QVector<QString> beside;        ///< Of those in other tiles
    QVector<InkThorough> thorough;  ///< Of its pieces. The words have it already

    /// What it says, with spaces between words where there are any
    QString text() const;
    /// Where each word begins in text()
    QVector<int> starts() const;
    /// From here to there along the line
    QPolygonF band(double from, double to) const;
    QRectF box(double from, double to) const { return band(from, to).boundingRect(); }
    QRectF box() const { return words.isEmpty() ? QRectF() : box(words.first().from, words.last().to); }
    /// Where a point is: along the line, and how far beside its middle (down is more)
    QPointF place(const QPointF& point) const;
    /// Where a character of text() begins and ends along the line. That of a space is the gap
    std::pair<double, double> reach(int character) const;
    void translate(const QPointF& by) { at += by; }

    bool operator==(const InkLine& o) const
    {
        return at == o.at && slope == o.slope && top == o.top && bottom == o.bottom && math == o.math && words == o.words && strokes == o.strokes && beside == o.beside && thorough == o.thorough;
    }
};

struct InkText {
    using Tile = std::pair<int, int>;

    QVector<InkLine> lines;
    /// What has read it: a number that grows with what it can do, a name, and the further scripts
    /// that it knew. Empty: nothing
    QString engine;
    QString ink;            ///< Of which strokes this is the text, see inkOf(). Empty: not of all
    QVector<Tile> with;     ///< On a canvas: tiles with more of the same writing
    bool isWide = false;    ///< It goes on for so long that it was cut, see InkReader

    /// What this version has. Whatever was read by less is read again when it is seen.
    static constexpr int kGeneration = 3;  // 2: LineOcrEngine, 3: with LineWords
    int generation() const { return engine.section(QLatin1Char(' '), 0, 0).toInt(); }
    /// The same for the same strokes that are shown, in this order, with what was typed for them
    static QString inkOf(const Page& page);
    /// Nobody has read this yet, or the strokes are others now, or there is something better.
    /// @p also: further scripts that are to be read (ReaderFiles)
    bool isOutdated(const Page& page, const QStringList& also = {}) const { return isOutdated(inkOf(page), also); }
    bool isOutdated(const QString& inkNow, const QStringList& also) const;
    bool isEmpty() const { return lines.isEmpty() && with.isEmpty() && engine.isEmpty(); }
    /// Lines of which all strokes are still on @p page. All, if nothing was erased.
    QVector<InkLine> linesOn(const Page& page) const;

    /// In the order somebody reads them: down one column, then the next
    static void sort(QVector<InkLine>& lines);

    QByteArray toData() const;
    /// Of version 1 as well
    static InkText fromJson(const QJsonObject& json);

    bool operator==(const InkText& o) const
    {
        return lines == o.lines && engine == o.engine && ink == o.ink && with == o.with && isWide == o.isWide;
    }
    bool operator!=(const InkText& o) const { return !(*this == o); }

    /// Whether there is a space between two words that follow each other
    static bool isApart(const QString& before, const QString& after);
};

Q_DECLARE_METATYPE(InkText)
