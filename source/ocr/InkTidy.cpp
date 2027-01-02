#include "InkTidy.h"

#include "InkLineFinder.h"
#include "../strokes/Says.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

double medianOf(QVector<double> values, double otherwise = 0)
{
    if (values.isEmpty()) {
        return otherwise;
    }
    const auto middle = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), middle, values.end());
    if (values.size() % 2) {
        return *middle;
    }
    const double upper = *middle;
    return (*std::max_element(values.begin(), middle) + upper) / 2;
}

struct Range {
    double from = std::numeric_limits<double>::max(), to = std::numeric_limits<double>::lowest();
    void add(double value)
    {
        from = std::min(from, value);
        to = std::max(to, value);
    }
    void add(const Range& o)
    {
        from = std::min(from, o.from);
        to = std::max(to, o.to);
    }
    double length() const { return to - from; }
    double middle() const { return (from + to) / 2; }
};

// ============================================================================
// How high the ink is
// ============================================================================

/// How much ink there is at each height
struct Profile {
    double from = 0, step = 1;
    QVector<double> ink;

    double at(double height) const
    {
        const double place = (height - from) / step;
        const int i = int(std::floor(place));
        if (i < 0 || i + 1 >= ink.size()) {
            return 0;
        }
        return ink[i] + (ink[i + 1] - ink[i]) * (place - i);
    }
    void soften()
    {
        for (int round = 0; round < 2; ++round) {
            QVector<double> soft = ink;
            for (qsizetype i = 1; i + 1 < ink.size(); ++i) {
                soft[i] = (ink[i - 1] + 2 * ink[i] + ink[i + 1]) / 4;
            }
            ink = soft;
        }
    }
};

/// A word of a line, in the line's own directions: along it, and across it (down is more)
struct Word {
    QVector<int> strokes;
    Range along, across;
    double ink = 0;            ///< Length of its strokes
    QVector<QPointF> pieces;   ///< Height and length of short pieces of ink
    // What is done to it
    double rise = 0;           ///< Across
    double scale = 1;
    double start = 0;          ///< Where it begins then
};

struct Line {
    bool math = false;
    double slope = 0;          ///< It is made level by turning this away
    double keep = 0;           ///< Of one that is slanted on purpose
    QPointF middle;            ///< It turns around this
    QVector<Word> words;
    Range along, across;
    double base = 0;           ///< Across: where the letters stand
    double core = 0;           ///< How high small letters are
    // What is done to it
    double scale = 1;
    QPointF moved;             ///< In the document
    int block = -1;

    QPointF level(const QPointF& p) const
    {
        const double length = std::sqrt(1 + slope * slope);
        const QPointF d = p - middle;
        return {(d.x() + d.y() * slope) / length, (d.y() - d.x() * slope) / length};
    }
    /// Where it is in the document once the line is level
    QPointF back(const QPointF& l) const
    {
        const double length = std::sqrt(1 + keep * keep);
        return middle + moved + QPointF((l.x() - l.y() * keep) / length, (l.y() + l.x() * keep) / length);
    }
    double baseInDocument() const { return back({(along.from + along.to) / 2, base}).y(); }
    double left() const { return back({along.from, base}).x(); }

    /// Where a point of a word goes, along and across
    QPointF placed(const Word& word, const QPointF& l) const
    {
        const double by = word.scale * scale;
        return {word.start + (l.x() - word.along.from) * by, base + (l.y() - word.rise - base) * by};
    }
    /// The same for what isn't in a word: with those around it
    QPointF placed(const QPointF& l) const
    {
        const Word* before = nullptr;
        const Word* after = nullptr;
        for (const Word& word : words) {
            if (l.x() >= word.along.from && l.x() <= word.along.to) {
                return placed(word, l);
            }
            if (word.along.to < l.x()) {
                before = !before || word.along.to > before->along.to ? &word : before;
            } else {
                after = !after || word.along.from < after->along.from ? &word : after;
            }
        }
        if (!before || !after) {
            return placed(before ? *before : *after, l);
        }
        const double part = (l.x() - before->along.to) / std::max(1e-6, after->along.from - before->along.to);
        return placed(*before, l) * (1 - part) + placed(*after, l) * part;
    }
};

constexpr double kSlanted = 0.2;    // more than that is on purpose

Profile profileOf(const QVector<const Word*>& words, double step, bool aligned)
{
    Range range;
    for (const Word* word : words) {
        range.add(word->across);
    }
    Profile profile;
    profile.step = step;
    profile.from = range.from - 4 * step;
    profile.ink = QVector<double>(int(range.length() / step) + 10, 0);
    for (const Word* word : words) {
        for (const QPointF& piece : word->pieces) {
            const double place = (piece.x() - (aligned ? word->rise : 0) - profile.from) / step;
            const int i = std::clamp(int(std::floor(place)), 0, int(profile.ink.size()) - 2);
            const double part = std::clamp(place - i, 0.0, 1.0);
            profile.ink[i] += piece.y() * (1 - part);
            profile.ink[i + 1] += piece.y() * part;
        }
    }
    profile.soften();
    return profile;
}

/// Words into the line's own directions
void measure(Line& line, const QVector<VectorStroke>& strokes)
{
    line.along = line.across = {};
    for (Word& word : line.words) {
        word.along = word.across = {};
        word.pieces.clear();
        word.ink = 0;
        for (const int i : std::as_const(word.strokes)) {
            QPointF last;
            for (qsizetype k = 0; k < strokes[i].points.size(); ++k) {
                const QPointF p = line.level(strokes[i].points[k].pos);
                word.along.add(p.x());
                word.across.add(p.y());
                if (k > 0) {
                    const double length = std::hypot(p.x() - last.x(), p.y() - last.y());
                    word.pieces.append({(p.y() + last.y()) / 2, length});
                    word.ink += length;
                }
                last = p;
            }
            if (strokes[i].points.size() == 1) {
                word.pieces.append({last.y(), 1});
                word.ink += 1;
            }
        }
        line.along.add(word.along);
        line.across.add(word.across);
    }
    std::stable_sort(line.words.begin(), line.words.end(), [](const Word& a, const Word& b) { return a.along.middle() < b.along.middle(); });
}

/// How high each word has to go, and how large it should be, so that its ink is where that of the line is.
/// Letters that go up or down are few; what most of the ink does decides
void align(Line& line)
{
    QVector<double> heights;
    QVector<const Word*> all;
    for (const Word& word : std::as_const(line.words)) {
        heights.append(word.across.length());
        all.append(&word);
    }
    const double height = std::max(4.0, medianOf(heights));
    const double step = height / 24;
    if (line.words.size() > 1 && !line.math) {
        for (int round = 0; round < 3; ++round) {
            const Profile whole = profileOf(all, step, true);
            for (Word& word : line.words) {
                // A comma or a dash says nothing about where the line is
                if (word.across.length() < 0.45 * height || word.ink < height) {
                    continue;
                }
                const Profile own = profileOf({&word}, step, false);
                double size = 0;
                for (const double ink : own.ink) {
                    size += ink * ink;
                }
                size = std::sqrt(std::max(size, 1e-9));
                double best = -1, rise = 0, scale = 1;
                for (int s = -3; s <= 3; ++s) {
                    const double by = 1 + 0.06 * s;
                    for (int r = -12; r <= 12; ++r) {
                        const double up = r * step * 0.75;
                        double same = 0;
                        for (qsizetype i = 0; i < own.ink.size(); ++i) {
                            const double at = own.from + double(i) * step;
                            same += own.ink[i] * whole.at(line.base + (at - up - line.base) * by);
                        }
                        // What is far away has to be much better
                        same = same / size * (1 - 0.25 * (r / 12.0) * (r / 12.0) - 0.02 * s * s);
                        if (same > best) {
                            best = same;
                            rise = up;
                            scale = by;
                        }
                    }
                }
                word.rise = rise;
                word.scale = scale;
            }
            // The smallest words go with those beside them
            for (Word& word : line.words) {
                if (word.across.length() >= 0.45 * height && word.ink >= height) {
                    continue;
                }
                double weight = 0, rise = 0;
                for (const Word& other : std::as_const(line.words)) {
                    if (other.across.length() >= 0.45 * height && other.ink >= height) {
                        const double near_ = 1 / (height + std::abs(other.along.middle() - word.along.middle()));
                        weight += near_ * near_;
                        rise += near_ * near_ * other.rise;
                    }
                }
                word.rise = weight > 0 ? rise / weight : 0;
                word.scale = 1;
            }
        }
    }

    // Small letters are the band that holds more than its share of the ink. One
    // full row (the bars of several e's) or one thin one doesn't decide that.
    const Profile whole = profileOf(all, step, true);
    double ink = 0;
    int rows = 0;
    for (const double row : whole.ink) {
        ink += row;
        rows += row > 0 ? 1 : 0;
    }
    const double share = ink / std::max(1, rows);
    int top = 0, bottom = 0, from = 0;
    double sum = 0, best = -1;
    for (int i = 0; i < whole.ink.size(); ++i) {
        if (sum <= 0) {
            sum = 0;
            from = i;
        }
        sum += std::min(whole.ink[i], 2 * share) - share;
        if (sum > best) {
            best = sum;
            top = from;
            bottom = i;
        }
    }
    line.base = whole.from + bottom * step;
    line.core = std::max(step, (bottom - top) * step);
}

/// What is left of its slope after the words were laid onto each other
double slopeLeft(const Line& line)
{
    double weight = 0, x = 0, y = 0;
    for (const Word& word : line.words) {
        weight += word.ink;
        x += word.ink * word.along.middle();
        y += word.ink * word.rise;
    }
    if (weight <= 0) {
        return 0;
    }
    x /= weight;
    y /= weight;
    double xx = 0, xy = 0;
    for (const Word& word : line.words) {
        const double dx = word.along.middle() - x;
        xx += word.ink * dx * dx;
        xy += word.ink * dx * (word.rise - y);
    }
    return xx > 0 ? xy / xx : 0;
}

/// Everything about a line whose words are known
void lookAt(Line& line, const QVector<VectorStroke>& strokes)
{
    for (int round = 0; round < 3; ++round) {
        measure(line, strokes);
        align(line);
        const double left = line.math ? 0 : slopeLeft(line);
        if (std::abs(left) < 0.002 || line.words.size() < 3 || round == 2) {
            break;
        }
        line.slope += left;
        for (Word& word : line.words) {
            word.rise = 0;
        }
    }
    line.keep = std::abs(line.slope) > kSlanted ? line.slope : 0;
}

// ============================================================================
// Lines below each other
// ============================================================================

/// Lines that are one text: below each other, about equally far apart, of one size
QVector<QVector<int>> blocksOf(QVector<Line>& lines)
{
    QVector<int> order;
    for (int i = 0; i < lines.size(); ++i) {
        if (lines[i].keep == 0) {
            order.append(i);
        }
    }
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return lines[a].baseInDocument() < lines[b].baseInDocument(); });
    QVector<QVector<int>> blocks;
    for (const int i : std::as_const(order)) {
        Line& line = lines[i];
        // The one above it: the lowest that it lies below
        int above = -1;
        for (const int j : std::as_const(order)) {
            if (j == i) {
                break;
            }
            const Line& other = lines[j];
            const double left = std::max(other.left(), line.left()), right = std::min(other.left() + other.along.length(), line.left() + line.along.length());
            if (right - left > 0.3 * std::min(other.along.length(), line.along.length())) {
                above = j;
            }
        }
        if (above >= 0) {
            const Line& other = lines[above];
            const double size = std::max(line.core, other.core), apart = line.baseInDocument() - other.baseInDocument();
            const QVector<int>& block = blocks[other.block];
            const double ratio = line.core / std::max(1e-6, other.core);
            const bool sameSize = line.math || other.math || (ratio < 1.5 && ratio > 1 / 1.5);
            if (block.last() == above && sameSize && apart > 0.6 * size && apart < 6 * size) {
                line.block = other.block;
                blocks[line.block].append(i);
                continue;
            }
        }
        line.block = int(blocks.size());
        blocks.append(QVector<int>{i});
    }
    return blocks;
}

/// Equally far apart, on the lines of the paper if it has some
void spaceOut(QVector<Line>& lines, const QVector<int>& block, const InkTidy::Paper& paper)
{
    QVector<int> text;
    for (const int i : block) {
        if (!lines[i].math) {
            text.append(i);
        }
    }
    if (text.isEmpty()) {
        return;
    }
    QVector<double> base, core;
    for (const int i : std::as_const(text)) {
        base.append(lines[i].baseInDocument());
        core.append(lines[i].core);
    }
    QVector<double> wanted = base;
    bool onPaper = false;
    if (paper.line >= 0.9 * medianOf(core)) {
        // Somebody who writes on the lines is never far from one
        QVector<double> off, number;
        for (const double at : std::as_const(base)) {
            number.append(std::round(at / paper.line));
            off.append(at - number.last() * paper.line);
        }
        const double usual = medianOf(off);
        QVector<double> away;
        for (const double one : std::as_const(off)) {
            away.append(std::abs(one - usual));
        }
        onPaper = medianOf(away) < 0.22 * paper.line;
        for (int i = 1; i < number.size(); ++i) {
            onPaper = onPaper && number[i] > number[i - 1];
        }
        for (int i = 0; onPaper && i < wanted.size(); ++i) {
            wanted[i] = number[i] * paper.line;
        }
    }
    if (!onPaper && base.size() > 2) {
        QVector<double> gaps;
        for (int i = 1; i < base.size(); ++i) {
            gaps.append(base[i] - base[i - 1]);
        }
        // An empty line counts as one. What is neither stays, and the text below it begins again
        const double gap = medianOf(gaps);
        QVector<double> number{0};
        int first = 0;
        const auto settle = [&](int end) {
            const int count = end - first;
            if (count < 3) {
                return;
            }
            double n = 0, y = 0, nn = 0, ny = 0;
            for (int i = first; i < end; ++i) {
                n += number[i];
                y += base[i];
            }
            n /= count;
            y /= count;
            for (int i = first; i < end; ++i) {
                nn += (number[i] - n) * (number[i] - n);
                ny += (number[i] - n) * (base[i] - y);
            }
            for (int i = first; i < end; ++i) {
                wanted[i] = y + (number[i] - n) * ny / std::max(nn, 1e-9);
            }
        };
        for (int i = 1; i < base.size(); ++i) {
            const double times = gaps[i - 1] / gap, whole = std::max(1.0, std::round(times));
            number.append(number.last() + whole);
            // (nobody keeps the distance exactly)
            if (times < 0.5 || (times > 1.45 && std::abs(times - whole) > 0.25)) {
                settle(i);
                first = i;
            }
        }
        settle(int(base.size()));
    }
    for (int i = 0; i < text.size(); ++i) {
        lines[text[i]].moved.ry() += wanted[i] - base[i];
    }
    // Formulas go with the text around them
    for (const int i : block) {
        if (!lines[i].math) {
            continue;
        }
        const double at = lines[i].baseInDocument();
        int next = 0;
        while (next < base.size() && base[next] < at) {
            ++next;
        }
        const auto by = [&](int k) { return wanted[k] - base[k]; };
        lines[i].moved.ry() += next == 0 ? by(0) : next == base.size() ? by(next - 1)
            : by(next - 1) + (by(next) - by(next - 1)) * (at - base[next - 1]) / std::max(1e-6, base[next] - base[next - 1]);
    }
}

/// Lines that begin nearly at the same place begin there
void lineUp(QVector<Line>& lines, const QVector<int>& block, double near_)
{
    QVector<int> order = block;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return lines[a].left() < lines[b].left(); });
    for (int from = 0; from < order.size();) {
        int to = from + 1;
        while (to < order.size() && lines[order[to]].left() - lines[order[from]].left() < near_) {
            ++to;
        }
        QVector<double> lefts;
        for (int i = from; i < to; ++i) {
            lefts.append(lines[order[i]].left());
        }
        const double edge = medianOf(lefts);
        for (int i = from; i < to; ++i) {
            lines[order[i]].moved.rx() += edge - lines[order[i]].left();
        }
        from = to;
    }
}

} // namespace

// ============================================================================
// Smoother
// ============================================================================

QVector<QPointF> InkTidy::smoothed(const QVector<QPointF>& points, double reach)
{
    const qsizetype count = points.size();
    if (count < 5 || reach <= 0) {
        return points;
    }
    QVector<double> at(count, 0);
    for (qsizetype i = 1; i < count; ++i) {
        at[i] = at[i - 1] + std::hypot(points[i].x() - points[i - 1].x(), points[i].y() - points[i - 1].y());
    }
    // Corners: where the direction before and after it differ a lot
    const auto placeAt = [&](double where) {
        where = std::clamp(where, 0.0, at.last());
        const qsizetype i = std::clamp<qsizetype>(std::lower_bound(at.cbegin(), at.cend(), where) - at.cbegin(), 1, count - 1);
        const double part = (where - at[i - 1]) / std::max(1e-9, at[i] - at[i - 1]);
        return points[i - 1] + (points[i] - points[i - 1]) * part;
    };
    QVector<double> sharp(count, 0);
    for (qsizetype i = 1; i + 1 < count; ++i) {
        const QPointF a = points[i] - placeAt(at[i] - 1.5 * reach), b = placeAt(at[i] + 1.5 * reach) - points[i];
        const double size = std::hypot(a.x(), a.y()) * std::hypot(b.x(), b.y());
        sharp[i] = size > 1e-9 ? 1 - (a.x() * b.x() + a.y() * b.y()) / size : 0;  // 0: straight on, 1: a right angle
    }
    QVector<bool> fixed(count, false);
    fixed.first() = fixed.last() = true;
    for (qsizetype i = 1; i + 1 < count; ++i) {
        if (sharp[i] < 0.75) {
            continue;
        }
        bool sharpest = true;
        for (qsizetype k = i - 1; sharpest && k >= 0 && at[i] - at[k] < 2 * reach; --k) {
            sharpest = sharp[k] < sharp[i];
        }
        for (qsizetype k = i + 1; sharpest && k < count && at[k] - at[i] < 2 * reach; ++k) {
            sharpest = sharp[k] <= sharp[i];
        }
        fixed[i] = sharpest;
    }
    // Each point is where those around it are on average, by how much of the line they stand for
    const auto soften = [&](const QVector<QPointF>& p) {
        QVector<QPointF> soft = p;
        for (qsizetype from = 0; from + 1 < count;) {
            qsizetype to = from + 1;
            while (!fixed[to]) {
                ++to;
            }
            for (qsizetype i = from + 1; i < to; ++i) {
                // Less far close to a corner, so that it is the same distance on both sides
                const double wide = std::min({3 * reach, at[i] - at[from], at[to] - at[i]});
                if (wide <= 1e-6) {
                    continue;
                }
                const double sigma = wide / 3;
                double weight = 0;
                QPointF sum;
                const auto add = [&](qsizetype k) {
                    const double away = (at[k] - at[i]) / sigma;
                    const double stands = (at[std::min(k + 1, count - 1)] - at[std::max<qsizetype>(k - 1, 0)]) / 2;
                    const double w = std::exp(-away * away / 2) * std::max(stands, 1e-6);
                    weight += w;
                    sum += p[k] * w;
                };
                add(i);
                for (qsizetype k = i - 1; k >= from && at[i] - at[k] <= wide * 1.0001; --k) {
                    add(k);
                }
                for (qsizetype k = i + 1; k <= to && at[k] - at[i] <= wide * 1.0001; ++k) {
                    add(k);
                }
                soft[i] = sum / weight;
            }
            from = to;
        }
        return soft;
    };
    // Twice, and what the second one takes away is given back: curves stay as large as they are
    const QVector<QPointF> once = soften(points);
    const QVector<QPointF> twice = soften(once);
    QVector<QPointF> result(count);
    for (qsizetype i = 0; i < count; ++i) {
        result[i] = once[i] * 2 - twice[i];
    }
    return result;
}

InkTidy::Stands InkTidy::standsOf(const QVector<VectorStroke>& strokes, const QVector<QVector<int>>& words, double slope, bool math)
{
    Line line;
    line.math = math;
    line.slope = slope;
    QRectF box;
    for (const QVector<int>& word : words) {
        line.words.append(Word());
        line.words.last().strokes = word;
        for (const int i : word) {
            box = box.united(strokes[i].boundingBox);
        }
    }
    line.middle = box.center();
    lookAt(line, strokes);
    return {line.back({line.along.from, line.base}), line.back({line.along.to, line.base}), line.core, line.keep};
}

// ============================================================================
// All of it
// ============================================================================

QVector<QVector<QPointF>> InkTidy::tidied(const QVector<VectorStroke>& strokes, const Paper& paper, Strength strength, InkLineFinder& finder)
{
    QVector<QVector<QPointF>> result(strokes.size());
    if (strength == AsWritten) {
        return result;
    }

    // ----- Lines and their words -----
    QVector<Line> lines;
    QVector<bool> isIn(strokes.size(), false);
    // (a drawn box is no letter, and what a person said isn't writing is none)
    QVector<VectorStroke> letters;
    QVector<int> numbers;
    for (int i = 0; i < strokes.size(); ++i) {
        if (!strokes[i].unknown.contains(QLatin1String("shape")) && !(Says::isOn(strokes[i]) && Says::of(strokes[i]).text.isEmpty())) {
            letters.append(strokes[i]);
            numbers.append(i);
        }
    }
    const auto inAll = [&numbers](QVector<int> list) {
        for (int& i : list) {
            i = numbers[i];
        }
        return list;
    };
    const QVector<InkLineFinder::Line> found = finder.find(letters);
    for (const InkLineFinder::Line& one : found) {
        Line line;
        line.math = one.math;
        line.slope = one.slope;
        if (one.math) {
            line.words.append(Word());
            line.words.first().strokes = inAll(one.strokes);
        } else {
            for (const QVector<int>& word : one.words) {
                line.words.append(Word());
                line.words.last().strokes = inAll(word);
            }
        }
        QRectF box;
        for (Word& word : line.words) {
            word.strokes.erase(std::remove_if(word.strokes.begin(), word.strokes.end(), [&](int i) { return strokes[i].points.isEmpty() || isIn[i]; }), word.strokes.end());
            for (const int i : std::as_const(word.strokes)) {
                isIn[i] = true;
                box = box.united(strokes[i].boundingBox);
            }
        }
        line.words.erase(std::remove_if(line.words.begin(), line.words.end(), [](const Word& word) { return word.strokes.isEmpty(); }), line.words.end());
        if (line.words.isEmpty()) {
            continue;
        }
        line.middle = box.center();
        lookAt(line, strokes);
        for (Word& word : line.words) {
            word.start = word.along.from;
            if (strength < Even) {
                word.scale = 1;
            }
        }
        lines.append(line);
    }

    // ----- Even -----
    if (strength >= Even) {
        const QVector<QVector<int>> blocks = blocksOf(lines);
        for (const QVector<int>& block : blocks) {
            QVector<double> cores, gaps;
            for (const int i : block) {
                if (lines[i].math) {
                    continue;
                }
                cores.append(lines[i].core);
                for (int w = 1; w < lines[i].words.size(); ++w) {
                    gaps.append(lines[i].words[w].along.from - lines[i].words[w - 1].along.to);
                }
            }
            if (cores.isEmpty()) {
                continue;
            }
            const double core = medianOf(cores);
            gaps.erase(std::remove_if(gaps.begin(), gaps.end(), [&](double gap) { return gap < 0.15 * core || gap > 3 * core; }), gaps.end());
            const double usual = medianOf(gaps, core);
            double longest = 0;
            for (const int i : block) {
                longest = std::max(longest, lines[i].along.length());
            }
            for (const int i : block) {
                Line& line = lines[i];
                if (!line.math) {
                    line.scale = std::clamp(1 + 0.8 * (core / line.core - 1), 0.85, 1.18);
                }
                // @return how long it is then
                const auto layOut = [&](double room) {
                    double end = line.along.from;
                    for (int w = 0; w < line.words.size(); ++w) {
                        Word& word = line.words[w];
                        if (w > 0) {
                            const double gap = word.along.from - line.words[w - 1].along.to;
                            // (a comma or a full stop stays with its word)
                            const bool isSmall = word.across.length() < 0.7 * core && word.along.length() < 0.5 * core;
                            const bool isGap = !isSmall && gap >= 0.35 * usual && gap <= 2.2 * usual;
                            // (a wide one is there on purpose: what is behind it stays where it is)
                            word.start = isGap ? end + room + 0.25 * (gap - usual) : gap > 2.2 * usual ? std::max(end + room, word.along.from) : end + gap;
                        } else {
                            word.start = end;
                        }
                        end = std::max(end, word.start + word.along.length() * word.scale * line.scale);
                    }
                    return end - line.along.from;
                };
                // Not longer than any was before
                const double most = std::max(longest, line.along.length());
                if (const double length = layOut(usual); length > most && line.words.size() > 1) {
                    layOut(std::max(0.5 * usual, usual - (length - most) / double(line.words.size() - 1)));
                }
            }
            lineUp(lines, block, 1.5 * core);
            spaceOut(lines, block, paper);
        }
    }

    // ----- Nothing leaves the page -----
    if (!paper.page.isNull()) {
        for (Line& line : lines) {
            Range now, before;
            for (const Word& word : std::as_const(line.words)) {
                for (const QPointF& corner : {QPointF(word.along.from, word.across.from), QPointF(word.along.to, word.across.to)}) {
                    now.add(line.back(line.placed(word, corner)).x());
                }
            }
            before.from = line.middle.x() + line.along.from;
            before.to = line.middle.x() + line.along.to;
            const double right = std::max(paper.page.right() - 4, before.to), left = std::min(paper.page.left() + 4, before.from);
            if (now.to > right) {
                const double by = now.to - right;
                if (now.from - by >= left) {
                    line.moved.rx() -= by;
                } else {
                    for (Word& word : line.words) {  // it is too long: closer together
                        word.start = line.along.from + (word.start - line.along.from) * (right - now.from) / now.length();
                    }
                }
            }
        }
    }

    // ----- Where the points go -----
    const double reach = 0.18;
    const auto pointsOf = [&](int i) {
        QVector<QPointF> points;
        points.reserve(strokes[i].points.size());
        for (const StrokePoint& point : strokes[i].points) {
            points.append(point.pos);
        }
        return points;
    };
    for (const Line& line : std::as_const(lines)) {
        for (const Word& word : line.words) {
            for (const int i : word.strokes) {
                QVector<QPointF> points = pointsOf(i);
                if (strength >= Smooth) {
                    points = smoothed(points, reach * line.core);
                }
                for (QPointF& point : points) {
                    point = line.back(line.placed(word, line.level(point)));
                }
                result[i] = points;
            }
        }
    }

    // ----- What belongs to a line: underlines, markers, a stroke through it -----
    for (int i = 0; i < strokes.size(); ++i) {
        if (isIn[i] || strokes[i].points.isEmpty()) {
            continue;
        }
        const Line* of = nullptr;
        double best = 1e9;
        for (const Line& line : std::as_const(lines)) {
            if (!strokes[i].boundingBox.intersects(QRectF(line.middle.x() + line.along.from - line.core, line.middle.y() - 1e5, line.along.length() + 2 * line.core, 2e5))) {
                continue;
            }
            Range along, across;
            for (const StrokePoint& point : strokes[i].points) {
                const QPointF p = line.level(point.pos);
                along.add(p.x());
                across.add(p.y());
            }
            const double below = across.middle() - line.base;
            if (along.from < line.along.from - 2 * line.core || along.to > line.along.to + 2 * line.core || across.from < line.across.from - 0.8 * line.core
                || across.to > std::max(line.across.to, line.base + 1.4 * line.core) + 0.3 * line.core) {
                continue;
            }
            const double away = below > 0 ? below : -0.5 * below;
            if (away < best) {
                best = away;
                of = &line;
            }
        }
        if (!of) {
            continue;
        }
        QVector<QPointF> points = pointsOf(i);
        if (strokes[i].unknown.contains(QLatin1String("shape")) || points.size() < 3) {
            // A drawn shape is only moved, or it would be none any more
            QPointF by;
            for (const QPointF& point : std::as_const(points)) {
                by += (of->back(of->placed(of->level(point))) - point) / double(points.size());
            }
            for (QPointF& point : points) {
                point += by;
            }
        } else {
            for (QPointF& point : points) {
                point = of->back(of->placed(of->level(point)));
            }
        }
        result[i] = points;
    }
    return result;
}
