#pragma once

// ============================================================================
// StrokePart - which part of which stroke is left after erasing
// ============================================================================
// Erasing a part of a stroke replaces it by new ones. If two devices erase
// different parts of the same stroke, neither has the whole one any more, and only
// this tells which part both still have.
//
// `from` and `to` count along the points of the original stroke: 2.25 is a quarter
// of the way from point 2 to point 3. A part of a part names the original as well.
//
// It is about the shape, so it doesn't hold for a copy, or for a stroke that was
// moved: those get another id, and the part belongs to one id only.
// ============================================================================

#include <QSharedData>
#include <QString>

class StrokePart {
public:
    StrokePart() = default;
    /// The stroke @p id is this part of the stroke @p of.
    StrokePart(const QString& id, const QString& of, double from, double to) : d(new Data)
    {
        d->id = id;
        d->of = of;
        d->from = from;
        d->to = to;
    }

    bool isOf(const QString& strokeId) const { return d && d->id == strokeId; }
    QString of() const { return d ? d->of : QString(); }
    double from() const { return d ? d->from : 0.0; }
    double to() const { return d ? d->to : 0.0; }

private:
    struct Data : QSharedData {
        QString id, of;
        double from = 0.0, to = 0.0;
    };
    QExplicitlySharedDataPointer<Data> d;  ///< Few strokes have it
};
