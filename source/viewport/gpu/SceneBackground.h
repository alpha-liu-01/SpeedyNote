#pragma once

// ============================================================================
// SceneBackground - what lies under a scene's ink, as rects, lines and images
// ============================================================================
// What GpuCanvasRenderer draws there (R3), kept apart from how. Paper templates
// come from PageBackground, item by item. All functions are O(visible).
// ============================================================================

#include "../../core/PageBackground.h"

#include <QColor>
#include <QImage>
#include <QPixmap>
#include <QRect>
#include <QRectF>
#include <QVector>

#include <memory>

struct CanvasScene;
struct SceneContainer;

struct SolidRect {
    QRectF rect;   ///< Viewport coordinates, logical pixels
    QColor color;
    /// Paper only: opaque images hide it, except along its edges.
    bool hidden = false;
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

/// The container's paper template, or null if it shows none.
std::shared_ptr<const PageBackground> templateOf(const CanvasScene& scene,
                                                 const SceneContainer& sc);

/// The visible part of the container, in its own coordinates.
QRectF visiblePart(const CanvasScene& scene, const SceneContainer& sc);

/// Whether appendSolids() can draw @p item: upright lines and rectangles.
bool isSolid(const PageBackground::Item& item);
void appendSolids(const CanvasScene& scene, const SceneContainer& sc,
                  const PageBackground::Item& item, QVector<SolidRect>& out);

/// Whether PageBackground::paintOne() draws @p item, for a texture.
bool isPainted(const PageBackground::Item& item);

/// An Image item.
void appendPictures(const CanvasScene& scene, const SceneContainer& sc,
                    const PageBackground::Item& item, QVector<SceneImage>& out);

/// PDF tiles, in drawing order.
void appendPdf(const CanvasScene& scene, QVector<SceneImage>& out);

/// Page borders; drawn after the content.
void appendBorders(const CanvasScene& scene, QVector<SolidRect>& out);

/// The Mode::Empty message, drawn by QPainter. @p target receives where it
/// goes (logical pixels). Null if there is no text.
QImage emptySceneImage(const CanvasScene& scene, QRectF* target);

} // namespace SceneBackground
