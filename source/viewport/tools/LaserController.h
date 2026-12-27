#pragma once

// ============================================================================
// LaserController - the laser pointer (alpha3 6.4, F7)
// ============================================================================
// Shows others where to look: a line that glows and goes away by itself. As long as
// the user keeps going everything stays, so that one thing can be circled and another
// underlined. Some time after the last line all of it fades.
//
// Nothing of it is part of the notebook: not saved, not in the undo history, and it
// works in notebooks that can't be changed. Nothing is drawn, and no timer runs, when
// nothing glows.
//
// It knows its colour (Kit::Laser) and the canvas, nothing else. Its lines are strokes
// of the pen, so that they are as smooth, but no layer ever has them.
// ============================================================================

#include "DotCursor.h"
#include "ToolController.h"
#include "../../strokes/VectorStroke.h"

#include <QTimer>

class LaserController final : public ToolController {
public:
    explicit LaserController(ViewportServices& services);

    void deactivate(ToolType from, ToolType to) override;

    void press(const PointerEvent& pe) override;
    void move(const PointerEvent& pe) override;
    void release(const PointerEvent& pe) override;

    /// One finger draws, two still move the page.
    bool takesFinger() const override { return true; }
    void abandon() override;
    /// Also beside the pages, where other tools move the view
    bool claimsOffPagePress(const PointerEvent&) const override { return true; }

    void contributeOverlays(OverlayList& out, OverlaySlot slot) override;
    void updateCursor() override;

    QColor color() const { return m_color; }
    void setColor(const QColor& color);

    bool glows() const { return !m_lines.isEmpty(); }
    /// At once, for a view that is hidden or gets another notebook.
    void clear();

private:
    void add(const QPointF& at);
    void end();
    void tick();
    void repaint(const QRectF& documentRect);
    QRectF bounds() const;

    // ----- Look, in pixels of the view whatever the zoom -----
    static constexpr qreal kWidth = 4.0;
    static constexpr qreal kDot = 9.0;  ///< Where it points, and the cursor
    // ----- Time, ms -----
    static constexpr qint64 kStays = 1500;
    static constexpr qint64 kFades = 400;
    /// The oldest go beyond this, half a minute of quick circles, so that a frame
    /// never takes long however long someone goes on.
    static constexpr int kMostPoints = 4000;
    /// Pixels between points, as for the pen
    static constexpr qreal kPointDistance = 1.5;
    /// Where they are further apart, points on the curve are put in between
    static constexpr qreal kWideGap = 24.0;
    /// A finger that has drawn less than this when a second one lands was the first
    /// of two that move the page.
    static constexpr qreal kMeantPixels = 24.0;

    QColor m_color = Qt::red;
    DotCursor m_cursor;

    QVector<VectorStroke> m_lines;  ///< Relative to m_origin, in document units
    QPointF m_origin;               ///< Floats are exact only near 0
    qreal m_thickness = 0.0;        ///< Of all lines, only for their shape
    quint64 m_drawn = 0;            ///< Lines so far, which gives each its id
    int m_points = 0;               ///< In all lines
    QVector<QPointF> m_last;        ///< Up to three points as they came, the curve's end
    bool m_pressed = false;
    qint64 m_ended = 0;          ///< The last line, InputSystem's clock
    qreal m_strength = 1.0;      ///< Less than 1 while it fades
    QTimer m_timer;              ///< Only while something glows that isn't being drawn

    friend class PenToolsTests;
};
