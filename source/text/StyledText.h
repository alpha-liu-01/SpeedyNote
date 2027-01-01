#pragma once

// ============================================================================
// StyledText - text with a look (beta1 4.1)
// ============================================================================
// Paragraphs made of pieces. It is what a text box stores as `styled` (see "Text with a
// look" in docs/FORMAT_V4.md) and what the editor hands back. In between it is a
// QTextDocument: fill() makes one, of() reads one again. What fill() wrote into the
// document's formats, and what is only derived from it (a heading is large and bold), are
// kept apart, so nothing derived is ever stored.
//
// Without a widget and usable on any thread.
// ============================================================================

#include <QColor>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QTextFormat>

#include <functional>
#include <optional>

class QTextBlock;
class QTextCursor;
class QTextDocument;

enum class TextAlignment { Left, Center, Right };

struct TextPiece {
    enum class Formula { No, Line, Own };

    QString text;            ///< U+2028 for a line break; LaTeX for a formula
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    QString font;            ///< Empty, 0 or invalid: that of the box
    qreal size = 0.0;
    QColor color;
    QColor background;
    QString link;
    Formula formula = Formula::No;
    QJsonObject other;       ///< Fields and values that this version doesn't know

    bool sameLook(const TextPiece& o) const;
    bool operator==(const TextPiece& o) const { return text == o.text && sameLook(o); }
};

struct TextParagraph {
    enum class List { No, Points, Numbers, Boxes };

    QList<TextPiece> pieces;
    int heading = 0;         ///< 1 to 6
    List list = List::No;
    bool done = false;       ///< Of a box to tick
    int start = 1;           ///< Of a list with numbers
    int indent = 0;
    std::optional<TextAlignment> align;
    QJsonObject other;

    bool operator==(const TextParagraph& o) const;
};

/// What all text of a box looks like unless a piece says something else.
struct TextBase {
    QString font;
    qreal size = 16.0;
    QColor color;
    TextAlignment align = TextAlignment::Left;
    /// How far the lines of the paper are apart that the text stands on. 0: it has its own.
    qreal lines = 0.0;
};

class StyledText {
public:
    static constexpr int kDeepest = 8;

    StyledText() = default;
    explicit StyledText(QList<TextParagraph> paragraphs, QJsonObject other = {});

    /// A box without `styled`; an empty one has a paragraph.
    bool isNull() const { return m_paragraphs.isEmpty(); }
    bool isEmpty() const;    ///< Nothing but white space
    const QList<TextParagraph>& paragraphs() const { return m_paragraphs; }
    size_t hash() const { return m_hash; }
    bool operator==(const StyledText& o) const;
    bool operator!=(const StyledText& o) const { return !(*this == o); }

    // ----- As stored -----
    /// @p text: the box's other field, which this was made with.
    QJsonObject toJson(const QString& text) const;
    /// Null if it is broken, or isn't about @p text.
    static StyledText fromJson(const QJsonObject& json, const QString& text);
    /// The same content for `text`.
    QString toMarkdown() const;
    /// Lines of words; formulas as LaTeX. For other apps.
    QString toPlain() const;
    static StyledText fromPlain(const QString& text);
    /// For notes, which are only Markdown: formulas between dollars, as toMarkdown() writes them.
    /// Each becomes one letter, so that the rest can be read. withFormulas() puts them back.
    static QString withoutFormulas(const QString& markdown, QStringList& formulas);
    StyledText withFormulas(const QStringList& formulas) const;
    /// What `$$` stands around has a line of its own, as in LaTeX: a paragraph, or in a list or a
    /// heading a line of it.
    StyledText withOwnLines() const;
    /// With @p change done to each piece. Null stays null.
    StyledText changed(const std::function<void(TextPiece&)>& change) const;
    /// With other colours, for paper that is lighter.
    StyledText recolored(QColor (*text)(const QColor&), QColor (*background)(const QColor&)) const;

    // ----- As a document -----
    /// Everything about the document that the look and the line breaks depend on.
    static void prepare(QTextDocument& document, const TextBase& base);
    void fill(QTextDocument& document, const TextBase& base) const;
    /// After the text got another width: formulas that were too wide for it, or are now.
    static void refit(QTextDocument& document);
    /// Where the document is in a box whose upper edge is on a line of the paper, and how high
    /// that box is.
    struct OnLines {
        qreal top = 0.0, height = 0.0;
    };
    /// Each line of the text on one of the paper, `base.lines` apart. What is higher than that
    /// gets several, and a large heading one more above it. After every change of the text or its width.
    static OnLines putOnLines(QTextDocument& document, const TextBase& base);
    /// A formula with a paragraph of its own is in the middle, unless that says something else.
    /// Follows from the text, so it isn't stored. After every change. @return true if it changed something.
    static bool centerFormulas(QTextDocument& document, const TextBase& base);
    /// Such a paragraph, also while its formula is written
    static bool hasOnlyFormula(const QTextBlock& block);
    /// How it is aligned if it doesn't say so itself
    static TextAlignment usualAlign(const QTextBlock& block, const TextBase& base);
    /// Qt leaves out of its reckoning that some fonts want more room between lines. After every layout.
    static void straighten(const QTextDocument& document);
    /// For text on lines that far apart: 20 for 32
    static qreal sizeForLines(qreal lines);
    /// At the cursor, instead of what is selected. A single paragraph joins the one it is put in.
    void insert(QTextCursor& cursor, const TextBase& base) const;
    /// @p from, @p to: only this part.
    static StyledText of(const QTextDocument& document, int from = 0, int to = -1);
    /// From a document that something else made: Markdown or HTML of another app. Without
    /// @p anything it is null if there is something that would be lost, like a table.
    /// Fonts, sizes and colours are left out.
    static StyledText ofForeign(const QTextDocument& document, bool anything);

    // ----- Formats of such a document -----
    static QTextCharFormat charFormat(const TextPiece& look, int heading, const TextBase& base);
    /// The look only, without text.
    static TextPiece look(const QTextCharFormat& format);
    /// What letters or a formula that have @p format should have in such a paragraph.
    static QTextCharFormat dressed(const QTextCharFormat& format, int heading, const TextBase& base);
    /// The same with another look.
    static QTextCharFormat dressed(const QTextCharFormat& format, const TextPiece& look, int heading, const TextBase& base);

    // A formula is one letter of the document, which is drawn by a handler of its own. While
    // it is written, or if it can't be read, it is the text it is typed as: `$\frac{1}{2}$`.
    static bool isFormula(const QTextCharFormat& format);
    /// A number that all letters of such a text have, or 0.
    static int openFormula(const QTextCharFormat& format);
    /// Text and kind of the one with @p format; of a text only the kind.
    static TextPiece formulaOf(const QTextCharFormat& format);
    static QString dollars(TextPiece::Formula kind);
    static void insertPiece(QTextCursor& cursor, const TextPiece& piece, int heading, const TextBase& base);
    /// As text. Returns its number.
    static int insertOpen(QTextCursor& cursor, const TextPiece& formula, int heading, const TextBase& base, bool broken = false);
    /// Letter by letter like the document, but with LaTeX behind each formula: for searching
    static QString words(const QTextDocument& document);
    static int heading(const QTextBlock& block);
    /// Everything except the place in a list, which belongs to the document.
    static QTextBlockFormat blockFormat(const TextParagraph& paragraph, const TextBase& base);
    static TextParagraph paragraph(const QTextBlock& block);   ///< Without pieces
    /// Puts the block into the list that @p paragraph wants, or takes it out.
    static void setList(const QTextBlock& block, const TextParagraph& paragraph);
    /// After blocks were added, removed or moved: which of them count on from which.
    static void joinLists(QTextDocument& document);

    /// Text of links: must be readable on the paper that the text is readable on.
    static QColor linkColor(const QColor& text);

private:
    QList<TextParagraph> m_paragraphs;
    QJsonObject m_other;
    size_t m_hash = 0;
};
