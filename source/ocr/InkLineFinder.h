#pragma once

// ============================================================================
// InkLineFinder - InkLines for the strokes of a page
// ============================================================================
// Remembers the strokes it saw last. If only some were added or taken away since,
// only what is around them is looked at again.
//
// For now it stands next to the old way (OcrLineGrouper.h) and is only used if
// isOn(): SPEEDYNOTE_INK_LINES=1, or "ocr/inkLines" in the settings file.
// ============================================================================

#include "InkLines.h"
#include "OcrLineGrouper.h"

#include <QHash>
#include <QString>
#include <QVector>

#include <memory>

class InkLineFinder {
public:
    static bool isOn();
    /// Null if it isn't in this build, or broken
    static std::shared_ptr<const InkLines::Model> model();

    InkLineFinder() : m_lines(model()) {}

    /// Writing and math as lines, the first written first. Markers, rulings and
    /// drawings are left out. The strokes are in the order in which they were written
    QVector<StrokeLineGroup> linesOf(const QVector<VectorStroke>& strokes);

    /// Strokes of a marker that lie over other ink. They have nothing to do with lines
    static QVector<bool> markersIn(const QVector<VectorStroke>& strokes);

    const InkLines& lines() const { return m_lines; }

private:
    struct Known {
        int number;       ///< in InkLines, -1 if it couldn't use the stroke
        double order;
        quint64 shape;
    };
    InkLines m_lines;
    QHash<QString, Known> m_known;
};
