#include "InkToText.h"

#include "InkTidy.h"
#include "InkWords.h"
#include "ThoroughText.h"
#include "../strokes/Says.h"
#include "../text/HandFonts.h"

#include <QFontMetricsF>
#include <QTextDocument>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

using InkWords::Span;

double medianOf(QVector<double> values)
{
    if (values.isEmpty()) {
        return 0;
    }
    std::nth_element(values.begin(), values.begin() + values.size() / 2, values.end());
    return values[values.size() / 2];
}

struct Word {
    QString text;
    bool formula = false;
    QString after;             ///< Behind a formula, like a comma
    QColor color;
    QVector<int> strokes;
    Span along{std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest()};
};

struct Line {
    QVector<Word> words;
    InkTidy::Stands stands;
    double size = 0;           ///< Of the font
    double height = 0;         ///< Of the ink
    QRectF box;
    double left() const { return stands.from.x(); }
    double base() const { return stands.from.y(); }
    bool isSlanted() const { return stands.slope != 0; }
    /// A fraction or a sum needs more room than a line has
    bool isTall() const { return height > 3.2 * stands.core && std::any_of(words.cbegin(), words.cend(), [](const Word& word) { return word.formula; }); }
};

QColor colorOf(const QVector<VectorStroke>& strokes, const QVector<int>& of)
{
    QHash<QRgb, double> ink;
    for (const int i : of) {
        ink[strokes[i].color.rgb()] += double(strokes[i].points.size());
    }
    QRgb best = qRgb(0, 0, 0);
    double most = -1;
    for (auto it = ink.cbegin(); it != ink.cend(); ++it) {
        if (it.value() > most || (it.value() == most && it.key() < best)) {
            best = it.key();
            most = it.value();
        }
    }
    return QColor(best);
}

/// How large letters have to be to be as wide as the ink, and not much higher or lower. The
/// width says more: how high small letters are is hard to tell in cursive writing.
double sizeOf(const Line& line, const QString& font)
{
    constexpr int kProbe = 100;
    QFont probe;
    if (!font.isEmpty()) {
        probe.setFamilies(HandFonts::families(font));
    }
    probe.setPixelSize(kProbe);
    const QFontMetricsF metrics(probe);
    double wide = 0, letters = 0;
    Span all{std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest()};
    QString text;
    bool isPlain = true;
    for (const Word& word : line.words) {
        if (word.formula) {
            isPlain = false;
            continue;
        }
        wide += word.along.second - word.along.first;
        letters += metrics.horizontalAdvance(word.text);
        all = {std::min(all.first, word.along.first), std::max(all.second, word.along.second)};
        text += (!text.isEmpty() && InkText::isApart(text, word.text) ? QStringLiteral(" ") : QString()) + word.text;
    }
    if (letters <= 0) {
        return line.stands.core / metrics.xHeight() * kProbe;
    }
    const double high = line.height / std::max(1.0, metrics.tightBoundingRect(text).height()) * kProbe;
    const double size = std::clamp(wide / letters * kProbe, 0.5 * high, 1.25 * high);
    // With the gaps between its words it isn't longer than it was
    return isPlain && text.size() > 3 ? std::min(size, 1.06 * (all.second - all.first) / metrics.horizontalAdvance(text) * kProbe) : size;
}

StyledText textOf(const QVector<Line>& lines, double left, double size, const QColor& color)
{
    QList<TextParagraph> paragraphs;
    for (const Line& line : lines) {
        TextParagraph paragraph;
        const auto add = [&](const QString& text, const QColor& its, TextPiece::Formula formula) {
            TextPiece piece;
            piece.text = text;
            piece.formula = formula;
            piece.color = its == color ? QColor() : its;
            if (!paragraph.pieces.isEmpty() && paragraph.pieces.last().sameLook(piece) && formula == TextPiece::Formula::No) {
                paragraph.pieces.last().text += text;
            } else {
                paragraph.pieces.append(piece);
            }
        };
        const int indent = int(std::round((line.left() - left) / size));
        if (indent > 0) {
            add(QString(indent, QChar(0x2003)), color, TextPiece::Formula::No);
        }
        const bool alone = line.words.size() == 1 && line.words.first().formula && line.words.first().after.isEmpty();
        for (qsizetype i = 0; i < line.words.size(); ++i) {
            const Word& word = line.words[i];
            if (i > 0) {
                const Word& before = line.words[i - 1];
                const double gap = word.along.first - before.along.second;
                if (gap > 3 * size) {  // on purpose
                    add(QString(int(std::round(gap / size)), QChar(0x2003)), word.color, TextPiece::Formula::No);
                } else if (before.formula || word.formula || InkText::isApart(before.text, word.text)) {
                    add(QStringLiteral(" "), word.color, TextPiece::Formula::No);
                }
            }
            add(word.text, word.color, !word.formula ? TextPiece::Formula::No : alone ? TextPiece::Formula::Own : TextPiece::Formula::Line);
            if (!word.after.isEmpty()) {
                add(word.after, word.color, TextPiece::Formula::No);
            }
        }
        if (alone) {
            paragraph.align = TextAlignment::Left;  // in the middle is where others go
        }
        paragraphs.append(paragraph);
    }
    return StyledText(paragraphs);
}

/// As wide as its text, so that no line breaks
void fit(TextBoxObject& box)
{
    box.reflowToWidth(20000);
    const double wide = box.ensureLayout()->document->idealWidth();
    box.reflowToWidth(std::ceil(wide + 2 * TextBoxObject::CONTENT_PADDING + box.fontSize));
}

InkToText::Made boxOf(const QVector<VectorStroke>& strokes, const QVector<Line>& lines, const InkToText::Look& look)
{
    InkToText::Made made;
    for (const Line& line : lines) {
        for (const Word& word : line.words) {
            made.strokes += word.strokes;
        }
    }
    QVector<double> sizes, gaps;
    double left = std::numeric_limits<double>::max();
    for (qsizetype i = 0; i < lines.size(); ++i) {
        sizes.append(lines[i].size);
        left = std::min(left, lines[i].left());
        if (i > 0) {
            gaps.append(lines[i].base() - lines[i - 1].base());
        }
    }
    made.box = std::make_unique<TextBoxObject>();
    TextBoxObject& box = *made.box;
    box.textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
    box.showBorder = false;
    box.backgroundColor = QColor(255, 255, 255, 0);
    box.fontFamily = look.font;
    box.fontColor = colorOf(strokes, made.strokes);
    // As most lines are, but none of the long ones gets longer than it was
    double longest = 0, size = medianOf(sizes);
    for (const Line& line : lines) {
        longest = std::max(longest, line.box.width());
    }
    const double least = 0.8 * size;  // (one that was read wrong doesn't make all of them small)
    for (const Line& line : lines) {
        size = line.box.width() > 0.6 * longest ? std::min(size, 1.04 * line.size) : size;
    }
    box.fontSize = std::clamp(std::round(std::max(size, least)), 6.0, 400.0);

    const Line& first = lines.first();
    if (lines.size() == 1 && (first.isTall() || first.isSlanted())) {
        // By its middle: what stands above and below the line is as high as it likes
        box.setStyled(textOf(lines, left, box.fontSize, box.fontColor));
        fit(box);
        if (first.words.size() == 1 && first.words.first().formula) {
            // As wide as it was written
            const double wide = box.ensureLayout()->document->idealWidth(), by = first.box.width() / std::max(1.0, wide);
            box.fontSize = std::round(box.fontSize * std::clamp(by, 0.7, 1.5));
            fit(box);
        }
        const QPointF middle = first.isSlanted() ? (first.stands.from + first.stands.to) / 2 - QPointF(-first.stands.slope, 1) * 0.5 * first.stands.core : first.box.center();
        const double half = box.ensureLayout()->document->idealWidth() / 2 + TextBoxObject::CONTENT_PADDING;
        box.position = middle - QPointF(first.isSlanted() ? box.size.width() / 2 : half, box.size.height() / 2);
        if (first.isSlanted()) {
            box.rotation = std::atan(first.stands.slope) * 180 / M_PI;
        } else {
            box.position.setX(left - TextBoxObject::CONTENT_PADDING);
        }
        return made;
    }

    // On lines: those of the paper if it was written on them, else its own
    double step = gaps.isEmpty() ? 1.6 * box.fontSize : medianOf(gaps), on = 0;
    if (look.paperLine > 0) {
        const double times = std::round(step / look.paperLine);
        if (gaps.isEmpty() && look.paperLine > 1.2 * box.fontSize) {
            step = look.paperLine;
        } else if (times >= 1 && std::abs(step / look.paperLine - times) < 0.2) {
            step = times * look.paperLine;
        }
        if (std::abs(step / look.paperLine - std::round(step / look.paperLine)) < 1e-6) {
            const double off = std::remainder(first.base(), look.paperLine);
            on = std::abs(off) < 0.3 * look.paperLine ? off : 0;
        }
    }
    box.lineStep = step;
    // Letters that are higher than a line would take two
    for (;; box.fontSize -= 1) {
        box.setStyled(textOf(lines, left, box.fontSize, box.fontColor));
        fit(box);
        const bool isBeyond = look.wide > 0 && box.fontSize > least && left + box.ensureLayout()->document->idealWidth() > look.wide - 4;
        if ((!isBeyond && box.size.height() < (double(lines.size()) + 0.9) * step) || box.fontSize <= 8) {
            break;
        }
    }
    box.position = {left - TextBoxObject::CONTENT_PADDING, first.base() - on - step};
    return made;
}

/// Is there a digit that stands higher or lower than what is before it, as in x² or a₁?
/// The small engine reads x2.
bool hasRaisedDigit(const InkLine& line, const QVector<VectorStroke>& strokes, const QVector<int>& own)
{
    const auto isDigit = [](QChar c) { return c >= QLatin1Char('0') && c <= QLatin1Char('9'); };
    // Across the line: where the ink between two places begins and ends
    const auto across = [&](double from, double to) {
        Span found{std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest()};
        for (const int i : own) {
            Span along = found, high = found;
            along = high = {std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest()};
            for (const StrokePoint& point : strokes[i].points) {
                const QPointF at = line.place(point.pos);
                along = {std::min(along.first, at.x()), std::max(along.second, at.x())};
                high = {std::min(high.first, at.y()), std::max(high.second, at.y())};
            }
            const double middle = (along.first + along.second) / 2;
            if (middle >= from && middle <= to) {
                found = {std::min(found.first, high.first), std::max(found.second, high.second)};
            }
        }
        return found;
    };
    for (const InkWord& word : line.words) {
        for (qsizetype i = 1; i < word.text.size() && word.cuts.size() > word.text.size(); ++i) {
            const QChar before = word.text[i - 1];
            if (!isDigit(word.text[i]) || !(before.isLetter() || before == QLatin1Char(')')) || before.unicode() >= 0x2e80) {
                continue;
            }
            const Span letter = across(word.cuts[i - 1], word.cuts[i]), digit = across(word.cuts[i], word.cuts[i + 1]);
            const double high = letter.second - letter.first;
            if (high > 0 && digit.second > digit.first && (digit.second < letter.second - 0.35 * high || digit.first > letter.first + 0.5 * high)) {
                return true;
            }
        }
    }
    return false;
}

/// A formula, or a line with one in it, of which nobody who knows formulas has said anything yet
bool isUnreadFormula(const InkLine& line, const QVector<VectorStroke>& strokes, const QVector<int>& own)
{
    if (!line.thorough.isEmpty() || std::any_of(line.words.cbegin(), line.words.cend(), [](const InkWord& word) { return word.typed || ThoroughText::isFormula(word.text); })) {
        return false;
    }
    static const QString signs = QString::fromUtf8("√∫∑∏∂∞±≤≥≠≈∈∪∩→⇒§");  // (§ is what it takes an integral for)
    const QString text = line.text();
    return line.math || std::any_of(text.cbegin(), text.cend(), [](QChar c) { return signs.contains(c); }) || hasRaisedDigit(line, strokes, own);
}

} // namespace

std::vector<InkToText::Made> InkToText::made(const QVector<VectorStroke>& strokes, const QHash<QString, int>& numberOf, const QVector<InkLine>& all, const Look& look, int* formulas)
{
    // ----- Which ink is which word -----
    QVector<Line> lines;
    QVector<bool> used(strokes.size(), false);
    for (const InkLine& read : all) {
        QVector<int> own;
        QVector<Span> spans;
        bool isWhole = true;
        for (const auto* ids : {&read.strokes, &read.beside}) {
            for (const QString& id : *ids) {
                const int i = numberOf.value(id, -1);
                if (i < 0) {
                    isWhole = false;
                } else if (!own.contains(i) && !used[i]) {
                    Span span{std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest()};
                    for (const StrokePoint& point : strokes[i].points) {
                        const double at = read.place(point.pos).x();
                        span = {std::min(span.first, at), std::max(span.second, at)};
                    }
                    own.append(i);
                    spans.append(span);
                }
            }
        }
        if (own.isEmpty() || read.words.isEmpty() || (look.onlyWhole && !isWhole)) {
            continue;
        }
        if (isUnreadFormula(read, strokes, own)) {
            if (formulas) {
                ++*formulas;
            }
            continue;
        }
        QVector<Span> places;
        for (const InkWord& word : read.words) {
            places.append({word.from, word.to});
        }
        const QVector<int> wordOf = InkWords::assign(spans, places);
        Line line;
        for (int w = 0; w < read.words.size(); ++w) {
            Word word;
            word.text = read.words[w].text.trimmed();
            word.formula = ThoroughText::isFormula(word.text);
            for (qsizetype k = 0; k < own.size(); ++k) {
                if (wordOf[k] == w) {
                    word.strokes.append(own[k]);
                    word.along = {std::min(word.along.first, spans[k].first), std::max(word.along.second, spans[k].second)};
                }
            }
            if (word.strokes.isEmpty()) {
                // Two words in one stroke: it is there, so the text is, too
                if (!isWhole || line.words.isEmpty() || word.text.isEmpty()) {
                    continue;
                }
                if (!word.formula && !line.words.last().formula) {
                    line.words.last().text += (InkText::isApart(line.words.last().text, word.text) ? QStringLiteral(" ") : QString()) + word.text;
                    continue;
                }
                word.along = {read.words[w].from, read.words[w].to};
            }
            // Of a selection that ends within a word: that one stays ink
            if (!isWhole && (word.along.first > read.words[w].from + 0.25 * (read.words[w].to - read.words[w].from)
                             || word.along.second < read.words[w].to - 0.25 * (read.words[w].to - read.words[w].from))) {
                continue;
            }
            if (word.text.isEmpty()) {
                continue;
            }
            if (word.formula) {
                const qsizetype end = word.text.indexOf(QLatin1Char('$'), 1);
                word.after = word.text.mid(end + 1);
                word.text = word.text.mid(1, end - 1).trimmed();
            }
            word.color = word.strokes.isEmpty() ? line.words.last().color : colorOf(strokes, word.strokes);
            line.words.append(word);
        }
        if (line.words.isEmpty()) {
            continue;
        }
        QVector<QVector<int>> words;
        for (const Word& word : std::as_const(line.words)) {
            if (!word.strokes.isEmpty()) {
                words.append(word.strokes);
            }
            for (const int i : word.strokes) {
                used[i] = true;
                line.box = line.box.united(strokes[i].boundingBox);
            }
        }
        line.stands = InkTidy::standsOf(strokes, words, read.slope, read.math);
        line.height = line.isSlanted() ? read.bottom - read.top : line.box.height();
        line.size = sizeOf(line, look.font);
        lines.append(line);
    }

    // A single letter that is much larger than all the writing is a part of a drawing
    const double usual = medianOf([&] { QVector<double> sizes; for (const Line& line : std::as_const(lines)) sizes.append(line.size); return sizes; }());
    const bool isPage = look.onlyWhole && lines.size() > 3;
    lines.erase(std::remove_if(lines.begin(), lines.end(), [&](const Line& line) {
        return isPage && line.size > 1.3 * usual && line.words.size() == 1 && line.words.first().text.size() == 1 && !line.words.first().formula;
    }), lines.end());

    // ----- Lines that are one text -----
    std::stable_sort(lines.begin(), lines.end(), [](const Line& a, const Line& b) { return a.base() < b.base(); });
    QVector<QVector<Line>> texts;
    for (const Line& line : std::as_const(lines)) {
        QVector<Line>* above = nullptr;
        for (QVector<Line>& text : texts) {
            const Line& last = text.last();
            if (std::min(last.box.right(), line.box.right()) - std::max(last.box.left(), line.box.left()) > 0.3 * std::min(last.box.width(), line.box.width())
                && (!above || last.base() > above->last().base())) {
                above = &text;
            }
        }
        if (above && !line.isSlanted() && !line.isTall() && !above->last().isSlanted() && !above->last().isTall()) {
            const double size = medianOf([&] { QVector<double> sizes; for (const Line& one : *above) sizes.append(one.size); return sizes; }());
            const double gap = line.base() - above->last().base();
            const double usual = above->size() > 1 ? (above->last().base() - above->first().base()) / double(above->size() - 1) : 0;
            double left = line.left();
            for (const Line& one : std::as_const(*above)) {
                left = std::min(left, one.left());
            }
            const bool sameSize = line.size < 1.35 * size && line.size > size / 1.35;
            const bool sameGap = usual > 0 ? gap > 0.72 * usual && gap < 1.35 * usual : gap > 0.9 * size && gap < 3 * size;
            if (sameSize && sameGap && line.left() - left < 8 * size && above->first().left() - left < 8 * size) {
                above->append(line);
                continue;
            }
            // Two lines that were far apart, and now one that is near: a title, and a paragraph below it
            if (sameSize && above->size() == 2 && usual > 0 && gap <= 0.72 * usual && gap > 0.9 * size) {
                const QVector<Line> paragraph{above->takeLast(), line};
                texts.append(paragraph);
                continue;
            }
        }
        texts.append(QVector<Line>{line});
    }

    std::vector<Made> result;
    for (const QVector<Line>& text : std::as_const(texts)) {
        result.push_back(boxOf(strokes, text, look));
    }
    return result;
}
