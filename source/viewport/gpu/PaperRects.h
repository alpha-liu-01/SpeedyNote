#pragma once

// ============================================================================
// PaperRects - the solid rectangles under a scene's content (R3 Task 4.3)
// ============================================================================
// Shared by both GPU renderers, so they differ in how they draw and not in
// what. Lines, grids and page images follow in R3.5; R4.3 replaces this with
// the renderer-neutral PageBackground primitives.
// ============================================================================

#include <QColor>
#include <QImage>
#include <QRectF>
#include <QVector>

struct CanvasScene;

struct SolidRect {
    QRectF rect;   ///< Viewport coordinates, logical pixels
    QColor color;
};

/// Page paper and borders, or the visible edgeless tiles' backgrounds, in
/// drawing order. O(visible containers).
void appendPaperRects(const CanvasScene& scene, QVector<SolidRect>& out);

/// The Mode::Empty message, drawn by QPainter. @p target receives where it
/// goes (logical pixels). Null if there is no text.
QImage emptySceneImage(const CanvasScene& scene, QRectF* target);
