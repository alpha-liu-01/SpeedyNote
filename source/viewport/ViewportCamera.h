#pragma once

// ============================================================================
// ViewportCamera - zoom, pan, page layout and the transforms between them
// ============================================================================
// Part of the R1 split of DocumentViewport (Phase 1). A plain class with no
// QObject and no widget: DocumentViewport owns one, forwards its public view
// API to it and emits the signals from the results the camera returns.
//
// Coordinate spaces:
//   viewport  - logical widget pixels, origin at the widget's top-left
//   document  - the paged layout (pages stacked, gaps between them) or the
//               edgeless canvas; viewportPt = (docPt - pan) * zoom
//   page      - page-local, origin at the page's top-left
//
// The paged layout is a prefix array of page tops (m_pageY), built from page
// sizes the document keeps as metadata, so no page is ever loaded to lay out.
// Every per-frame and per-event query is O(1) or O(log N). Only a structural
// change rebuilds, and the incremental entry points (pagesInserted,
// pagesRemoved, pageSizeChanged) rebuild only the affected suffix. Edgeless
// documents have no layout: transforms only.
// ============================================================================

#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QTransform>
#include <QVector>

#include <functional>

class Document;
struct CanvasContainer;

/**
 * @brief Layout mode for page arrangement.
 */
enum class LayoutMode {
    SingleColumn,   ///< Vertical scroll, 1 page wide (default)
    TwoColumn       ///< Vertical scroll, 2 pages side-by-side
    // Future: Grid, Horizontal, etc.
};

/**
 * @brief Result of viewport-to-page coordinate conversion.
 */
struct PageHit {
    int pageIndex = -1;     ///< Page index, or -1 if no page hit
    QPointF pagePoint;      ///< Point in page-local coordinates

    bool valid() const { return pageIndex >= 0; }
};

/**
 * @brief Scroll-bar positions, each in [0, 1].
 */
struct ScrollFractions {
    qreal horizontal = 0.0;
    qreal vertical = 0.0;
};

/**
 * @brief The math of a deferred zoom or pan gesture.
 *
 * While a gesture runs the camera does not move: the host shows a snapshot
 * of the frame taken at the start, placed by gestureFrameRect(), and only
 * applyGesture() at the end changes zoom and pan. (The snapshot itself stays
 * with the host until the renderer owns cached frames.)
 */
struct ViewGesture {
    enum Type { None, Zoom, Pan };
    Type type = None;
    qreal startZoom = 1.0;      ///< Camera zoom at the start
    QPointF startPan;           ///< Camera pan at the start
    qreal targetZoom = 1.0;     ///< Accumulated pinch zoom, within the zoom limits
    QPointF targetPan;          ///< Start pan plus the accumulated pan
    QPointF zoomCenter;         ///< Latest zoom centre, viewport coordinates
    QPointF initialCentroid;    ///< Zoom only: the centre at the start (pinches pan with it)

    bool active() const { return type != None; }
};

class ViewportCamera {
public:
    /// CUSTOMIZABLE: Minimum zoom level (power user setting, range: 0.05-0.5)
    static constexpr qreal MIN_ZOOM = 0.1;   // 10%
    /// CUSTOMIZABLE: Maximum zoom level (power user setting, range: 5.0-20.0)
    static constexpr qreal MAX_ZOOM = 10.0;  // 1000%

    // ===== Document and viewport =====

    /// Binds a document (or none) and marks the layout dirty. Zoom and pan
    /// are left alone: the host decides the new document's initial view.
    /// The camera never owns the document.
    void setDocument(const Document* doc);
    const Document* document() const { return m_document; }

    /// The viewport size is read on demand from the host rather than pushed:
    /// a hidden widget's size changes without a resize event until it is
    /// shown, and the camera must never see a stale size.
    void setViewportSizeSource(std::function<QSizeF()> source);
    /// Fixed size (tests, offscreen use). Replaces any size source.
    void setViewportSize(QSizeF logicalSize);
    QSizeF viewportSize() const;

    // ===== Zoom and pan =====

    qreal zoom() const { return m_zoom; }
    QPointF pan() const { return m_pan; }

    /// Raw setters: no clamping (the host applies its own zoom limits, which
    /// depend on the document mode). Call clampPan() where bounds apply.
    void setZoom(qreal zoom) { m_zoom = zoom; }
    void setPan(QPointF pan) { m_pan = pan; }
    void setPanX(qreal x) { m_pan.setX(x); }
    void setPanY(qreal y) { m_pan.setY(y); }

    /**
     * @brief Zoom to @p newZoom keeping the document point under
     *        @p viewportPt fixed, then clamp the pan.
     * @return false if @p newZoom equals the current zoom (nothing changed).
     */
    bool zoomAt(qreal newZoom, QPointF viewportPt);

    /// Clamps the pan so content stays reachable: up to half a viewport of
    /// overscroll on each side. Paged documents only; edgeless is unbounded,
    /// and an empty or missing document pins the pan to the origin.
    void clampPan();

    /**
     * @brief Centres narrow content horizontally, or pulls a wide layout's
     *        pan back so no empty space shows beside it. Paged only.
     * @return true if the host should emit a pan change. (The centring case
     *         always reports a change, as the viewport did before the split.)
     */
    bool recenterHorizontally();

    /// Keeps the document point that was at the centre of a viewport of
    /// @p oldSize at the centre of the current viewport, then clamps.
    void keepCenterAcrossResize(QSizeF oldSize);

    // ===== Layout (paged; edgeless has none) =====

    LayoutMode layoutMode() const { return m_layoutMode; }
    /// Sets the mode and invalidates the layout. @return true if it changed.
    bool setLayoutMode(LayoutMode mode);

    int pageGap() const { return m_pageGap; }
    /// Sets the gap (negative values become 0) and invalidates the layout.
    /// @return true if it changed.
    bool setPageGap(int gap);

    bool autoLayoutEnabled() const { return m_autoLayoutEnabled; }
    void setAutoLayoutEnabled(bool enabled) { m_autoLayoutEnabled = enabled; }
    /**
     * @brief The layout auto-layout wants for the current width and zoom.
     * @return The target mode, or the current mode when auto-layout is off,
     *         the document is edgeless or empty, or nothing should change.
     *         Two columns are chosen when two first-page widths plus the gap
     *         fit the viewport.
     */
    LayoutMode autoLayoutTarget() const;

    /// Structural change of unknown extent: the next query rebuilds it all.
    void invalidateLayout() { m_layoutDirty = true; }
    /**
     * @brief Pages before @p firstChangedPage are unchanged; the next query
     *        rebuilds only from there on.
     *
     * Covers a resized page (its index), inserted pages (the first inserted
     * index) and removed pages (the index the first removed page had). Call
     * it after the document has changed. Appending a page rebuilds one row.
     */
    void invalidateLayoutFrom(int firstChangedPage);

    QPointF pagePosition(int pageIndex) const;
    QRectF pageRect(int pageIndex) const;

    /**
     * @brief Extra document height below the last page, in viewport pixels.
     *
     * The host reserves this for its add-page button. It is applied only to
     * a non-empty paged document and divided by the zoom, so the band is the
     * same size on screen at every zoom.
     */
    void setTrailingBandPixels(qreal px) { m_trailingBandPx = px; }
    /// The trailing band in document units (0 when it does not apply).
    qreal trailingBand() const;

    /// Size of the scrollable content: the page layout plus the trailing
    /// band, or the edgeless canvas's current size.
    QSizeF contentSize() const;

    /// Normalized top of @p pageIndex in the scroll track, -1 when there is
    /// no paged layout. Uses the layout height without the trailing band, so
    /// it does not move with the zoom.
    qreal pageTrackFraction(int pageIndex) const;

    /// Page containing @p documentPt, or -1 (gaps and outside). O(log N).
    int pageAtPoint(QPointF documentPt) const;
    /// Page whose centre is vertically nearest to @p documentY; ties go to
    /// the lower index. O(log N). -1 for edgeless or empty documents.
    int pageWithNearestCenterY(qreal documentY) const;
    /// Page nearest to @p documentPt (the containing page if any). O(log N).
    int nearestPageToPoint(QPointF documentPt) const;
    /// Last page whose top is at or above @p documentY, or -1. O(log N).
    int lastPageWithTopAtOrAbove(qreal documentY) const;

    QRectF visibleRect() const;
    /// Pages intersecting the visible rect, ascending. O(log N + visible).
    QVector<int> visiblePages() const;

    /**
     * @brief The containers in view (R1 Q1.3), into @p out (cleared first, so
     *        a reused vector keeps its capacity).
     *
     * Paged: the visible pages, ascending, at their layout positions.
     * Edgeless: every tile coordinate overlapping @p edgelessDocRect (the
     * visible rect if null), row by row, whether a tile exists there or not.
     * Content pointers are left null: resolving them may load from disk, which
     * is the scene build's business. O(log N + visible).
     */
    void visibleContainers(QVector<CanvasContainer>& out,
                           const QRectF& edgelessDocRect = QRectF()) const;

    /// The page the view is "on": the one under the viewport centre, or the
    /// nearest visible one, or (nothing visible) the nearest by centre.
    int currentPageForView() const;

    // ===== Transforms =====

    QPointF viewportToDocument(QPointF viewportPt) const;
    QPointF documentToViewport(QPointF docPt) const;
    /// The same for everything drawn from @p origin (document coordinates) on.
    QTransform toViewport(QPointF origin) const;
    PageHit viewportToPage(QPointF viewportPt) const;
    QPointF pageToViewport(int pageIndex, QPointF pagePt) const;
    QPointF pageToDocument(int pageIndex, QPointF pagePt) const;
    PageHit documentToPage(QPointF docPt) const;
    /// Document point at the centre of the viewport.
    QPointF viewportCenterInDocument() const;

    // ===== Deferred gestures =====

    /// Starts a gesture from the current zoom and pan. @p centerPoint is the
    /// zoom centre (viewport coordinates); pan gestures ignore it.
    ViewGesture beginGesture(ViewGesture::Type type, QPointF centerPoint = QPointF()) const;
    /// Pinch step: multiplies the target zoom by @p scaleFactor (bounded to
    /// [@p minZoom, MAX_ZOOM]) and pans with the centre's movement since the start.
    static void updateZoomGesture(ViewGesture& gesture, qreal scaleFactor, QPointF centerPoint,
                                  qreal minZoom = MIN_ZOOM);
    /// Pan step: adds @p panDelta (document units) to the target pan, unclamped.
    static void updatePanGesture(ViewGesture& gesture, QPointF panDelta);
    /// Where the snapshot taken at the start belongs now, in viewport
    /// coordinates, for a snapshot of @p frameSize logical pixels.
    static QRectF gestureFrameRect(const ViewGesture& gesture, QSizeF frameSize);
    /// Points the camera at what the gesture shows right now, unclamped: the
    /// same view as the snapshot in gestureFrameRect(), for renderers that
    /// redraw every gesture frame.
    void showGesture(const ViewGesture& gesture);
    /**
     * @brief Applies a finished gesture and clamps the pan.
     *
     * Zoom: the target zoom bounded to [@p minZoom, MAX_ZOOM], keeping the
     * document point under the last zoom centre fixed, plus the centre's pan.
     * Pan: the target pan. @p minZoom is the host's mode-specific minimum.
     */
    void applyGesture(const ViewGesture& gesture, qreal minZoom);

    // ===== Scroll bars =====

    ScrollFractions scrollFractions() const;
    /// Moves the pan to a scroll-bar position (clamped to [0, 1]) and clamps.
    /// @return true if the pan changed; false also when the content fits.
    bool setHorizontalScrollFraction(qreal fraction);
    bool setVerticalScrollFraction(qreal fraction);

private:
    void ensureLayout() const;
    /// Rebuilds the layout from @p fromPage on; earlier entries must be valid.
    void rebuildLayoutFrom(int fromPage) const;
    qreal viewWidthInDocument() const { return viewportSize().width() / m_zoom; }
    qreal viewHeightInDocument() const { return viewportSize().height() / m_zoom; }

    const Document* m_document = nullptr;
    std::function<QSizeF()> m_sizeSource;
    QSizeF m_fixedSize;

    qreal m_zoom = 1.0;
    QPointF m_pan;

    LayoutMode m_layoutMode = LayoutMode::SingleColumn;
    int m_pageGap = 20;  ///< CUSTOMIZABLE: Pixels between pages (range: 0-100)
    bool m_autoLayoutEnabled = false;  ///< Auto 1/2 column mode (default: 1-column only)
    qreal m_trailingBandPx = 0.0;

    // Layout cache, lazily (re)built on query:
    //   m_pageY[i]      top of page i (both pages of a two-column row share
    //                   the row's top);
    //   m_layoutSoFar[i] bounding size of the rows completed up to page i, so
    //                   a rebuild can resume at any row in O(1);
    //   m_layoutSize    bounding size of the whole layout.
    mutable QVector<qreal> m_pageY;
    mutable QVector<QSizeF> m_layoutSoFar;
    mutable QSizeF m_layoutSize;
    mutable bool m_layoutDirty = true;
    /// First page whose entries are stale while the rest are valid; -1 when
    /// nothing is partly stale (m_layoutDirty covers a full rebuild).
    mutable int m_dirtyFrom = -1;
};
