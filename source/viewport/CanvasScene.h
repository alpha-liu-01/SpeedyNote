#pragma once

// ============================================================================
// CanvasScene - what one frame of the canvas shows (R1 Q1.2)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// DocumentViewport builds one per paint from the camera, the document and the
// tools' state; a CanvasRenderer draws it. Pure data that refers to content
// (pages, pixmaps, stroke sets) instead of copying it: everything referenced
// must stay alive until the frame is drawn, and the viewport clears the scene
// right after so no reference outlives its frame.
//
// One scene object is reused across frames, so its vectors keep their
// capacity and steady-state frames do not allocate for them.
// ============================================================================

#include "CanvasContainer.h"
#include "CanvasOverlay.h"
#include "ViewportCamera.h"  // PageHit
#include "../core/DarkPaper.h"
#include "../core/Page.h"
#include "../core/PageBackground.h"
#include "../layers/VectorLayer.h"
#include "../pdf/PdfTileCache.h"

#include <QColor>
#include <QFont>
#include <QPixmap>
#include <QRect>
#include <QSet>
#include <QHash>
#include <QSize>
#include <QString>
#include <QTransform>
#include <QVector>

class InsertedObject;

/// A container as the renderer needs it: what to draw and how.
struct SceneContainer {
    CanvasContainer container;

    /// Stroke-cache tier for this container's layers, and the focus rect
    /// (container-local) for the Focus tier. Same for every layer: they share
    /// size and origin.
    VectorLayer::RenderTier tier = VectorLayer::RenderTier::Capped;
    QRectF focusRect;

    /// Id of a text box being edited inline in this container: drawn without
    /// its text (the editor widget shows it). Empty if none.
    QString suppressedTextObjectId;

    /// Of the page or tile, also while it is loaded: its ink is shown in other colours
    PaperLook look;

    // ----- Paged only -----
    QColor paperColor;   ///< As it is shown
    /// Set while the page is still being loaded (container.content is null):
    /// its size, to show its paper. Only with a ContentLoader.
    QSizeF pendingSize;
    /// Layer whose strokes are lasso-selected (drawn by the selection overlay,
    /// so excluded here), or -1.
    int lassoLayer = -1;
    /// PDF background, planned by the PdfTileCache at scene build.
    bool hasPdfPlan = false;
    PdfTileCache::DrawPlan pdfPlan;
    qreal pdfDeviceScale = 1.0;   ///< Page-local device pixels per logical pixel
    /// Container-local overlays (text selection, search matches), drawn after
    /// the content and before the page border: [overlayBegin, overlayEnd) in
    /// CanvasScene::containerOverlays.
    int overlayBegin = 0;
    int overlayEnd = 0;

    // ----- Edgeless only -----
    /// The tile is inside the visible range, so its background is drawn.
    /// Tiles in the margin only contribute strokes and objects that reach in.
    bool drawBackground = false;
};

/// Viewport-wide edgeless settings the tile passes need.
struct EdgelessSceneInfo {
    // Background for tile coordinates with no tile yet, as it is shown
    QColor defaultBackgroundColor;
    PageBackground::Style defaultBackground;
    /// Visibility of each document layer; objects with affinity K are tied to
    /// layer K + 1 (affinity -1 to layer 0). Out of range = visible.
    QVector<bool> layerVisible;
    /// Lasso-selected strokes are excluded on this layer index.
    int lassoLayer = -1;
    /// Objects outside this document rect are skipped.
    QRectF objectCullRect;
};

/// A frame drawn from a cached pixmap instead of the content (gestures,
/// selection transform, object drag).
struct SnapshotFrame {
    enum class Fill {
        None,     ///< The pixmap covers the viewport
        All,      ///< Clear the whole viewport first (scaled frame)
        Around,   ///< Clear only what the target rect leaves exposed (shifted frame)
    };

    const QPixmap* pixmap = nullptr;  ///< Not owned
    Fill fill = Fill::None;
    /// Logical target. Fill::Around draws 1:1 at its top-left; otherwise the
    /// whole pixmap is scaled into it.
    QRectF target;
    /// Fill::Around: a second one, over the first, 1:1 at this place.
    const QPixmap* beside = nullptr;  ///< Not owned
    QPointF besideAt;

    bool active() const { return pixmap != nullptr; }
};

/// The stroke being drawn: from the live-stroke cache, or the stroke itself for a
/// renderer that takes overlays as geometry (CanvasRenderer::wantsOverlayPixmaps).
struct LiveStroke {
    const VectorStroke* stroke = nullptr;  ///< Not owned; alive for the frame
    QTransform toViewport;                 ///< From its points to logical pixels
    /// Near its points: where the page or tile begins that it was started on.
    QPointF base;

    const QPixmap* cache = nullptr;  ///< Viewport-sized; not owned
    qreal opacity = 1.0;             ///< Stroke alpha, applied once at blit
    /// End cap: a disc at the newest point, drawn in the cache's own mapping.
    bool hasEndCap = false;
    QTransform endCapTransform;
    QPointF endCapCentre;
    qreal endCapRadius = 0.0;
    QColor endCapColor;

    bool turned = false;  ///< `stroke` is shown in other colours (PaperLook)

    bool active() const { return cache || stroke; }
};

/// A canvas from far away, see CanvasMap: later ones cover the ones before.
struct MapScene {
    struct Piece {
        QRectF area;  ///< In the document
        QPixmap picture;
        QRectF part{0, 0, 1, 1};  ///< Of the picture
        /// Others of the same area, from before: until the GPU has this one
        QVector<Piece> instead;
        /// It has all that is there, and the GPU has had some frames to get it.
        bool settled = false;
    };
    QColor paper;
    /// In Mode::Edgeless they are below everything else, for tiles that are being read. Or
    /// the other way around, if this is on: there are no pictures yet of the tiles.
    QVector<Piece> pieces;
    bool withTiles = false;
};

struct CanvasScene {
    enum class Mode { Empty, Paged, Edgeless, Map };

    // ----- Frame -----
    Mode mode = Mode::Empty;
    QRect viewportRect;          ///< Logical, (0, 0, width, height)
    QRect dirtyRect;             ///< Logical damaged area
    bool partial = false;        ///< Only dirtyRect needs drawing
    bool severalViews = false;   ///< Others show the notebook too, maybe with another zoom
    qreal zoom = 1.0;
    /// Layers that this view shows or hides unlike the notebook: by id on a canvas, by name on pages
    QHash<QString, bool> layersShown;
    bool shows(const VectorLayer& layer) const
    {
        return layersShown.isEmpty() ? layer.visible : layersShown.value(mode == Mode::Edgeless ? layer.id : layer.name, layer.visible);
    }
    QPointF pan;
    qreal devicePixelRatio = 1.0;
    DarkMode darkMode;
    QColor backgroundColor;
    QFont font;                  ///< The widget's font
    QString emptyText;           ///< Mode::Empty placeholder

    // ----- Snapshot path -----
    SnapshotFrame snapshot;

    // ----- Content (normal path) -----
    QVector<SceneContainer> containers;
    /// Lasso-selected stroke ids, excluded from their source layer.
    QSet<QString> lassoExcludedIds;
    /// Selected objects left out while a drag background is captured, or while
    /// they are among viewportOverlays: by id for pages, by identity for tiles
    /// (as the two paths always did).
    bool excludeSelectedObjects = false;
    QSet<QString> excludedObjectIds;
    QSet<const InsertedObject*> excludedObjects;
    EdgelessSceneInfo edgeless;
    MapScene map;
    /// Containers in view that are still being loaded.
    int pendingContainers = 0;
    /// Not in view, but a pan may show them next: worth preparing. Loaded,
    /// most likely first.
    QVector<const Page*> upcoming;
    /// The same for PDF images: those in the cache, most likely first. Only with
    /// a ContentLoader.
    QVector<QPixmap> upcomingPdf;

    // ----- Overlays -----
    OverlayList containerOverlays;  ///< Container-local, see SceneContainer
    OverlayList documentOverlays;   ///< Document coordinates, after all containers
    LiveStroke liveStroke;
    OverlayList viewportOverlays;   ///< Viewport pixels, last

    /// Drop every reference and per-frame value, keeping vector capacity.
    void reset()
    {
        mode = Mode::Empty;
        partial = false;
        emptyText.clear();
        snapshot = SnapshotFrame();
        containers.clear();
        lassoExcludedIds.clear();
        excludeSelectedObjects = false;
        excludedObjectIds.clear();
        excludedObjects.clear();
        edgeless = EdgelessSceneInfo();
        map.pieces.clear();
        map.withTiles = false;
        pendingContainers = 0;
        upcoming.clear();
        upcomingPdf.clear();
        containerOverlays.clear();
        documentOverlays.clear();
        liveStroke = LiveStroke();
        viewportOverlays.clear();
    }
};
