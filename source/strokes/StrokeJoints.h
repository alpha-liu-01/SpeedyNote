#pragma once

// ============================================================================
// StrokeJoints - where an edgeless canvas cut a stroke at the border of a tile
// ============================================================================
// Each tile keeps the pieces of the strokes in it. Both sides of a cut have the
// same joint and share the two points across it, so tools can follow a stroke
// from any of its pieces (see StrokeTiles).
//
// Most strokes have none, which takes a pointer.
// ============================================================================

#include <QSharedData>
#include <QString>

class StrokeJoints {
public:
    StrokeJoints() = default;
    StrokeJoints(const QString& start, const QString& end)
    {
        if (!start.isEmpty() || !end.isEmpty()) {
            d = new Data;
            d->start = start;
            d->end = end;
        }
    }

    /// The stroke goes on in another piece before its first point.
    QString start() const { return d ? d->start : QString(); }
    /// The stroke goes on in another piece after its last point.
    QString end() const { return d ? d->end : QString(); }
    bool isEmpty() const { return !d; }

    /// Those of a part of the piece that has only one of the ends, or none.
    StrokeJoints kept(bool keepStart, bool keepEnd) const
    {
        if (!d || (keepStart && keepEnd)) {
            return *this;
        }
        return StrokeJoints(keepStart ? d->start : QString(), keepEnd ? d->end : QString());
    }

private:
    struct Data : QSharedData {
        QString start, end;
    };
    QExplicitlySharedDataPointer<Data> d;
};
