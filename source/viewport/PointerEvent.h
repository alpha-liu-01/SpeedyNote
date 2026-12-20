#pragma once

// ============================================================================
// PointerEvent - one press/move/release from a mouse, stylus or finger
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// InputRouter builds these from Qt events; DocumentViewport's tool dispatch
// (later the tool controllers) consumes them.
// ============================================================================

#include "ViewportCamera.h"  // PageHit

#include <QPointF>
#include <Qt>

/**
 * @brief Unified pointer event for all input types (Task 1.3.8).
 *
 * This abstracts mouse, tablet, and single-touch input into a common format.
 * Multi-touch gestures go to TouchGestureHandler instead.
 */
struct PointerEvent {
    enum Type { Press, Move, Release };
    enum Source { Mouse, Stylus, Touch, Unknown };

    Type type = Move;
    Source source = Unknown;

    QPointF viewportPos;      ///< Position in widget/viewport coordinates
    PageHit pageHit;          ///< Resolved page index + page-local coords

    // Pressure-sensitive input (mouse defaults to 1.0)
    qreal pressure = 1.0;     ///< 0.0 to 1.0
    qreal tiltX = 0;          ///< Stylus tilt X (-90 to 90 degrees)
    qreal tiltY = 0;          ///< Stylus tilt Y (-90 to 90 degrees)
    qreal rotation = 0;       ///< Stylus rotation (0 to 360 degrees)

    // Hardware state
    bool isEraser = false;    ///< True if using eraser end OR eraser button
    int stylusButtons = 0;    ///< Barrel button bitmask
    Qt::MouseButton button = Qt::NoButton;  ///< Button that caused press/release
    Qt::MouseButtons buttons = Qt::NoButton;  ///< Mouse/stylus buttons
    Qt::KeyboardModifiers modifiers = Qt::NoModifier;  ///< Keyboard modifiers (Ctrl, Shift, etc.)

    // Timestamp for velocity calculations
    qint64 timestamp = 0;
};
