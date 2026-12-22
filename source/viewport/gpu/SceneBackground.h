#pragma once

// ============================================================================
// SceneBackground - what lies under a scene's ink, as rects, lines and images
// ============================================================================
// What GpuCanvasRenderer draws there (R3), kept apart from how. R4.3 replaces the paper and pattern part with the renderer-neutral
// PageBackground primitives. All functions are O(visible containers).
// ============================================================================

#include <QColor>
#include <QImage>
#include <QLineF>
#include <QPixmap>
#include <QRect>
#include <QRectF>
#include <QVector>

struct CanvasScene;
struct SceneContainer;

struct SolidRect {
    QRectF rect;   ///< Viewport coordinates, logical pixels
    QColor color;
    /// Paper only: opaque images hide it, except along its edges.
    bool hidden = false;
};

/// A ruled or grid line, one logical pixel wide at every zoom.
struct PatternLine {
    QLineF line;   ///< Viewport coordinates, logical pixels
    QColor color;
};

struct SceneImage {
    QPixmap pixmap;
    QRectF target;  ///< Device pixels
    QRectF source;  ///< Part of the pixmap, 0..1
};

namespace SceneBackground {

/// Where a container's origin goes, in device pixels. Snapped to whole pixels,
/// so PDF tiles stay sharp and ink cannot drift against them: page by page, or
/// for edgeless the whole canvas at once (tiles must not shift against each
/// other, strokes run across them).
QPointF originPx(const CanvasScene& scene, const SceneContainer& sc);

/// Where a container's content goes, in whole device pixels: neighbouring tiles
/// share every edge, so each pixel belongs to one of them.
QRect contentPx(const CanvasScene& scene, const SceneContainer& sc);

/// Page paper, or the visible edgeless tiles' backgrounds.
void appendPaper(const CanvasScene& scene, QVector<SolidRect>& out);

/// Lines and grids, only the ones in view.
void appendPattern(const CanvasScene& scene, QVector<PatternLine>& out);

/// PDF tiles and custom page images, in drawing order.
void appendImages(const CanvasScene& scene, QVector<SceneImage>& out);

/// Page borders; drawn after the content.
void appendBorders(const CanvasScene& scene, QVector<SolidRect>& out);

/// The Mode::Empty message, drawn by QPainter. @p target receives where it
/// goes (logical pixels). Null if there is no text.
QImage emptySceneImage(const CanvasScene& scene, QRectF* target);

} // namespace SceneBackground
