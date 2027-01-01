#include "InkLineFinder.h"

#include "../strokes/VectorStroke.h"

#include <QDebug>
#include <QFile>
#include <QHashFunctions>
#include <QSettings>

#include <cmath>
#include <cstring>

bool InkLineFinder::isOn()
{
    if (qEnvironmentVariableIsSet("SPEEDYNOTE_INK_LINES"))
        return qEnvironmentVariableIntValue("SPEEDYNOTE_INK_LINES") != 0 && model();
    static const bool on = QSettings(QStringLiteral("SpeedyNote"), QStringLiteral("App")).value(QStringLiteral("ocr/inkLines"), false).toBool();
    return on && model();
}

std::shared_ptr<const InkLines::Model> InkLineFinder::model()
{
    static const std::shared_ptr<const InkLines::Model> shared = [] {
        QFile file(QStringLiteral(":/ocr/inklines.bin"));
        const QByteArray data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        auto read = InkLines::Model::read(data.constData(), size_t(data.size()));
        if (!read)
            qWarning() << "The network that finds lines of writing can't be read";
        return read;
    }();
    return shared;
}

QVector<bool> InkLineFinder::markersIn(const QVector<VectorStroke>& strokes)
{
    QVector<bool> marker(strokes.size(), false);
    for (qsizetype i = 0; i < strokes.size(); ++i) {
        const VectorStroke& stroke = strokes[i];
        if (stroke.color.alpha() >= 230)
            continue;
        // Somebody may write with a marker as well. Then there is nothing below
        for (const VectorStroke& other : strokes) {
            if (other.color.alpha() >= 230 && other.boundingBox.intersects(stroke.boundingBox)) {
                marker[i] = true;
                break;
            }
        }
    }
    return marker;
}

QVector<StrokeLineGroup> InkLineFinder::linesOf(const QVector<VectorStroke>& strokes)
{
    const auto shapeOf = [](const VectorStroke& stroke) {
        size_t h = size_t(stroke.points.size());
        for (const StrokePoint& point : stroke.points) {
            quint64 xy[2];
            const double x = point.pos.x(), y = point.pos.y();
            std::memcpy(&xy[0], &x, 8);
            std::memcpy(&xy[1], &y, 8);
            h = qHashMulti(h, xy[0], xy[1]);
        }
        return quint64(h);
    };

    const QVector<bool> marker = markersIn(strokes);
    QHash<QString, Known> now;
    now.reserve(strokes.size());
    QVector<quint64> shapes(strokes.size());
    // Which ones it knows, if they are still in the same order
    double last = -1;
    bool sameOrder = true;
    for (qsizetype i = 0; i < strokes.size() && sameOrder; ++i) {
        shapes[i] = shapeOf(strokes[i]);
        const auto old = m_known.constFind(strokes[i].id);
        if (marker[i] || old == m_known.constEnd() || old->shape != shapes[i])
            continue;
        sameOrder = old->order > last;
        last = old->order;
        now.insert(strokes[i].id, *old);
    }
    if (!sameOrder) {
        now.clear();
        for (qsizetype i = 0; i < strokes.size(); ++i)
            shapes[i] = shapeOf(strokes[i]);
    }
    if (now.isEmpty()) {
        m_lines.clear();
    } else {
        for (auto it = m_known.cbegin(); it != m_known.cend(); ++it) {
            const auto kept = now.constFind(it.key());
            if (kept == now.constEnd())
                m_lines.remove(it->number);
        }
    }

    // New ones get a place in the order between those around them
    QHash<int, int> indexOf;
    last = 0;
    std::vector<InkLines::Point> points;
    for (qsizetype i = 0; i < strokes.size();) {
        const auto known = now.constFind(strokes[i].id);
        if (marker[i] || known != now.constEnd()) {
            if (known != now.constEnd()) {
                last = known->order;
                indexOf.insert(known->number, int(i));
            }
            ++i;
            continue;
        }
        qsizetype end = i;
        while (end < strokes.size() && (marker[end] || !now.contains(strokes[end].id)))
            ++end;
        const double next = end < strokes.size() ? now.value(strokes[end].id).order : last + double(end - i + 1);
        const double step = (next - last) / double(end - i + 1);
        if (step < 1e-6) {  // no room left between them: number them again
            m_known.clear();
            return linesOf(strokes);
        }
        for (; i < end; ++i) {
            last += step;
            if (marker[i] || now.contains(strokes[i].id))  // the same one twice
                continue;
            points.clear();
            for (const StrokePoint& point : strokes[i].points)
                points.push_back({point.pos.x(), point.pos.y()});
            const int number = m_lines.add(points.data(), points.size(), last);
            now.insert(strokes[i].id, {number, last, shapes[i]});
            indexOf.insert(number, int(i));
        }
    }
    m_known.swap(now);

    QVector<StrokeLineGroup> groups;
    for (const InkLines::Line& line : m_lines.lines()) {
        if (line.kind != InkLines::Writing && line.kind != InkLines::Math)
            continue;
        StrokeLineGroup group;
        for (const int number : line.strokes) {
            const int i = indexOf.value(number, -1);
            if (i < 0)
                continue;
            group.strokeIndices.append(i);
            group.boundingRect = group.boundingRect.united(strokes[i].boundingBox);
        }
        if (!group.strokeIndices.isEmpty())
            groups.append(group);
    }
    return groups;
}
