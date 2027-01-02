#pragma once

// ============================================================================
// StrokeWas - where the points of a tidied stroke were when it was written
// ============================================================================
// "Tidy up" only moves points: each one is still there, with its pressure and its time.
// So the ink as it was written is a list of places, one for each point. It goes wherever
// the stroke goes, and is moved, cut and turned with it. "Back to my ink" makes the
// stroke of it again, with the id kept here (docs/FORMAT_V4.md).
//
// When that was is kept as well: of the same ink, tidied on two devices, all of them keep
// the later one (StrokeMerge).
//
// On a canvas a stroke is cut at the tiles, before and after it was tidied, and not in the
// same places. So each piece knows the ids of all pieces the ink had, and how many points
// there are in all: if some are gone, it can't be the same stroke any more.
// ============================================================================

#include "StrokePart.h"

#include <QExplicitlySharedDataPointer>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointF>
#include <QSharedData>
#include <QString>
#include <QVector>

class StrokeWas {
public:
    /// One piece of the ink on a canvas, or all of it
    struct Piece {
        QString id;
        StrokePart part;  ///< It was what is left of another one
    };
    using Pieces = QVector<Piece>;

    StrokeWas() = default;
    StrokeWas(const QString& id, const QVector<QPointF>& at, qint64 made, const StrokePart& part = {})
    {
        if (!id.isEmpty() && !at.isEmpty()) {
            d = new Data;
            d->id = id;
            d->at = at;
            d->made = made;
            d->part = part;
        }
    }

    bool isEmpty() const { return !d; }
    /// The one the stroke gets back
    QString id() const { return d ? d->id : QString(); }
    QVector<QPointF> at() const { return d ? d->at : QVector<QPointF>(); }

    /// Milliseconds since 1970. The same for all pieces of a stroke
    qint64 made() const { return d ? d->made : 0; }

    /// It was what is left of another one
    StrokePart partOf() const { return d ? d->part : StrokePart(); }

    /// On a canvas, if there are several. In the order of writing
    Pieces pieces() const { return d ? d->pieces : Pieces(); }
    /// At least one, if there is any ink
    Pieces all() const { return !d ? Pieces() : d->pieces.isEmpty() ? Pieces{{d->id, d->part}} : d->pieces; }
    /// Points of all pieces together. 0: this is all
    qsizetype points() const { return d ? d->points : 0; }
    StrokeWas withPieces(const Pieces& pieces, qsizetype allPoints) const
    {
        StrokeWas copy(id(), at(), made(), partOf());
        if (copy.d) {
            copy.d->pieces = pieces;
            copy.d->points = allPoints;
        }
        return copy;
    }

    template <typename Map>
    StrokeWas mapped(Map map) const
    {
        QVector<QPointF> now = at();
        for (QPointF& point : now) {
            point = map(point);
        }
        return StrokeWas(id(), now, made(), partOf()).withPieces(pieces(), points());
    }
    StrokeWas withId(const QString& id) const { return StrokeWas(id, at(), made(), partOf()).withPieces({}, points()); }

    QJsonObject toJson() const
    {
        QJsonArray places;
        for (const QPointF& point : at()) {
            places.append(point.x());
            places.append(point.y());
        }
        QJsonObject json{{QStringLiteral("id"), id()}, {QStringLiteral("at"), places}, {QStringLiteral("made"), made()}};
        write(partOf(), id(), json);
        if (points() > 0) {
            json[QStringLiteral("points")] = points();
        }
        if (!pieces().isEmpty()) {
            json[QStringLiteral("pieces")] = toJson(pieces());
        }
        return json;
    }
    static StrokeWas fromJson(const QJsonObject& json)
    {
        const QJsonArray places = json.value(QLatin1String("at")).toArray();
        QVector<QPointF> at;
        at.reserve(places.size() / 2);
        for (qsizetype i = 0; i + 1 < places.size(); i += 2) {
            at.append({places[i].toDouble(), places[i + 1].toDouble()});
        }
        const QString id = json.value(QLatin1String("id")).toString();
        return StrokeWas(id, at, json.value(QLatin1String("made")).toInteger(),
                         partIn(json, id))
            .withPieces(piecesIn(json.value(QLatin1String("pieces")).toArray()), json.value(QLatin1String("points")).toInteger());
    }

    static QJsonArray toJson(const Pieces& pieces)
    {
        QJsonArray all;
        for (const Piece& piece : pieces) {
            QJsonObject one{{QStringLiteral("id"), piece.id}};
            write(piece.part, piece.id, one);
            all.append(one);
        }
        return all;
    }
    static Pieces piecesIn(const QJsonArray& json)
    {
        Pieces all;
        for (const auto& value : json) {
            const QJsonObject one = value.toObject();
            const QString id = one.value(QLatin1String("id")).toString();
            all.append({id, partIn(one, id)});
        }
        return all;
    }

private:
    static void write(const StrokePart& part, const QString& id, QJsonObject& json)
    {
        if (part.isOf(id)) {
            json[QStringLiteral("part_of")] = part.of();
            json[QStringLiteral("part")] = QJsonArray{part.from(), part.to()};
        }
    }
    static StrokePart partIn(const QJsonObject& json, const QString& id)
    {
        const QJsonArray part = json.value(QLatin1String("part")).toArray();
        return part.size() == 2 && !id.isEmpty() ? StrokePart(id, json.value(QLatin1String("part_of")).toString(), part.at(0).toDouble(), part.at(1).toDouble()) : StrokePart();
    }

    struct Data : QSharedData {
        QString id;
        QVector<QPointF> at;
        qint64 made = 0;
        StrokePart part;
        Pieces pieces;
        qsizetype points = 0;
    };
    QExplicitlySharedDataPointer<Data> d;  ///< Few strokes have it
};
