#include "InkText.h"

#include "CjkText.h"
#include "../core/Page.h"
#include "../strokes/Says.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace {

QJsonArray numbers(const QVector<double>& values)
{
    QJsonArray array;
    for (const double value : values) {
        array.append(std::round(value * 100) / 100);
    }
    return array;
}

QVector<double> numbers(const QJsonValue& value)
{
    QVector<double> list;
    const QJsonArray array = value.toArray();
    for (const auto& number : array) {
        list.append(number.toDouble());
    }
    return list;
}

template <typename Texts>
QJsonArray texts(const Texts& values)
{
    QJsonArray array;
    for (const QString& value : values) {
        array.append(value);
    }
    return array;
}

QVector<QString> texts(const QJsonValue& value)
{
    QVector<QString> list;
    const QJsonArray array = value.toArray();
    for (const auto& text : array) {
        list.append(text.toString());
    }
    return list;
}

/// The same on every device, unlike qHash()
quint64 hashOf(const QString& text)
{
    quint64 hash = 0xcbf29ce484222325ULL;
    for (const QChar ch : text) {
        hash = (hash ^ ch.unicode()) * 0x100000001b3ULL;
    }
    return hash ^ (hash >> 29);
}

/// Version 1: a text in an upright box
InkLine ofBlock(const QJsonObject& block)
{
    const auto rectOf = [](const QJsonValue& value) {
        const QVector<double> r = numbers(value);
        return r.size() == 4 ? QRectF(r[0], r[1], r[2], r[3]) : QRectF();
    };
    InkLine line;
    const QRectF rect = rectOf(block.value(QLatin1String("rect")));
    line.at = QPointF(rect.left(), rect.center().y());
    line.top = -rect.height() / 2;
    line.bottom = rect.height() / 2;
    line.strokes = texts(block.value(QLatin1String("sourceStrokeIds")));
    const QString text = block.value(QLatin1String("text")).toString();
    const QJsonArray words = block.value(QLatin1String("words")).toArray();
    for (const auto& value : words) {
        const QJsonObject o = value.toObject();
        const QRectF place = rectOf(o.value(QLatin1String("r")));
        InkWord word;
        word.text = o.value(QLatin1String("t")).toString();
        word.from = place.left() - rect.left();
        word.to = place.right() - rect.left();
        if (!word.text.isEmpty()) {
            line.words.append(word);
        }
    }
    if (line.words.isEmpty() && !text.isEmpty()) {
        InkWord word;
        word.text = text;
        word.to = rect.width();
        line.words.append(word);
    }
    return line;
}

} // namespace

bool InkText::isApart(const QString& before, const QString& after)
{
    return !before.isEmpty() && !after.isEmpty() && !before.back().isSpace() && !after.front().isSpace()
        && !isCjkLikeChar(before.back()) && !isCjkLikeChar(after.front());
}

QString InkLine::text() const
{
    QString all;
    for (const InkWord& word : words) {
        if (InkText::isApart(all, word.text)) {
            all += QLatin1Char(' ');
        }
        all += word.text;
    }
    while (all.endsWith(QLatin1Char(' '))) {
        all.chop(1);  // one that was typed at the end of the line
    }
    return all;
}

QVector<int> InkLine::starts() const
{
    QVector<int> at;
    at.reserve(words.size());
    int length = 0;
    QString before;
    for (const InkWord& word : words) {
        length += InkText::isApart(before, word.text) ? 1 : 0;
        at.append(length);
        length += int(word.text.size());
        before = word.text.isEmpty() ? before : word.text;
    }
    return at;
}

QPolygonF InkLine::band(double from, double to) const
{
    const double k = 1 / std::sqrt(1 + slope * slope);
    const QPointF along(k, slope * k);
    const QPointF across(-slope * k, k);
    return QPolygonF({at + along * from + across * top, at + along * to + across * top,
                      at + along * to + across * bottom, at + along * from + across * bottom});
}

QPointF InkLine::place(const QPointF& point) const
{
    const double k = 1 / std::sqrt(1 + slope * slope);
    const QPointF d = point - at;
    return {(d.x() + slope * d.y()) * k, (d.y() - slope * d.x()) * k};
}

std::pair<double, double> InkLine::reach(int character) const
{
    const QVector<int> start = starts();
    for (int i = int(words.size()) - 1; i >= 0; --i) {
        const InkWord& word = words[i];
        const int c = character - start[i];
        if (c < 0) {
            continue;
        }
        const int length = int(word.text.size());
        if (c >= length) {  // the space behind it
            return {word.to, i + 1 < words.size() ? std::max(word.to, words[i + 1].from) : word.to};
        }
        if (word.cuts.size() == length + 1) {
            return {word.cuts[c], word.cuts[c + 1]};
        }
        const double step = (word.to - word.from) / length;
        return {word.from + step * c, word.from + step * (c + 1)};
    }
    return {0, 0};
}

QVector<InkLine> InkText::linesOn(const Page& page) const
{
    if (lines.isEmpty()) {
        return {};
    }
    QSet<QString> there;
    for (const auto& layer : page.vectorLayers) {
        if (layer && layer->visible) {
            for (const VectorStroke& stroke : layer->strokes()) {
                there.insert(stroke.id);
            }
        }
    }
    QVector<InkLine> left;
    for (const InkLine& line : lines) {
        if (std::all_of(line.strokes.cbegin(), line.strokes.cend(), [&](const QString& id) { return there.contains(id); })) {
            left.append(line);
        }
    }
    return left;
}

bool InkText::isOutdated(const QString& inkNow, const QStringList& also) const
{
    if (generation() < kGeneration || ink != inkNow) {
        return true;
    }
    if (also.isEmpty()) {
        return false;  // nearly always
    }
    // What was read elsewhere with more is fine
    const QStringList knew = engine.split(QLatin1Char(' '));
    return std::any_of(also.cbegin(), also.cend(), [&knew](const QString& script) { return !knew.contains(script); });
}

QString InkText::inkOf(const Page& page)
{
    quint64 sum = 0;
    quint64 count = 0;
    for (const auto& layer : page.vectorLayers) {
        if (!layer || !layer->visible) {
            continue;
        }
        for (const VectorStroke& stroke : std::as_const(*layer).strokes()) {
            sum = sum * 1000003 + hashOf(stroke.id);  // the order is a hint for which belong together
            ++count;
            if (const Says says = Says::of(stroke); says.isValid()) {
                sum += hashOf(stroke.id + says.word + QLatin1Char('|') + says.text);
            }
        }
    }
    return QString::number(count) + QLatin1Char('-') + QString::number(sum, 16);
}

void InkText::sort(QVector<InkLine>& lines)
{
    const int count = int(lines.size());
    std::stable_sort(lines.begin(), lines.end(), [](const InkLine& a, const InkLine& b) {
        return a.at.y() != b.at.y() ? a.at.y() < b.at.y() : a.at.x() < b.at.x();
    });
    if (count < 3 || count > 400) {
        return;
    }
    // One line is before another if it is above it. Or if it is beside it, on the left, and
    // nothing goes across both between them, like a heading over two columns.
    QVector<QRectF> boxes;
    for (const InkLine& line : std::as_const(lines)) {
        boxes.append(line.box());
    }
    const auto overlap = [&](int a, int b) { return boxes[a].left() < boxes[b].right() && boxes[b].left() < boxes[a].right(); };
    const auto height = [&](int i) { return boxes[i].center().y(); };
    const auto isBefore = [&](int a, int b) {
        if (overlap(a, b)) {
            return height(a) < height(b);
        }
        if (boxes[a].left() > boxes[b].left()) {
            return false;
        }
        const double from = std::min(height(a), height(b)), to = std::max(height(a), height(b));
        for (int c = 0; c < count; ++c) {
            if (c != a && c != b && height(c) > from && height(c) < to && overlap(c, a) && overlap(c, b)) {
                return false;
            }
        }
        return true;
    };
    QVector<InkLine> sorted;
    QVector<bool> done(count, false);
    // All that is before a line goes first
    QVector<std::pair<int, int>> stack;
    for (int first = 0; first < count; ++first) {
        if (done[first]) {
            continue;
        }
        done[first] = true;
        stack.append({first, 0});
        while (!stack.isEmpty()) {
            const int line = stack.last().first;
            int& next = stack.last().second;
            while (next < count && (done[next] || !isBefore(next, line))) {
                ++next;
            }
            if (next == count) {
                sorted.append(lines[line]);
                stack.removeLast();
            } else {
                const int before = next;
                done[before] = true;
                stack.append({before, 0});
            }
        }
    }
    lines = sorted;
}

QByteArray InkText::toData() const
{
    QJsonArray all;
    for (const InkLine& line : lines) {
        QJsonArray ofLine;
        for (const InkWord& word : line.words) {
            QJsonObject o{{QStringLiteral("text"), word.text}, {QStringLiteral("x"), numbers({word.from, word.to})}};
            if (!word.cuts.isEmpty()) {
                o[QStringLiteral("cuts")] = numbers(word.cuts);
            }
            if (word.sure < 1) {
                o[QStringLiteral("sure")] = std::round(word.sure * 1000) / 1000;
            }
            if (!word.others.isEmpty()) {
                o[QStringLiteral("others")] = texts(word.others);
            }
            if (word.typed) {
                o[QStringLiteral("typed")] = true;
            }
            ofLine.append(o);
        }
        QJsonObject o{{QStringLiteral("at"), numbers({line.at.x(), line.at.y()})},
                      {QStringLiteral("slope"), std::round(line.slope * 1e5) / 1e5},
                      {QStringLiteral("high"), numbers({line.top, line.bottom})},
                      {QStringLiteral("strokes"), texts(line.strokes)},
                      {QStringLiteral("words"), ofLine}};
        if (!line.beside.isEmpty()) {
            o[QStringLiteral("beside")] = texts(line.beside);
        }
        if (line.math) {
            o[QStringLiteral("math")] = true;
        }
        if (!line.thorough.isEmpty()) {
            QJsonArray pieces;
            for (const InkThorough& piece : line.thorough) {
                QJsonObject own{{QStringLiteral("ink"), piece.ink}};
                if (!piece.text.isEmpty()) {
                    own[QStringLiteral("text")] = piece.text;
                    own[QStringLiteral("sure")] = QString::fromLatin1(piece.sure);
                }
                pieces.append(own);
            }
            o[QStringLiteral("thorough")] = pieces;
        }
        all.append(o);
    }
    QJsonObject json{{QStringLiteral("version"), 2}, {QStringLiteral("lines"), all}};
    if (!engine.isEmpty()) {
        json[QStringLiteral("engine")] = engine;
    }
    if (!ink.isEmpty()) {
        json[QStringLiteral("ink")] = ink;
    }
    if (isWide) {
        json[QStringLiteral("wide")] = true;
    }
    if (!with.isEmpty()) {
        QStringList names;
        for (const Tile& tile : with) {
            names.append(QStringLiteral("%1,%2").arg(tile.first).arg(tile.second));
        }
        json[QStringLiteral("with")] = texts(names);
    }
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}

InkText InkText::fromJson(const QJsonObject& json)
{
    InkText text;
    if (json.value(QLatin1String("version")).toInt() < 2) {
        text.engine = json.value(QLatin1String("engineId")).toString();
        const QJsonArray blocks = json.value(QLatin1String("blocks")).toArray();
        for (const auto& value : blocks) {
            const QJsonObject block = value.toObject();
            if (InkLine line = ofBlock(block); !line.words.isEmpty() && !block.value(QLatin1String("dirty")).toBool()) {
                text.lines.append(line);
            }
        }
        const QVector<QString> ids = texts(json.value(QLatin1String("suppressedStrokeIds")));
        const QSet<QString> notRead(ids.cbegin(), ids.cend());
        // Results that were thrown away can still be in there
        text.lines.erase(std::remove_if(text.lines.begin(), text.lines.end(), [&](const InkLine& line) {
            return !line.strokes.isEmpty() && std::all_of(line.strokes.cbegin(), line.strokes.cend(),
                                                          [&](const QString& id) { return notRead.contains(id); });
        }), text.lines.end());
        return text;
    }
    text.engine = json.value(QLatin1String("engine")).toString();
    text.ink = json.value(QLatin1String("ink")).toString();
    text.isWide = json.value(QLatin1String("wide")).toBool();
    const QJsonArray all = json.value(QLatin1String("lines")).toArray();
    for (const auto& value : all) {
        const QJsonObject o = value.toObject();
        InkLine line;
        const QVector<double> at = numbers(o.value(QLatin1String("at")));
        const QVector<double> high = numbers(o.value(QLatin1String("high")));
        if (at.size() != 2 || high.size() != 2 || !(high[0] <= high[1])) {
            continue;
        }
        line.at = QPointF(at[0], at[1]);
        line.slope = o.value(QLatin1String("slope")).toDouble();
        line.top = high[0];
        line.bottom = high[1];
        line.math = o.value(QLatin1String("math")).toBool();
        line.strokes = texts(o.value(QLatin1String("strokes")));
        line.beside = texts(o.value(QLatin1String("beside")));
        const QJsonArray words = o.value(QLatin1String("words")).toArray();
        for (const auto& entry : words) {
            const QJsonObject w = entry.toObject();
            const QVector<double> x = numbers(w.value(QLatin1String("x")));
            if (x.size() != 2 || !(x[0] <= x[1])) {
                continue;
            }
            InkWord word;
            word.text = w.value(QLatin1String("text")).toString();
            word.from = x[0];
            word.to = x[1];
            word.cuts = numbers(w.value(QLatin1String("cuts")));
            if (word.cuts.size() != word.text.size() + 1) {
                word.cuts.clear();
            }
            word.sure = w.value(QLatin1String("sure")).toDouble(1);
            const QVector<QString> others = texts(w.value(QLatin1String("others")));
            word.others = QStringList(others.cbegin(), others.cend());
            word.typed = w.value(QLatin1String("typed")).toBool();
            line.words.append(word);
        }
        const QJsonArray pieces = o.value(QLatin1String("thorough")).toArray();
        for (const auto& entry : pieces) {
            const QJsonObject own = entry.toObject();
            InkThorough piece{own.value(QLatin1String("ink")).toString(), own.value(QLatin1String("text")).toString(),
                              own.value(QLatin1String("sure")).toString().toLatin1()};
            if (!piece.ink.isEmpty() && piece.sure.size() == piece.text.size()) {
                line.thorough.append(piece);
            }
        }
        text.lines.append(line);
    }
    const QVector<QString> with = texts(json.value(QLatin1String("with")));
    for (const QString& name : with) {
        const QStringList xy = name.split(QLatin1Char(','));
        bool x = false, y = false;
        if (const Tile tile = xy.size() == 2 ? Tile(xy[0].toInt(&x), xy[1].toInt(&y)) : Tile(); x && y) {
            text.with.append(tile);
        }
    }
    return text;
}
