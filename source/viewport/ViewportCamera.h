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
//   document  - the paged layout (see PageLayout) or the edgeless canvas;
//               viewportPt = (docPt - pan) * zoom
//   page      - page-local, origin at the page's top-left
//
// The paged layout is a prefix array: where each group of pages starts along the
// flow, down or to the right. It is built from page sizes the document keeps as
// metadata, so no page is ever loaded to lay out.
// Every per-frame and per-event query is O(1) or O(log N). Only a structural
// change rebuilds, and the incremental entry points (pagesInserted,
// pagesRemoved, pageSizeChanged) rebuild only the affected suffix. Edgeless
// documents have no layout: transforms only.
//
// A notebook read from right to left is laid out the same way and then mirrored
// at x = 0, so the pages have negative x. That way adding a page at the end moves
// none of the others.
//
// One group at a time (PageLayout::Flow::Single) is a row as well. Only the group
// the view is on exists for the queries below, except while a page is being turned.
// The gap to the next one depends on the view: as wide as needed for it to be just
// out of sight. It is the same between all groups and not part of the array, so
// another zoom costs nothing.
// ============================================================================

#include "../core/PageLayout.h"

#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QTransform>
#include <QVector>

#include <functional>
#include <optional>

class Document;
struct CanvasContainer;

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

    /// Centre the current page or spread across the reading direction. In
    /// single-page mode it rests on the vertical midline between page turns.
    bool centerLocked() const { return m_centerLocked; }
    void setCenterLocked(bool locked);

    /**
     * @brief Zoom to @p newZoom keeping the document point under
     *        @p viewportPt fixed, then clamp the pan.
     * @return false if @p newZoom equals the current zoom (nothing changed).
     */
    bool zoomAt(qreal newZoom, QPointF viewportPt, qreal minZoom = MIN_ZOOM);

    /// Clamps the pan so content stays reachable: up to half a viewport of
    /// overscroll on each side. One group at a time: to where it can rest. Paged
    /// documents only; edgeless is unbounded, and an empty or missing document pins
    /// the pan to the origin.
    void clampPan();

    /**
     * @brief Across the flow: centres what is narrower than the view, or pulls the
     *        pan back so no empty space shows beside what is wider. Paged only.
     * @return true if the host should emit a pan change. (Centring always reports
     *         one, as the viewport did before the split.)
     */
    bool recenterAcross();

    /// Keeps the document point that was at the centre of a viewport of
    /// @p oldSize at the centre of the current viewport, then clamps.
    void keepCenterAcrossResize(QSizeF oldSize);

    // ===== Layout (paged; edgeless has none) =====

    PageLayout pageLayout() const { return m_layout; }
    /// Invalidates the layout. @return true if it changed.
    bool setPageLayout(const PageLayout& layout);
    /// 1 or 2: what PageLayout::Across::WhatFits has led to, too.
    int pagesAcross() const { return m_two && m_layout.flow != PageLayout::Flow::Sideways ? 2 : 1; }
    /// Whether two pages like the first one fit beside each other at @p zoom.
    bool twoFitAcross(qreal zoom) const;
    /// For WhatFits: the host decides, as it depends on how the zoom is chosen.
    /// @return true if it changed.
    bool setTwoAcross(bool two);

    /// The pages follow each other downwards (Qt::Vertical) or sideways.
    Qt::Orientation flowAxis() const;
    /// Laid out from right to left.
    bool isMirrored() const;
    /// One group at a time.
    bool isSingle() const;

    int pageGap() const { return m_pageGap; }
    /// Sets the gap (negative values become 0) and invalidates the layout.
    /// @return true if it changed.
    bool setPageGap(int gap);

    // ----- Groups: the pages that are side by side -----

    int groupOf(int pageIndex) const;
    int groupCount() const;
    int firstPageOf(int group) const;
    int lastPageOf(int group) const;
    /// All pages of the group. Without the empty place beside a cover.
    QRectF groupRect(int group) const;

    // ----- One group at a time -----

    /// The one the view is on.
    int group() const;
    void setGroup(int group) { m_group = group; }
    /// The pans at which @p group fills the view, or is in the middle of it.
    QRectF restingPans(int group) const;
    QPointF restingPan(int group, QPointF pan) const;
    /// While a page is turned its neighbours exist too.
    void setTurning(bool turning) { m_turning = turning; }
    bool isTurning() const { return m_turning; }

    /// The zoom at which the group of @p pageIndex fits the view, or 0 if it has
    /// no size. @p across: as if that many pages were side by side; 0: as it is.
    qreal fitZoom(PageFit fit, int pageIndex, int across = 0) const;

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

    /// Where @p pageIndex began along the flow before the document changed, if that is
    /// still known: to be asked before invalidateLayoutFrom().
    std::optional<qreal> startBefore(int pageIndex) const;
    /// And now
    qreal startNow(int pageIndex) const;

    QPointF pagePosition(int pageIndex) const;
    QRectF pageRect(int pageIndex) const;

    /**
     * @brief Extra room after the last page along the flow, in viewport pixels.
     *
     * The host reserves this for its add-page button. It is applied only to
     * a non-empty paged document and divided by the zoom, so the band is the
     * same size on screen at every zoom. One group at a time has none.
     */
    void setTrailingBandPixels(qreal px) { m_trailingBandPx = px; }
    /// The trailing band in document units (0 when it does not apply).
    qreal trailingBand() const;

    /**
     * @brief The space beside the pages, in document units (beta1 5.2b).
     *
     * What lies there belongs to the page next to it and is placed relative to it. One can
     * scroll into it, and a page that is narrower than the view moves aside for it as far
     * as that leaves all of the page in view. The layout of the pages, what "fit" means and
     * which page the view is on don't depend on it.
     *
     * Only where nothing else is beside a page: not if the pages follow each other sideways.
     * One group at a time has it as far as there is room anyway. @return true if it changed.
     */
    bool setBeside(qreal left, qreal right);
    bool hasBeside() const;
    /// Two pages side by side: this one has its space on the left.
    bool isBesideLeft(int pageIndex) const;

    /// The scrollable content: the page layout plus the trailing band, the group
    /// the view is on (one at a time), or the edgeless canvas's current size.
    /// Without what is beside the pages.
    QRectF contentRect() const;
    /// With it
    QRectF scrollRect() const;
    QSizeF contentSize() const { return contentRect().size(); }

    /// Where @p pageIndex starts on the scroll bar along the flow, from 0 at its
    /// top or left; -1 when there is no paged layout. From right to left pages
    /// start at their right side. Without the trailing band, so it does not move
    /// with the zoom.
    qreal pageTrackFraction(int pageIndex) const;

    /// Page containing @p documentPt, or -1 (gaps and outside). O(log N).
    int pageAtPoint(QPointF documentPt) const;
    /// Page whose centre is nearest to @p documentPt along the flow; ties go to
    /// the lower index. O(log N). -1 for edgeless or empty documents.
    int pageWithNearestCenter(QPointF documentPt) const;
    /// Page nearest to @p documentPt (the containing page if any). O(log N).
    int nearestPageToPoint(QPointF documentPt) const;
    /// Last page that starts at or before @p documentPt along the flow, or -1.
    int lastPageStartingBefore(QPointF documentPt) const;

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
    void updateZoomGesture(ViewGesture& gesture, qreal scaleFactor, QPointF centerPoint,
                           qreal minZoom = MIN_ZOOM) const;
    /// Pan step: adds @p panDelta (document units) to the target pan, unclamped.
    void updatePanGesture(ViewGesture& gesture, QPointF panDelta) const;
    /// Where the snapshot taken at the start belongs now, in viewport
    /// coordinates, for a snapshot of @p frameSize logical pixels.
    static QRectF gestureFrameRect(const ViewGesture& gesture, QSizeF frameSize);
    /// Points the camera at what the gesture shows right now, unclamped: the
    /// same view as the snapshot in gestureFrameRect(), for renderers that
    /// redraw every gesture frame.
    void showGesture(const ViewGesture& gesture);
    /// The pan of that view; its zoom is the gesture's targetZoom.
    static QPointF gesturePan(const ViewGesture& gesture);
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
    /// How much of the content is in view, each in [0, 1].
    ScrollFractions scrollHandles() const;
    /// Moves the pan to a scroll-bar position (clamped to [0, 1]) and clamps.
    /// @return true if the pan changed; false also when the content fits.
    bool setHorizontalScrollFraction(qreal fraction);
    bool setVerticalScrollFraction(qreal fraction);

private:
    bool isPaged() const;
    QSizeF pageSize(int pageIndex) const;
    /// How long a group is along the flow, and the way from it to the next.
    qreal groupLength(int group) const;
    qreal stepAfter(qreal length) const;
    /// Where it starts along the flow, before mirroring.
    qreal groupStart(int group) const;
    /// The empty place left of a cover.
    qreal coverShift(int group) const;
    /// The last group that starts at or before @p along, or -1. O(log N).
    int lastGroupStartingBefore(qreal along) const;
    qreal alongFlow(QPointF documentPt) const;
    /// Constrain only the locked axis, including during a deferred gesture.
    QPointF centeredPan(QPointF pan, qreal zoom) const;
    /// The pages that exist for queries around @p pageIndex.
    void limitToGroup(int& first, int& last) const;
    /// Single: the gap for the zoom and size of now. Keeps the group in its place.
    void updateTurnGap();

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
    bool m_centerLocked = false;

    PageLayout m_layout;
    bool m_two = false;     ///< Two pages in a group
    int m_pageGap = 20;  ///< CUSTOMIZABLE: Pixels between pages (range: 0-100)
    qreal m_trailingBandPx = 0.0;
    qreal m_besideLeft = 0.0, m_besideRight = 0.0;

    // One group at a time
    int m_group = 0;
    bool m_turning = false;
    qreal m_turnGap = 0.0;  ///< Between groups, on top of the page gap

    // Layout cache, lazily (re)built on query. Sizes are {across, along} the flow:
    //   m_start[i]       where the group of page i starts;
    //   m_layoutSoFar[i] bounding size of the groups up to that of page i, so a
    //                    rebuild can resume at any group in O(1);
    //   m_layoutSize     bounding size of all.
    // Without m_turnGap.
    mutable QVector<qreal> m_start;
    mutable QVector<QSizeF> m_layoutSoFar;
    mutable QSizeF m_layoutSize;
    mutable bool m_layoutDirty = true;
    /// First page whose entries are stale while the rest are valid; -1 when
    /// nothing is partly stale (m_layoutDirty covers a full rebuild).
    mutable int m_dirtyFrom = -1;
};
