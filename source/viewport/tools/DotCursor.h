#pragma once

// ============================================================================
// DotCursor - a cursor that shows what the tool will draw (alpha3 6.3, #361)
// ============================================================================

#include <QColor>
#include <QCursor>

/// A dot of the size and colour the tool draws with, instead of an arrow. It has a
/// thin outline, light around dark colours and dark around light ones, so it can be
/// seen on any paper.
class DotCursor {
public:
    /// @p diameter in logical pixels. Smaller and larger ones than a cursor can
    /// well be are shown as the smallest and largest.
    /// Made anew only if something has changed.
    const QCursor& get(const QColor& color, qreal diameter, qreal dpr);

    static constexpr qreal kSmallest = 4.0;
    static constexpr qreal kLargest = 128.0;

private:
    QColor m_color;
    qreal m_diameter = 0.0;
    qreal m_dpr = 0.0;
    QCursor m_cursor;
};
