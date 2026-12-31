#pragma once

// ============================================================================
// InkMesh - a layer's strokes as triangles (R3; in runs since R4 Task 4.1)
// ============================================================================
// Plain data, built on any thread; GpuCanvasRenderer uploads it.
//
// Strokes are grouped in runs, which are culled, drawn and replaced as one.
// After an edit only strokes in runs that changed are meshed again. Which those
// are is found by comparing the layer's strokes with the ones the mesh was made
// of, so it does not matter how the layer was edited.
// ============================================================================

#include "InkRibbon.h"
#include "../../strokes/VectorStroke.h"

#include <QHash>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QVector>
#include <qfloat16.h>

#include <algorithm>

class VectorLayer;

struct InkVertex {
    float centre[2];
    qfloat16 shape[4];   ///< Outward direction, half-width, side (see ink.vert)
    quint8 color[4];     ///< Premultiplied
};
static_assert(sizeof(InkVertex) == 20);

/// The same for GPUs that take no half floats (some with only OpenGL ES 2.0).
struct FloatInkVertex {
    float centre[2];
    float shape[4];
    quint8 color[4];
};
static_assert(sizeof(FloatInkVertex) == 28);

struct InkMesh {
    struct Run {
        int stroke = 0;            ///< First stroke, in the list the mesh is of
        int strokes = 0;
        quint32 first = 0;         ///< Vertices
        quint32 count = 0;
        QRectF bounds;             ///< Container units
        bool translucent = false;  ///< A single stroke
        QRectF points;             ///< Translucent only: where its points are
    };

    /// Strokes per run: how much an edit costs, and how finely ink is culled.
    static constexpr int kRunStrokes = 64;

    QVector<InkVertex> vertices;
    QVector<Run> runs;

    /// Meshes strokes [@p begin, @p end) of @p strokes into new runs.
    /// @p turned: in the colours of a light page that is shown dark (PaperLook).
    void append(const QVector<VectorStroke>& strokes, int begin, int end, qreal tolerance, bool turned = false);

    /// A ribbon that is no stroke, at the end of the last run or in a new one.
    /// @p translucent: the run blends as one, wherever its ribbons cross.
    void appendRibbon(const QVector<InkPoint>& ribbon, const QColor& color, bool newRun,
                      bool translucent);

    /// A piece of a ribbon as a strip, with a cap where the ribbon itself starts
    /// and ends. Pieces after each other make the same strip as the whole.
    static void appendRibbon(const InkPoint* ribbon, int count, const QColor& color, bool starts,
                             bool ends, QVector<InkVertex>& out);

    /// The layer's strokes without the @p excluded ones. Shares their points,
    /// which is also what lets keptRuns() compare by address: whoever edits a
    /// stroke then gets points of their own.
    static QVector<VectorStroke> strokesOf(const VectorLayer& layer,
                                           const QSet<QString>* excluded);

    /**
     * @brief Which of @p runs, made of @p before, still show part of @p now.
     * @return For each index into @p now, the run that starts there and has
     *         exactly the strokes from there on, or -1.
     */
    template <typename AnyRun>
    static QVector<int> keptRuns(const QVector<AnyRun>& runs, const QVector<VectorStroke>& before,
                                 const QVector<VectorStroke>& now)
    {
        QVector<int> kept(now.size(), -1);
        const auto same = [&](const AnyRun& run, int at) {
            if (at < 0 || at + run.strokes > now.size()) {
                return false;
            }
            for (int i = 0; i < run.strokes; ++i) {
                if (!sameStroke(before.at(run.stroke + i), now.at(at + i))) {
                    return false;
                }
            }
            return true;
        };
        // Up to the first difference everything is where it was. Mostly that is
        // all, because strokes are added at the end.
        int r = 0;
        while (r < runs.size() && same(runs.at(r), runs.at(r).stroke)) {
            kept[runs.at(r).stroke] = r;
            ++r;
        }
        if (r == runs.size()) {
            return kept;
        }
        QHash<const StrokePoint*, int> places;
        places.reserve(now.size() - runs.at(r).stroke);
        for (int i = int(now.size()) - 1; i >= std::min<int>(runs.at(r).stroke, now.size()); --i) {
            places.insert(now.at(i).points.constData(), i);
        }
        for (; r < runs.size(); ++r) {
            const int at = places.value(before.at(runs.at(r).stroke).points.constData(), -1);
            if (same(runs.at(r), at)) {
                kept[at] = r;
            }
        }
        return kept;
    }

private:
    static bool sameStroke(const VectorStroke& a, const VectorStroke& b)
    {
        return a.points.constData() == b.points.constData() && a.points.size() == b.points.size()
            && a.color == b.color && a.baseThickness == b.baseThickness;
    }
};
