// ============================================================================
// StyledText - Implementation
// ============================================================================

#include "StyledText.h"
#include "Formula.h"
#include "HandFonts.h"

#include <QAbstractTextDocumentLayout>
#include <QCryptographicHash>
#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QJsonArray>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextLayout>
#include <QTextList>
#include <QTextObjectInterface>
#include <QTextOption>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

namespace {

// What a piece says itself. The document's own properties for these also have what is
// only derived: a heading is bold, a link is underlined and blue.
enum Property {
    kBold = QTextFormat::UserProperty + 0x5301,
    kUnderline,
    kSize,
    kColor,
    kOther,
    kLatex,          ///< Of a formula ...
    kFormula,        ///< ... which kind, also while it is text
    kFormulaSize,    ///< ... for letters of how many pixels
    kFontOfBox,      ///< ... and that its font is only that of the box
    kOpen,           ///< Number of a formula that is text
    kHeading = QTextFormat::HeadingLevel,
    kOwnAlign = QTextFormat::UserProperty + 0x5321,
    kOtherOfParagraph,
};

constexpr int kFormulaObject = QTextFormat::UserObject + 0x53;

constexpr QChar kLineBreak = QChar::LineSeparator;

constexpr const char* kListNames[] = {"", "points", "numbers", "boxes"};
constexpr const char* kAlignNames[] = {"left", "center", "right"};

qreal headingRatio(int level)
{
    static constexpr qreal ratios[] = {1.6, 1.5, 1.4, 1.3, 1.2, 1.1};
    return level >= 1 && level <= 6 ? ratios[level - 1] : 1.0;
}

Qt::Alignment qtAlignment(TextAlignment align)
{
    return align == TextAlignment::Center  ? Qt::AlignHCenter
           : align == TextAlignment::Right ? Qt::AlignRight
                                           : Qt::AlignLeft;
}

QString hashOf(const QString& text)
{
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
}

/// Takes the value if it is one this version knows, or leaves it to @p other.
template <typename Take>
void read(QJsonObject& other, const char* name, Take take)
{
    const auto it = other.find(QLatin1String(name));
    if (it != other.end() && take(it.value())) {
        other.erase(it);
    }
}

void readFlag(QJsonObject& other, const char* name, bool& flag)
{
    read(other, name, [&](const QJsonValue& v) { flag = v.toBool(); return v.isBool(); });
}

void readText(QJsonObject& other, const char* name, QString& text)
{
    read(other, name, [&](const QJsonValue& v) { text = v.toString(); return v.isString(); });
}

void readColor(QJsonObject& other, const char* name, QColor& color)
{
    read(other, name, [&](const QJsonValue& v) {
        const QColor c(v.toString());
        if (c.isValid()) {
            color = c;
        }
        return c.isValid();
    });
}

TextPiece pieceFrom(QJsonObject json)
{
    TextPiece p;
    readText(json, "text", p.text);
    p.text.replace(QLatin1Char('\n'), kLineBreak).remove(QLatin1Char('\r')).remove(QChar::ObjectReplacementCharacter)
        .remove(QChar::ParagraphSeparator).remove(QChar::Null);
    readFlag(json, "bold", p.bold);
    readFlag(json, "italic", p.italic);
    readFlag(json, "underline", p.underline);
    readFlag(json, "strike", p.strike);
    readText(json, "font", p.font);
    read(json, "size", [&](const QJsonValue& v) {
        const double size = v.toDouble();
        if (size >= 1.0 && size <= 1000.0) {
            p.size = size;
        }
        return p.size > 0.0;
    });
    readColor(json, "color", p.color);
    readColor(json, "background", p.background);
    readText(json, "link", p.link);
    read(json, "formula", [&](const QJsonValue& v) {
        p.formula = v == QLatin1String("line")  ? TextPiece::Formula::Line
                    : v == QLatin1String("own") ? TextPiece::Formula::Own
                                                : TextPiece::Formula::No;
        return p.formula != TextPiece::Formula::No;
    });
    p.other = json;
    return p;
}

QJsonObject jsonOf(const TextPiece& p)
{
    QJsonObject json = p.other;
    json[QStringLiteral("text")] = p.text;
    const auto flag = [&](const char* name, bool on) {
        if (on) {
            json[QLatin1String(name)] = true;
        }
    };
    flag("bold", p.bold);
    flag("italic", p.italic);
    flag("underline", p.underline);
    flag("strike", p.strike);
    if (!p.font.isEmpty()) {
        json[QStringLiteral("font")] = p.font;
    }
    if (p.size > 0.0) {
        json[QStringLiteral("size")] = p.size;
    }
    if (p.color.isValid()) {
        json[QStringLiteral("color")] = p.color.name(QColor::HexArgb);
    }
    if (p.background.isValid()) {
        json[QStringLiteral("background")] = p.background.name(QColor::HexArgb);
    }
    if (!p.link.isEmpty()) {
        json[QStringLiteral("link")] = p.link;
    }
    if (p.formula != TextPiece::Formula::No) {
        json[QStringLiteral("formula")] =
            p.formula == TextPiece::Formula::Line ? QStringLiteral("line") : QStringLiteral("own");
    }
    return json;
}

template <typename Names>
int indexOf(const Names& names, const QJsonValue& value)
{
    const QString name = value.toString();
    for (int i = 0; i < int(std::size(names)); ++i) {
        if (!name.isEmpty() && name == QLatin1String(names[i])) {
            return i;
        }
    }
    return -1;
}

TextParagraph paragraphFrom(QJsonObject json)
{
    TextParagraph p;
    const QJsonArray pieces = json.take(QStringLiteral("pieces")).toArray();
    for (const auto& piece : pieces) {
        TextPiece made = pieceFrom(piece.toObject());
        if (!made.text.isEmpty()) {
            p.pieces.append(made);
        }
    }
    const auto number = [&](const char* name, int from, int to, int& value) {
        read(json, name, [&](const QJsonValue& v) {
            const int n = v.toInt(from - 1);
            if (n >= from && n <= to) {
                value = n;
            }
            return n >= from && n <= to;
        });
    };
    number("heading", 1, 6, p.heading);
    number("indent", 0, StyledText::kDeepest, p.indent);
    number("start", 0, 1000000, p.start);
    readFlag(json, "done", p.done);
    read(json, "list", [&](const QJsonValue& v) {
        const int i = indexOf(kListNames, v);
        p.list = TextParagraph::List(qMax(0, i));
        return i > 0;
    });
    read(json, "align", [&](const QJsonValue& v) {
        const int i = indexOf(kAlignNames, v);
        if (i >= 0) {
            p.align = TextAlignment(i);
        }
        return i >= 0;
    });
    p.other = json;
    return p;
}

QJsonObject jsonOf(const TextParagraph& p)
{
    QJsonObject json = p.other;
    if (!p.pieces.isEmpty()) {
        QJsonArray pieces;
        for (const TextPiece& piece : p.pieces) {
            pieces.append(jsonOf(piece));
        }
        json[QStringLiteral("pieces")] = pieces;
    }
    if (p.heading > 0) {
        json[QStringLiteral("heading")] = p.heading;
    }
    if (p.list != TextParagraph::List::No) {
        json[QStringLiteral("list")] = QLatin1String(kListNames[int(p.list)]);
    }
    if (p.done) {
        json[QStringLiteral("done")] = true;
    }
    if (p.start != 1) {
        json[QStringLiteral("start")] = p.start;
    }
    if (p.indent > 0) {
        json[QStringLiteral("indent")] = p.indent;
    }
    if (p.align) {
        json[QStringLiteral("align")] = QLatin1String(kAlignNames[int(*p.align)]);
    }
    return json;
}

// ----- Markdown -----

QString escaped(const QString& text)
{
    QString out;
    out.reserve(text.size() + 8);
    static const QRegularExpression entity(QStringLiteral("&#?[A-Za-z0-9]+;"));
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (QStringView(u"\\`*_[]<~$|").contains(c)
            || (c == QLatin1Char('&') && entity.match(text, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption).hasMatch())) {
            out += QLatin1Char('\\');
        }
        out += c;
    }
    return out;
}

/// What would make a line something else than words.
QString escapedStart(const QString& line)
{
    static const QRegularExpression start(QStringLiteral("^(\\s*)(#|>|-|\\+|=|(\\d+)([.)]))"));
    const QRegularExpressionMatch m = start.match(line);
    if (!m.hasMatch()) {
        return line;
    }
    QString out = line;
    return out.insert(m.capturedStart(4) >= 0 ? m.capturedStart(4) : m.capturedStart(2), QLatin1Char('\\'));
}

/// @p words as a link, if @p p is one
QString linked(const QString& words, const TextPiece& p)
{
    if (p.link.isEmpty()) {
        return words;
    }
    QString link = p.link;
    link.replace(QLatin1Char(' '), QLatin1String("%20")).replace(QLatin1Char('('), QLatin1String("%28"))
        .replace(QLatin1Char(')'), QLatin1String("%29"));
    return QLatin1Char('[') + words + QLatin1String("](") + link + QLatin1Char(')');
}

bool isMark(QChar c) { return c.isPunct() || c.isSymbol(); }

/// @p before and @p after: the signs next to it, or a space
QString markdownOf(const TextPiece& p, QChar before, QChar after)
{
    if (p.formula != TextPiece::Formula::No) {
        const QString around = StyledText::dollars(p.formula);
        return linked(around + p.text + around, p);
    }
    // Marks only count next to a letter
    qsizetype from = 0, to = p.text.size();
    while (from < to && p.text[from].isSpace()) {
        ++from;
    }
    while (to > from && p.text[to - 1].isSpace()) {
        --to;
    }
    // "**So:**it" and "it**(so)**" stay stars: between a full stop and a letter they don't count
    if (p.link.isEmpty() && (p.strike || p.bold || p.italic)) {
        const auto isLetter = [](QChar c) { return !c.isSpace() && !isMark(c); };
        if (from == 0 && isLetter(before)) {
            while (from < to && isMark(p.text[from])) {
                ++from;
            }
        }
        if (to == p.text.size() && isLetter(after)) {
            while (to > from && isMark(p.text[to - 1])) {
                --to;
            }
        }
    }
    if (from == to) {
        return escaped(p.text);
    }
    QString marks;
    if (p.strike) {
        marks += QLatin1String("~~");
    }
    if (p.bold) {
        marks += QLatin1String("**");
    }
    if (p.italic) {
        marks += QLatin1Char('*');
    }
    QString back = marks;
    std::reverse(back.begin(), back.end());
    return escaped(p.text.left(from)) + linked(marks + escaped(p.text.mid(from, to - from)) + back, p) + escaped(p.text.mid(to));
}

/// Pieces of the same look become one.
void append(QList<TextPiece>& pieces, const TextPiece& piece)
{
    if (piece.text.isEmpty()) {
        return;
    }
    if (!pieces.isEmpty() && piece.formula == TextPiece::Formula::No && pieces.last().sameLook(piece)) {
        pieces.last().text += piece.text;
    } else {
        pieces.append(piece);
    }
}

// ----- Formulas in a line -----

/// Draws them. One for each document, as documents belong to threads.
class FormulasInText final : public QObject, public QTextObjectInterface {
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)

public:
    using QObject::QObject;

    /// Up and down from the base line, and how much smaller it is to fit the text's width
    struct Measures {
        std::shared_ptr<const Formula> formula;
        qreal size = 0.0, scale = 1.0;
        bool middle = false;     ///< Deeper than letters: Qt only knows how to put it in the middle of the line
        qreal middleOf = 0.0;    ///< Above the base line, twice, as Qt reckons
        QSizeF box;
    };

    static Measures measure(const QTextCharFormat& format, qreal room)
    {
        Measures m;
        m.formula = Formula::of(format.stringProperty(kLatex), format.intProperty(kFormula) == int(TextPiece::Formula::Own));
        m.size = qMax(1.0, format.doubleProperty(kFormulaSize));
        const qreal width = (m.formula->width() + 2 * kBeside) * m.size;
        if (room > 1.0 && width > room) {
            m.scale = room / width;
        }
        m.middle = format.verticalAlignment() == QTextCharFormat::AlignMiddle;
        const qreal up = m.formula->height() * m.size * m.scale, down = m.formula->depth() * m.size * m.scale;
        if (m.middle) {
            // As QTextDocumentLayout reckons
            m.middleOf = QFontMetrics(format.font()).xHeight() / 2.0;
            m.box = QSizeF(width * m.scale, qMax(2 * down + m.middleOf, 2 * up - m.middleOf));
        } else {
            m.box = QSizeF(width * m.scale, up);
        }
        return m;
    }

    QSizeF intrinsicSize(QTextDocument* document, int, const QTextFormat& format) override
    {
        return measure(format.toCharFormat(), document->textWidth()).box;
    }

    void drawObject(QPainter* painter, const QRectF& rect, QTextDocument* document, int position, const QTextFormat& format) override
    {
        const QTextCharFormat f = format.toCharFormat();
        const Measures m = measure(f, document->textWidth());
        qreal line = rect.bottom();
        if (m.middle) {
            // Reckoned as in measure(), but drawn in the middle of the line, wherever its base line is
            const QTextBlock block = document->findBlock(position);
            const QTextLine in = block.layout()->lineForTextPosition(position - block.position());
            const qreal high = in.ascent() + in.descent() + (in.leadingIncluded() ? qMax(0.0, in.leading()) : 0.0);
            line = rect.top() - (high - rect.height()) / 2.0 + in.ascent();
        }
        const QColor color = f.hasProperty(QTextFormat::ForegroundBrush) ? f.foreground().color() : painter->pen().color();
        m.formula->draw(*painter, QPointF(rect.left() + kBeside * m.size * m.scale, line), m.size * m.scale, color);
    }

private:
    static constexpr qreal kBeside = 0.06;
};

QColor openColor(const TextBase& base, bool broken)
{
    const bool dark = base.color.isValid() && base.color.lightness() > 150;
    return broken ? (dark ? QColor(239, 154, 154) : QColor(198, 40, 40)) : (dark ? QColor(206, 178, 245) : QColor(111, 58, 160));
}

QTextCharFormat openFormat(const TextPiece& look, int number, int heading, const TextBase& base, bool broken)
{
    QTextCharFormat f = StyledText::charFormat(look, heading, base);
    f.setProperty(kOpen, number);
    f.setProperty(kFormula, int(look.formula));
    f.setForeground(openColor(base, broken));
    return f;
}

QTextCharFormat formulaFormat(const TextPiece& piece, int heading, const TextBase& base)
{
    QTextCharFormat f = StyledText::charFormat(piece, heading, base);
    const qreal size = piece.size > 0.0 ? piece.size : base.size * headingRatio(heading);
    // Lines reckon with the format's own font here, not with that of the document
    f.setProperty(QTextFormat::FontPixelSize, qMax(1, qRound(size)));
    if (piece.font.isEmpty() && !base.font.isEmpty()) {
        f.setProperty(QTextFormat::FontFamilies, QStringList(base.font));
        f.setProperty(kFontOfBox, true);
    }
    f.setObjectType(kFormulaObject);
    f.setProperty(kLatex, piece.text);
    f.setProperty(kFormula, int(piece.formula));
    f.setProperty(kFormulaSize, size);
    f.setFontUnderline(false);
    const auto formula = Formula::of(piece.text, piece.formula == TextPiece::Formula::Own);
    if (formula->depth() * size > QFontMetricsF(f.font()).descent()) {
        f.setVerticalAlignment(QTextCharFormat::AlignMiddle);
    }
    return f;
}

} // namespace

// ============================================================================
// Equal or not
// ============================================================================

bool TextPiece::sameLook(const TextPiece& o) const
{
    return bold == o.bold && italic == o.italic && underline == o.underline && strike == o.strike && font == o.font
        && qFuzzyCompare(1.0 + size, 1.0 + o.size) && color == o.color && background == o.background && link == o.link
        && formula == o.formula && other == o.other;
}

bool TextParagraph::operator==(const TextParagraph& o) const
{
    return pieces == o.pieces && heading == o.heading && list == o.list && done == o.done && start == o.start
        && indent == o.indent && align == o.align && other == o.other;
}

StyledText::StyledText(QList<TextParagraph> paragraphs, QJsonObject other)
    : m_paragraphs(std::move(paragraphs))
    , m_other(std::move(other))
{
    if (m_paragraphs.isEmpty()) {
        m_paragraphs.append(TextParagraph());
    }
    for (const TextParagraph& p : std::as_const(m_paragraphs)) {
        m_hash = qHashMulti(m_hash, p.heading, int(p.list), p.done, p.start, p.indent,
                            p.align ? int(*p.align) : -1, p.pieces.size());
        for (const TextPiece& piece : p.pieces) {
            const int flags = piece.bold | piece.italic << 1 | piece.underline << 2 | piece.strike << 3
                | int(piece.formula) << 4;
            m_hash = qHashMulti(m_hash, piece.text, flags, piece.font, piece.size, quint64(piece.color.rgba64()),
                                quint64(piece.background.rgba64()), piece.link);
        }
    }
}

bool StyledText::operator==(const StyledText& o) const
{
    return m_hash == o.m_hash && m_paragraphs == o.m_paragraphs && m_other == o.m_other;
}

bool StyledText::isEmpty() const
{
    return std::all_of(m_paragraphs.begin(), m_paragraphs.end(), [](const TextParagraph& p) {
        return std::all_of(p.pieces.begin(), p.pieces.end(),
                           [](const TextPiece& piece) { return piece.text.trimmed().isEmpty(); });
    });
}

// ============================================================================
// As stored
// ============================================================================

QJsonObject StyledText::toJson(const QString& text) const
{
    QJsonObject json = m_other;
    QJsonArray paragraphs;
    for (const TextParagraph& p : m_paragraphs) {
        paragraphs.append(jsonOf(p));
    }
    json[QStringLiteral("text_hash")] = hashOf(text);
    json[QStringLiteral("paragraphs")] = paragraphs;
    return json;
}

StyledText StyledText::fromJson(const QJsonObject& json, const QString& text)
{
    if (json.isEmpty() || json.value(QLatin1String("text_hash")).toString() != hashOf(text)) {
        return {};
    }
    QJsonObject other = json;
    other.remove(QStringLiteral("text_hash"));
    const QJsonValue all = other.take(QStringLiteral("paragraphs"));
    if (!all.isArray()) {
        return {};
    }
    const QJsonArray array = all.toArray();
    QList<TextParagraph> paragraphs;
    paragraphs.reserve(array.size());
    for (const auto& p : array) {
        paragraphs.append(paragraphFrom(p.toObject()));
    }
    return StyledText(paragraphs, other);
}

QString StyledText::toMarkdown() const
{
    QStringList lines;
    struct Level { int indent; int number; };
    QList<Level> levels;    // of the lists around. Only what is in another list may stand further in, or it would be code.
    bool inList = false;
    for (const TextParagraph& p : m_paragraphs) {
        QString words;
        for (qsizetype i = 0; i < p.pieces.size(); ++i) {
            // Whatever is written with marks begins and ends with one
            const auto edge = [&p](qsizetype at, bool end) {
                if (at < 0 || at >= p.pieces.size() || p.pieces[at].text.isEmpty()) {
                    return QChar(QLatin1Char(' '));
                }
                const TextPiece& next = p.pieces[at];
                const bool marked = next.formula != TextPiece::Formula::No || !next.link.isEmpty() || next.bold || next.italic || next.strike;
                return marked ? QChar(QLatin1Char('*')) : end ? next.text.back() : next.text.front();
            };
            words += markdownOf(p.pieces[i], edge(i - 1, true), edge(i + 1, false));
        }
        const bool list = p.list != TextParagraph::List::No;
        QString before;
        if (list) {
            while (!levels.isEmpty() && levels.last().indent > p.indent) {
                levels.removeLast();
            }
            if (levels.isEmpty() || levels.last().indent < p.indent) {
                levels.append({p.indent, -1});
            }
            int& number = levels.last().number;
            number = p.list != TextParagraph::List::Numbers ? -1 : number < 0 ? p.start : number + 1;
            before = QString(4 * (levels.size() - 1), QLatin1Char(' '))
                + (p.list == TextParagraph::List::Numbers ? QString::number(number) + QLatin1String(". ")
                   : p.list == TextParagraph::List::Points ? QStringLiteral("- ")
                   : p.done ? QStringLiteral("- [x] ") : QStringLiteral("- [ ] "));
        } else {
            levels.clear();
        }
        if (p.heading > 0 && !words.isEmpty()) {
            before += QString(p.heading, QLatin1Char('#')) + QLatin1Char(' ');
        }
        if (list || p.heading > 0) {
            // In one line, or it would be several entries when it is read. There they get their lines back.
            words.replace(QStringLiteral("\u2028$$"), QLatin1String(" $$")).replace(QStringLiteral("$$\u2028"), QLatin1String("$$ "));
        }
        // A list ends with an empty line, or the next words belonged to its last entry
        if (inList && !list && !words.isEmpty() && !lines.last().isEmpty()) {
            lines.append(QString());
        }
        inList = list || (inList && words.isEmpty());
        QStringList parts = words.split(kLineBreak);
        for (qsizetype i = 0; i < parts.size(); ++i) {
            const QString line = i == 0 && !before.isEmpty() ? parts[i] : escapedStart(parts[i]);
            lines.append(i == 0 ? before + line : QString(list ? 4 * (levels.size() - 1) + 2 : 0, QLatin1Char(' ')) + line);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString StyledText::toPlain() const
{
    QStringList lines;
    for (const TextParagraph& p : m_paragraphs) {
        QString line;
        for (const TextPiece& piece : p.pieces) {
            const QString around = piece.formula != TextPiece::Formula::No ? dollars(piece.formula) : QString();
            line += around + piece.text + around;
        }
        lines.append(line.replace(kLineBreak, QLatin1Char('\n')));
    }
    return lines.join(QLatin1Char('\n'));
}

namespace {
/// Letters without a meaning, one for each formula
constexpr char16_t kFirstPlace = 0xE000;
constexpr int kPlaces = 0x1900;
}

QString StyledText::withoutFormulas(const QString& markdown, QStringList& formulas)
{
    formulas.clear();
    const auto isPlace = [](QChar c) { return c.unicode() >= kFirstPlace && c.unicode() < kFirstPlace + kPlaces; };
    if (!markdown.contains(QLatin1Char('$')) || std::any_of(markdown.cbegin(), markdown.cend(), isPlace)) {
        return markdown;
    }
    const auto at = [&markdown](qsizetype i) { return i < markdown.size() ? markdown.at(i) : QChar(QLatin1Char('\n')); };
    const QChar dollar = QLatin1Char('$'), slash = QLatin1Char('\\'), line = QLatin1Char('\n');
    QString out;
    qsizetype i = 0;
    while (i < markdown.size()) {
        if (at(i) == slash) {
            out += markdown.mid(i, 2);
            i += 2;
            continue;
        }
        if (at(i) != dollar || formulas.size() >= kPlaces) {
            out += markdown.at(i++);
            continue;
        }
        const int count = at(i + 1) == dollar ? 2 : 1;
        const qsizetype from = i + count;
        qsizetype to = -1;
        for (qsizetype j = from; j < markdown.size(); ++j) {
            const QChar c = at(j);
            if (c == slash) {
                ++j;
            } else if (c == line && (count == 1 || at(j + 1) == line)) {
                break;
            } else if (c == dollar && (count == 1 || at(j + 1) == dollar)) {
                to = j;
                break;
            }
        }
        // "$5 or $6" are amounts
        const bool good = to > from && !markdown.mid(from, to - from).trimmed().isEmpty()
            && (count == 2 || (!at(from).isSpace() && !at(to - 1).isSpace() && !at(to + 1).isDigit()));
        if (!good) {
            out += markdown.mid(i, count);
            i += count;
            continue;
        }
        out += QChar(char16_t(kFirstPlace + formulas.size()));
        formulas += markdown.mid(i, to + count - i);
        i = to + count;
    }
    return out;
}

StyledText StyledText::withFormulas(const QStringList& formulas) const
{
    if (isNull() || formulas.isEmpty()) {
        return *this;
    }
    QList<TextParagraph> all = m_paragraphs;
    for (TextParagraph& paragraph : all) {
        const QList<TextPiece> pieces = std::exchange(paragraph.pieces, {});
        for (const TextPiece& piece : pieces) {
            TextPiece rest = piece;
            rest.text.clear();
            for (const QChar c : piece.text) {
                const int which = int(c.unicode()) - int(kFirstPlace);
                if (which < 0 || which >= formulas.size()) {
                    rest.text += c;
                    continue;
                }
                append(paragraph.pieces, rest);
                rest.text.clear();
                TextPiece formula = piece;
                const QString& latex = formulas.at(which);
                const int count = latex.startsWith(QLatin1String("$$")) ? 2 : 1;
                formula.formula = count == 2 ? TextPiece::Formula::Own : TextPiece::Formula::Line;
                formula.text = latex.mid(count, latex.size() - 2 * count).simplified();
                // Formulas don't show these, and they aren't written
                formula.bold = formula.italic = formula.strike = false;
                paragraph.pieces.append(formula);
            }
            append(paragraph.pieces, rest);
        }
    }
    return StyledText(all).withOwnLines();
}

StyledText StyledText::withOwnLines() const
{
    const auto isOwn = [](const TextPiece& piece) { return piece.formula == TextPiece::Formula::Own; };
    if (std::none_of(m_paragraphs.begin(), m_paragraphs.end(), [&](const TextParagraph& p) {
            return p.pieces.size() > 1 && std::any_of(p.pieces.begin(), p.pieces.end(), isOwn);
        })) {
        return *this;
    }
    QList<TextParagraph> all;
    for (const TextParagraph& p : m_paragraphs) {
        const bool splits = p.list == TextParagraph::List::No && p.heading == 0;
        TextParagraph part = p;
        part.pieces.clear();
        bool behind = false;     // one of them
        for (TextPiece piece : p.pieces) {
            const bool own = isOwn(piece);
            if (piece.formula == TextPiece::Formula::No && behind) {
                while (piece.text.startsWith(QLatin1Char(' ')) || (splits && piece.text.startsWith(kLineBreak))) {
                    piece.text.remove(0, 1);
                }
            }
            if (piece.formula == TextPiece::Formula::No && piece.text.isEmpty()) {
                continue;
            }
            const bool after = !part.pieces.isEmpty() && isOwn(part.pieces.last());
            if ((own || after) && !part.pieces.isEmpty()) {
                TextPiece& last = part.pieces.last();
                if (last.formula == TextPiece::Formula::No) {
                    while (last.text.endsWith(QLatin1Char(' ')) || (splits && last.text.endsWith(kLineBreak))) {
                        last.text.chop(1);
                    }
                    if (last.text.isEmpty()) {
                        part.pieces.removeLast();
                    }
                }
                if (splits) {
                    if (!part.pieces.isEmpty()) {
                        all.append(part);
                    }
                    part.pieces.clear();
                } else if (!part.pieces.isEmpty() && !(part.pieces.last().text.endsWith(kLineBreak) && !after)
                           && !(piece.formula == TextPiece::Formula::No && piece.text.startsWith(kLineBreak))) {
                    TextPiece line = own ? TextPiece() : piece;
                    line.text = kLineBreak;
                    append(part.pieces, line);
                }
            }
            append(part.pieces, piece);
            behind = own;
        }
        all.append(part);
    }
    return StyledText(all, m_other);
}

StyledText StyledText::fromPlain(const QString& text)
{
    QString lines = text;
    lines.replace(QLatin1String("\r\n"), QLatin1String("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'))
        .replace(QChar::ParagraphSeparator, QLatin1Char('\n')).remove(QChar::ObjectReplacementCharacter)
        .remove(QChar::Null);
    QList<TextParagraph> paragraphs;
    for (const QString& line : lines.split(QLatin1Char('\n'))) {
        TextParagraph p;
        TextPiece piece;
        piece.text = line;
        append(p.pieces, piece);
        paragraphs.append(p);
    }
    return StyledText(paragraphs);
}

StyledText StyledText::changed(const std::function<void(TextPiece&)>& change) const
{
    if (isNull()) {
        return {};
    }
    QList<TextParagraph> all = m_paragraphs;
    for (TextParagraph& p : all) {
        for (TextPiece& piece : p.pieces) {
            change(piece);
        }
    }
    return StyledText(all, m_other);
}

StyledText StyledText::recolored(QColor (*text)(const QColor&), QColor (*background)(const QColor&)) const
{
    return changed([&](TextPiece& piece) {
        piece.color = piece.color.isValid() ? text(piece.color) : piece.color;
        piece.background = piece.background.isValid() ? background(piece.background) : piece.background;
    });
}

// ============================================================================
// Formats
// ============================================================================

QColor StyledText::linkColor(const QColor& text)
{
    return text.isValid() && text.lightness() > 150 ? QColor(138, 180, 248) : QColor(26, 95, 180);
}

QTextCharFormat StyledText::charFormat(const TextPiece& p, int heading, const TextBase& base)
{
    QTextCharFormat f;
    // What it says itself
    if (p.bold) {
        f.setProperty(kBold, true);
    }
    if (p.underline) {
        f.setProperty(kUnderline, true);
    }
    if (p.size > 0.0) {
        f.setProperty(kSize, p.size);
    }
    if (p.color.isValid()) {
        f.setProperty(kColor, p.color);
    }
    if (!p.other.isEmpty()) {
        f.setProperty(kOther, p.other);
    }
    if (p.italic) {
        f.setFontItalic(true);
    }
    if (p.strike) {
        f.setFontStrikeOut(true);
    }
    if (!p.font.isEmpty()) {
        f.setFontFamilies(HandFonts::families(p.font));
    }
    if (p.background.isValid()) {
        f.setBackground(p.background);
    }
    // What follows from it
    if (p.bold || heading > 0) {
        f.setFontWeight(QFont::Bold);
    }
    if (p.size > 0.0 || heading > 0) {
        f.setProperty(QTextFormat::FontPixelSize,
                      qMax(1, qRound(p.size > 0.0 ? p.size : base.size * headingRatio(heading))));
    }
    if (!p.link.isEmpty()) {
        f.setAnchor(true);
        f.setAnchorHref(p.link);
    }
    if (p.underline || !p.link.isEmpty()) {
        f.setFontUnderline(true);
    }
    if (p.color.isValid()) {
        f.setForeground(p.color);
    } else if (!p.link.isEmpty()) {
        f.setForeground(linkColor(base.color));
    }
    return f;
}

TextPiece StyledText::look(const QTextCharFormat& f)
{
    TextPiece p;
    p.bold = f.property(kBold).toBool();
    p.underline = f.property(kUnderline).toBool();
    p.size = f.property(kSize).toDouble();
    p.color = f.property(kColor).value<QColor>();
    p.other = f.property(kOther).toJsonObject();
    p.italic = f.fontItalic();
    p.strike = f.fontStrikeOut();
    p.font = f.property(kFontOfBox).toBool() ? QString() : f.fontFamilies().toStringList().value(0);
    if (f.hasProperty(QTextFormat::BackgroundBrush)) {
        p.background = f.background().color();
    }
    p.link = f.anchorHref();
    return p;
}

QTextCharFormat StyledText::dressed(const QTextCharFormat& has, int heading, const TextBase& base)
{
    return dressed(has, look(has), heading, base);
}

QTextCharFormat StyledText::dressed(const QTextCharFormat& has, const TextPiece& look, int heading, const TextBase& base)
{
    TextPiece piece = look;
    if (isFormula(has)) {
        piece.formula = TextPiece::Formula(has.intProperty(kFormula));
        piece.text = has.stringProperty(kLatex);
        return formulaFormat(piece, heading, base);
    }
    if (const int number = openFormula(has)) {
        piece.formula = TextPiece::Formula(has.intProperty(kFormula));
        return openFormat(piece, number, heading, base, has.foreground().color() == openColor(base, true));
    }
    piece.formula = TextPiece::Formula::No;
    return charFormat(piece, heading, base);
}

bool StyledText::isFormula(const QTextCharFormat& format) { return format.objectType() == kFormulaObject; }
int StyledText::openFormula(const QTextCharFormat& format) { return isFormula(format) ? 0 : format.intProperty(kOpen); }

TextPiece StyledText::formulaOf(const QTextCharFormat& format)
{
    TextPiece piece = look(format);
    piece.formula = TextPiece::Formula(format.intProperty(kFormula));
    piece.text = isFormula(format) ? format.stringProperty(kLatex) : QString();
    return piece;
}

QString StyledText::dollars(TextPiece::Formula kind)
{
    return kind == TextPiece::Formula::Own ? QStringLiteral("$$") : QStringLiteral("$");
}

int StyledText::insertOpen(QTextCursor& cursor, const TextPiece& formula, int heading, const TextBase& base, bool broken)
{
    static std::atomic<int> last = 0;
    const int number = ++last;
    QString latex = formula.text;
    latex.replace(QChar::LineSeparator, QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' '));
    cursor.insertText(dollars(formula.formula) + latex + dollars(formula.formula), openFormat(formula, number, heading, base, broken));
    return number;
}

void StyledText::insertPiece(QTextCursor& cursor, const TextPiece& piece, int heading, const TextBase& base)
{
    if (piece.formula == TextPiece::Formula::No) {
        cursor.insertText(piece.text, charFormat(piece, heading, base));
    } else if (Formula::of(piece.text, piece.formula == TextPiece::Formula::Own)->isGood()) {
        cursor.insertText(QString(QChar::ObjectReplacementCharacter), formulaFormat(piece, heading, base));
    } else {
        insertOpen(cursor, piece, heading, base, true);
    }
}

QString StyledText::words(const QTextDocument& document)
{
    QString all;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!isFormula(f.charFormat())) {
                all += f.text();
                continue;
            }
            for (int i = 0; i < f.length(); ++i) {
                all += f.charFormat().stringProperty(kLatex);
            }
        }
        all += QLatin1Char('\n');
    }
    return all;
}

bool StyledText::hasOnlyFormula(const QTextBlock& block)
{
    if (block.length() <= 1 || block.textList() || heading(block) > 0) {
        return false;
    }
    int number = 0;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat f = it.fragment().charFormat();
        if (f.intProperty(kFormula) != int(TextPiece::Formula::Own)) {
            return false;
        }
        if (isFormula(f)) {
            return block.length() == 2;
        }
        if (number != 0 && number != openFormula(f)) {
            return false;
        }
        number = openFormula(f);
    }
    return number != 0;
}

TextAlignment StyledText::usualAlign(const QTextBlock& block, const TextBase& base)
{
    return hasOnlyFormula(block) ? TextAlignment::Center : base.align;
}

bool StyledText::centerFormulas(QTextDocument& document, const TextBase& base)
{
    QTextCursor cursor(&document);
    bool changed = false;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QTextBlockFormat f = block.blockFormat();
        if (f.hasProperty(kOwnAlign)) {
            continue;
        }
        const Qt::Alignment wanted = qtAlignment(usualAlign(block, base));
        if (f.alignment() == wanted) {
            continue;
        }
        if (!changed) {
            cursor.beginEditBlock();
        }
        changed = true;
        cursor.setPosition(block.position());
        QTextBlockFormat align;
        align.setAlignment(wanted);
        cursor.mergeBlockFormat(align);
    }
    if (changed) {
        cursor.endEditBlock();
    }
    return changed;
}

int StyledText::heading(const QTextBlock& block) { return block.blockFormat().headingLevel(); }

QTextBlockFormat StyledText::blockFormat(const TextParagraph& p, const TextBase& base)
{
    QTextBlockFormat f;
    if (p.heading > 0) {
        f.setHeadingLevel(p.heading);
    }
    if (p.align) {
        f.setProperty(kOwnAlign, int(*p.align));
    }
    const bool alone = p.pieces.size() == 1 && p.pieces.first().formula == TextPiece::Formula::Own
        && p.list == TextParagraph::List::No && p.heading == 0;
    f.setAlignment(qtAlignment(p.align.value_or(alone ? TextAlignment::Center : base.align)));
    if (p.list == TextParagraph::List::No && p.indent > 0) {
        f.setIndent(p.indent);
    }
    if (p.list == TextParagraph::List::Boxes) {
        f.setMarker(p.done ? QTextBlockFormat::MarkerType::Checked : QTextBlockFormat::MarkerType::Unchecked);
    }
    if (!p.other.isEmpty()) {
        f.setProperty(kOtherOfParagraph, p.other);
    }
    // Each its own, or an editor takes that of the first letter for all
    QString words;
    for (const TextPiece& piece : p.pieces) {
        if (piece.formula == TextPiece::Formula::No) {
            words += piece.text;
        }
    }
    f.setLayoutDirection(words.isRightToLeft() ? Qt::RightToLeft : Qt::LeftToRight);
    return f;
}

TextParagraph StyledText::paragraph(const QTextBlock& block)
{
    TextParagraph p;
    const QTextBlockFormat f = block.blockFormat();
    p.heading = f.headingLevel();
    if (f.hasProperty(kOwnAlign)) {
        p.align = TextAlignment(f.intProperty(kOwnAlign));
    }
    p.indent = f.indent();
    p.other = f.property(kOtherOfParagraph).toJsonObject();
    if (const QTextList* list = block.textList()) {
        const QTextListFormat of = list->format();
        p.indent = qBound(0, of.indent() - 1, kDeepest);
        if (f.marker() != QTextBlockFormat::MarkerType::NoMarker) {
            p.list = TextParagraph::List::Boxes;
            p.done = f.marker() == QTextBlockFormat::MarkerType::Checked;
        } else if (of.style() <= QTextListFormat::ListDecimal) {  // letters and Roman numbers, too
            p.list = TextParagraph::List::Numbers;
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
            if (list->itemNumber(block) == 0) {
                p.start = of.start();
            }
#endif
        } else {
            p.list = TextParagraph::List::Points;
        }
    }
    return p;
}

void StyledText::setList(const QTextBlock& block, const TextParagraph& p)
{
    QTextCursor cursor(block);
    if (p.list == TextParagraph::List::No) {
        if (QTextList* list = block.textList()) {
            list->remove(block);
        }
        QTextBlockFormat f = block.blockFormat();
        f.setIndent(p.indent);
        f.clearProperty(QTextFormat::BlockMarker);
        cursor.setBlockFormat(f);
        return;
    }
    QTextBlockFormat f = block.blockFormat();
    f.setIndent(0);
    if (p.list == TextParagraph::List::Boxes) {
        f.setMarker(p.done ? QTextBlockFormat::MarkerType::Checked : QTextBlockFormat::MarkerType::Unchecked);
    } else {
        f.clearProperty(QTextFormat::BlockMarker);
    }
    f.setObjectIndex(-1);
    cursor.setBlockFormat(f);
    QTextListFormat of;
    of.setStyle(p.list == TextParagraph::List::Numbers ? QTextListFormat::ListDecimal : QTextListFormat::ListDisc);
    of.setIndent(p.indent + 1);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if (p.start != 1) {
        of.setStart(p.start);
    }
#endif
    cursor.createList(of);
}

void StyledText::joinLists(QTextDocument& document)
{
    QList<QTextList*> open;            // by depth
    QSet<QTextList*> closed;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        QTextList* list = block.textList();
        const int depth = list ? list->format().indent() : 0;
        while (open.size() > depth) {
            if (QTextList* last = open.takeLast()) {
                closed.insert(last);
            }
        }
        if (!list) {
            continue;
        }
        QTextList* above = open.size() == depth ? open.last() : nullptr;
        if (list != above) {
            if (above && above->format().style() == list->format().style()) {
                above->add(block);
                list = above;
            } else if (closed.contains(list)) {
                // The rest of a list that something else came into
                QTextListFormat of = list->format();
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
                of.setStart(1);
#endif
                list = QTextCursor(block).createList(of);
            }
        }
        while (open.size() < depth) {
            open.append(nullptr);
        }
        if (depth > 0) {
            open[depth - 1] = list;
        }
    }
}

// ============================================================================
// As a document
// ============================================================================

void StyledText::prepare(QTextDocument& document, const TextBase& base)
{
    QFont font;
    if (!base.font.isEmpty()) {
        font.setFamilies(HandFonts::families(base.font));
    }
    font.setPixelSize(qMax(1, qRound(base.size)));
    document.setDocumentMargin(0.0);
    document.setDefaultFont(font);
    document.setIndentWidth(2.5 * base.size);
    // The same line breaks at every zoom, on every device and in the editor
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    option.setUseDesignMetrics(true);
    document.setDefaultTextOption(option);
    QAbstractTextDocumentLayout* layout = document.documentLayout();
    if (!layout->handlerForObject(kFormulaObject)) {
        layout->registerHandler(kFormulaObject, new FormulasInText(&document));
    }
}

namespace {

void insertPieces(QTextCursor& cursor, const TextParagraph& p, const TextBase& base)
{
    for (const TextPiece& piece : p.pieces) {
        StyledText::insertPiece(cursor, piece, p.heading, base);
    }
}

/// The look of an empty line, and of what is written into it.
QTextCharFormat emptyFormat(const TextParagraph& p, const TextBase& base)
{
    TextPiece look;
    if (!p.pieces.isEmpty()) {
        look = p.pieces.first();
        look.link.clear();
        look.formula = TextPiece::Formula::No;
    }
    return StyledText::charFormat(look, p.heading, base);
}

} // namespace

// ----- On the lines of the paper -----
// Qt knows one line height for a whole paragraph. With a fixed one the base line is always at
// 4/5 of it, whatever the letters are, and a paragraph may begin anywhere, also higher than the
// end of the one before. So a paragraph has lines of k times the paper's, and begins where
// its base lines come to lie on the paper's.

namespace {

constexpr qreal kBase = 0.8;          ///< Where Qt puts the base line in a line of fixed height
constexpr qreal kAboveLine = 0.5;     ///< The paper's line isn't covered: half of its width
constexpr qreal kBelowBase = 0.3;     ///< Room for what is below the last base line, in lines
constexpr qreal kApart = 0.1;         ///< Between two formulas, in lines
constexpr qreal kNoMargin = -100000;  ///< Of two margins Qt takes the larger one

/// What a paragraph needs beside one line for each of its lines
struct Extra {
    int up = 0, down = 0;   ///< For each of them
    int before = 0;         ///< Once
    qreal over = 0.0, under = 0.0;  ///< How far something reaches from its base line, in lines
    bool formulas = false;
    qreal middle = 0.0;     ///< Of a formula alone: its base line isn't on one, but this much below where it would be
    /// Of its upper edge, from where its lines on the paper begin
    qreal shift(qreal lines) const { return ((1 - kBase) * up - kBase * down) * lines + middle; }
};

Extra extraOf(const QTextBlock& block, const TextBase& base, qreal room)
{
    Extra extra;
    const auto more = [](qreal lines) { return qBound(0, int(std::ceil(lines - 0.02)), 50); };
    const auto letters = [&](const QTextCharFormat& f) {
        const qreal size = f.hasProperty(QTextFormat::FontPixelSize) ? f.intProperty(QTextFormat::FontPixelSize) : base.size;
        extra.up = qMax(extra.up, more(size / base.lines - 1.0));
        extra.over = qMax(extra.over, 0.72 * size / base.lines);
        extra.under = qMax(extra.under, 0.22 * size / base.lines);
    };
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat f = it.fragment().charFormat();
        if (!StyledText::isFormula(f)) {
            letters(f);
            continue;
        }
        const FormulasInText::Measures m = FormulasInText::measure(f, room);
        const qreal over = m.formula->height() * m.size * m.scale / base.lines, under = m.formula->depth() * m.size * m.scale / base.lines;
        extra.up = qMax(extra.up, more(over - 0.85));
        extra.down = qMax(extra.down, more(under - 0.42));
        extra.over = qMax(extra.over, over);
        extra.under = qMax(extra.under, under);
        extra.formulas = true;
    }
    if (block.length() <= 1) {
        letters(block.charFormat());
    }
    // (an empty block has no first piece: asking for its format isn't allowed)
    if (const QTextCharFormat f = block.length() == 2 ? block.begin().fragment().charFormat() : QTextCharFormat(); StyledText::isFormula(f)) {
        // In the middle between what may be of the words above and below it, if it needs that room
        const FormulasInText::Measures m = FormulasInText::measure(f, room);
        const qreal up = m.formula->height() * m.size * m.scale, down = m.formula->depth() * m.size * m.scale;
        if (extra.up + extra.down > 0 || up + down > 0.95 * base.lines) {
            const qreal line = base.lines, before = 0.25 * base.size - (1 - kBase) * line;
            const qreal after = (1 + more(base.size / line - 1.0) - (1 - kBase)) * line - 0.88 * base.size;
            extra.up = qMax(1, more((up + down + 0.12 * base.size + before - after) / line)) - 1;
            extra.down = 0;
            const qreal wanted = (before + (extra.up + 1) * line + after + up - down) / 2.0;
            extra.middle = wanted - (extra.up + 1 - (1 - kBase)) * line;
            extra.over -= extra.middle / line;
            extra.under += extra.middle / line;
        }
    }
    if (extra.formulas && block.layout()->lineCount() > 1) {
        extra.up += more(extra.over + extra.under + kApart - (1 + extra.up + extra.down));  // one below the other
    }
    const int heading = StyledText::heading(block);
    const QTextBlock above = block.previous();
    extra.before = heading >= 1 && heading <= 3 && above.isValid() && above.length() > 1 ? 1 : 0;
    return extra;
}

struct Ends {
    Extra first, last;
    bool formulas = false;
};

Ends setLineHeights(QTextDocument& document, const TextBase& base)
{
    Ends ends;
    QTextCursor cursor(&document);
    cursor.beginEditBlock();
    Extra above;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        Extra extra = extraOf(block, base, document.textWidth());
        const bool first = block == document.begin();
        if (!first && (extra.formulas || above.formulas)) {
            // Each has room among words, but two of them may need it at the same place
            const qreal there = 1 + extra.up + extra.before + above.down;
            extra.up += qBound(0, int(std::ceil(above.under + extra.over + kApart - there - 0.02)), 50);
        }
        ends.formulas = ends.formulas || extra.formulas;
        ends.last = extra;
        if (first) {
            ends.first = extra;
        }
        const qreal height = (1 + extra.up + extra.down) * base.lines;
        const qreal margin = first ? 0.0 : extra.before * base.lines + extra.shift(base.lines) - above.shift(base.lines);
        above = extra;
        QTextBlockFormat f = block.blockFormat();
        if (f.lineHeightType() != QTextBlockFormat::FixedHeight || f.lineHeight() != height || f.topMargin() != margin
            || f.bottomMargin() != kNoMargin) {
            f.setLineHeight(height, QTextBlockFormat::FixedHeight);
            f.setTopMargin(margin);
            f.setBottomMargin(kNoMargin);
            cursor.setPosition(block.position());
            cursor.setBlockFormat(f);
        }
    }
    cursor.endEditBlock();
    return ends;
}

} // namespace

StyledText::OnLines StyledText::putOnLines(QTextDocument& document, const TextBase& base)
{
    Ends ends = setLineHeights(document, base);
    qreal height = document.documentLayout()->documentSize().height();
    if (ends.formulas) {
        // Only now it is known which paragraphs have several lines
        ends = setLineHeights(document, base);
        height = document.documentLayout()->documentSize().height();
    }
    straighten(document);
    const qreal first = ends.first.shift(base.lines), last = ends.last.shift(base.lines);
    const int lines = qMax(1, qRound((height + first - last) / base.lines));
    return {first + (1 - kBase) * base.lines - kAboveLine, std::ceil((lines + kBelowBase) * base.lines)};
}

void StyledText::straighten(const QTextDocument& document)
{
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QTextBlockFormat f = block.blockFormat();
        if (f.lineHeightType() != QTextBlockFormat::FixedHeight) {
            continue;
        }
        const QTextLayout* layout = block.layout();
        for (int i = 0; i < layout->lineCount(); ++i) {
            QTextLine line = layout->lineAt(i);
            const qreal y = (i + kBase) * f.lineHeight() - line.ascent();
            if (qAbs(y - line.y()) > 0.02) {
                line.setPosition(QPointF(line.x(), y));
            }
        }
    }
}

qreal StyledText::sizeForLines(qreal lines)
{
    // On fine squares two or more of them for a line
    const qreal line = lines < 20.0 ? lines * std::ceil(20.0 / qMax(1.0, lines)) : lines;
    return qBound(10.0, qreal(qRound(0.625 * line)), 30.0);
}

void StyledText::fill(QTextDocument& document, const TextBase& base) const
{
    const bool undo = document.isUndoRedoEnabled();
    document.setUndoRedoEnabled(false);
    prepare(document, base);
    QTextCursor cursor(&document);
    cursor.beginEditBlock();
    cursor.select(QTextCursor::Document);
    cursor.removeSelectedText();
    if (QTextList* list = cursor.block().textList()) {
        list->remove(cursor.block());
    }
    QList<QTextList*> open;
    bool first = true;
    for (const TextParagraph& p : m_paragraphs) {
        if (first) {
            cursor.setBlockFormat(blockFormat(p, base));
            cursor.setBlockCharFormat(emptyFormat(p, base));
            cursor.setCharFormat(emptyFormat(p, base));
            first = false;
        } else {
            cursor.insertBlock(blockFormat(p, base), emptyFormat(p, base));
        }
        const int depth = p.list == TextParagraph::List::No ? 0 : p.indent + 1;
        open.resize(qMin(open.size(), qsizetype(depth)));
        if (depth > 0) {
            QTextList* above = open.size() == depth ? open.last() : nullptr;
            const auto style = p.list == TextParagraph::List::Numbers ? QTextListFormat::ListDecimal
                                                                      : QTextListFormat::ListDisc;
            if (above && above->format().style() == style) {
                above->add(cursor.block());
            } else {
                setList(cursor.block(), p);
                while (open.size() < depth) {
                    open.append(nullptr);
                }
                open[depth - 1] = cursor.block().textList();
            }
        }
        insertPieces(cursor, p, base);
    }
    if (base.lines > 0.0) {
        setLineHeights(document, base);
    }
    cursor.endEditBlock();
    document.setUndoRedoEnabled(undo);
}

void StyledText::refit(QTextDocument& document)
{
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            if (isFormula(it.fragment().charFormat())) {
                document.markContentsDirty(block.position(), block.length());
                break;
            }
        }
    }
}

void StyledText::insert(QTextCursor& cursor, const TextBase& base) const
{
    if (isNull()) {
        return;
    }
    cursor.beginEditBlock();
    cursor.removeSelectedText();
    const auto put = [&](const TextParagraph& p) {
        cursor.setBlockFormat(blockFormat(p, base));
        cursor.setBlockCharFormat(emptyFormat(p, base));
        if (p.list != TextParagraph::List::No || cursor.block().textList()) {
            setList(cursor.block(), p);
        }
    };
    const bool intoEmpty = cursor.block().length() <= 1;
    const TextParagraph there = paragraph(cursor.block());
    for (qsizetype i = 0; i < m_paragraphs.size(); ++i) {
        const TextParagraph& p = m_paragraphs[i];
        if (i > 0) {
            cursor.insertBlock();
        }
        if (i > 0 && !cursor.atBlockEnd() && i + 1 == m_paragraphs.size()) {
            put(there);  // what was behind the cursor stays what it was
        } else if (i > 0 || (intoEmpty && m_paragraphs.size() > 1)) {
            put(p);
        }
        TextParagraph words = p;
        words.heading = cursor.block().blockFormat().headingLevel();
        insertPieces(cursor, words, base);
    }
    joinLists(*cursor.document());
    cursor.endEditBlock();
}

StyledText StyledText::of(const QTextDocument& document, int from, int to)
{
    const int end = to < 0 ? document.characterCount() - 1 : to;
    QList<TextParagraph> paragraphs;
    for (QTextBlock block = document.findBlock(from); block.isValid() && block.position() <= end; block = block.next()) {
        TextParagraph p = paragraph(block);
        int number = 0;
        TextPiece open;    // a formula that is text
        const auto close = [&] {
            const QString around = dollars(open.formula);
            const qsizetype n = around.size();
            if (number != 0 && open.text.size() >= 2 * n && open.text.startsWith(around) && open.text.endsWith(around)) {
                open.text = open.text.mid(n, open.text.size() - 2 * n);
                if (open.text.trimmed().isEmpty()) {
                    open.text.clear();  // nothing written into it yet: nothing
                }
            } else {
                open.formula = TextPiece::Formula::No;
            }
            append(p.pieces, open);
            open = {};
            number = 0;
        };
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            const int a = qMax(from, fragment.position()), b = qMin(end, fragment.position() + fragment.length());
            if (a >= b) {
                continue;
            }
            const QTextCharFormat format = fragment.charFormat();
            if (openFormula(format) != number) {
                close();
            }
            const QString text = fragment.text().mid(a - fragment.position(), b - a);
            if ((number = openFormula(format)) != 0) {
                if (open.text.isEmpty()) {
                    open = formulaOf(format);
                }
                open.text += text;
            } else if (isFormula(format)) {
                for (int i = a; i < b; ++i) {
                    append(p.pieces, formulaOf(format));  // the same one twice is one fragment
                }
            } else {
                TextPiece piece = look(format);
                piece.text = text;
                append(p.pieces, piece);
            }
        }
        close();
        paragraphs.append(p);
    }
    return StyledText(paragraphs);
}

StyledText StyledText::ofForeign(const QTextDocument& document, bool anything)
{
    if (!anything && !document.rootFrame()->childFrames().isEmpty()) {
        return {};
    }
    QList<TextParagraph> paragraphs;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QTextBlockFormat f = block.blockFormat();
        if (!anything
            && (f.nonBreakableLines() || f.hasProperty(QTextFormat::BlockCodeFence)
                || f.hasProperty(QTextFormat::BlockCodeLanguage) || f.hasProperty(QTextFormat::BlockQuoteLevel)
                || f.hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth))) {
            return {};
        }
        TextParagraph p = paragraph(block);
        p.other = {};
        if (!block.textList()) {
            p.indent = 0;
        }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat c = it.fragment().charFormat();
            const bool code = c.fontFixedPitch() || c.hasProperty(QTextFormat::FontFixedPitch);
            const bool picture = c.isImageFormat() || it.fragment().text().contains(QChar::ObjectReplacementCharacter);
            if ((code || picture) && !anything) {
                return {};
            }
            if (c.isImageFormat()) {
                continue;
            }
            TextPiece piece;
            piece.bold = c.fontWeight() >= QFont::DemiBold && p.heading == 0;
            piece.italic = c.fontItalic();
            piece.strike = c.fontStrikeOut();
            piece.link = c.anchorHref();
            piece.underline = c.fontUnderline() && piece.link.isEmpty();
            piece.text = it.fragment().text().remove(QChar::ObjectReplacementCharacter);
            append(p.pieces, piece);
        }
        if (p.list != TextParagraph::List::No) {
            paragraphs.append(p);
            continue;
        }
        // One writes in lines: each becomes a paragraph
        TextParagraph line = p;
        line.pieces.clear();
        const auto end = [&] {
            // An empty line in Markdown is one with a space that doesn't break
            if (line.pieces.size() == 1 && line.pieces.first().text == QString(QChar(0x00A0))) {
                line.pieces.clear();
            }
            paragraphs.append(line);
            line.pieces.clear();
        };
        for (const TextPiece& piece : std::as_const(p.pieces)) {
            const QStringList parts = piece.text.split(kLineBreak);
            for (qsizetype i = 0; i < parts.size(); ++i) {
                if (i > 0) {
                    end();
                }
                TextPiece part = piece;
                part.text = parts[i];
                append(line.pieces, part);
            }
        }
        end();
    }
    return StyledText(paragraphs);
}

#include "StyledText.moc"
