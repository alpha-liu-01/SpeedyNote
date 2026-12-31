#pragma once

// ============================================================================
// PenController - the Pen and Marker tools (R1 Phase 4, Task 4.2)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Freehand strokes (paged, and edgeless split at tile boundaries), shapes, the
// live stroke while drawing (incremental cache) and the tools' settings. The
// Marker is the Pen with its own colour and width and a fixed pressure.
//
// Shapes (see strokes/Shape.h) are pulled open if one is chosen, or drawn by hand:
// a pen that rests at the end makes what it has drawn clean, and until it lifts, it
// goes on changing that. Nothing is looked for before it rests, so writing doesn't pay
// for it.
// ============================================================================

#include "DotCursor.h"
#include "ToolController.h"
#include "../OverlayCaches.h"  // LiveStrokeCache
#include "../../strokes/Shape.h"

#include <QColor>
#include <QElapsedTimer>
#include <QTimer>

class Document;
class ViewportCamera;

class PenController final : public ToolController {
public:
    explicit PenController(ViewportServices& services);

    void press(const PointerEvent& pe) override;
    void move(const PointerEvent& pe) override;
    void release(const PointerEvent& pe) override;

    void contributeOverlays(OverlayList& out, OverlaySlot slot) override;
    bool contributeLiveStroke(LiveStroke& out) override;

    /// A dot, as large as the line at full pressure
    void updateCursor() override;

    /// Nothing is left of what was being drawn.
    void abandon() override;

    // ----- State -----
    bool isDrawing() const { return m_isDrawing; }
    bool isDrawingStraightLine() const { return m_isDrawingStraightLine; }
    /// A stroke or a straight line is in progress.
    bool gestureInFlight() const { return m_isDrawing || m_isDrawingStraightLine; }
    /// Free the live-stroke pixmap (hidden viewport, new document).
    void releaseCaches() { m_liveStroke.release(); }

    // ----- Settings -----
    /// As it looks on such a page
    QColor penColor(PaperLook look) const { return look.dark ? m_penColorOnDark : m_penColor; }
    qreal penThickness() const { return m_penThickness; }
    qreal penMinStrokeWidth() const { return m_penMinStrokeWidth; }
    QColor markerColor(PaperLook look) const { return look.dark ? m_markerColorOnDark : m_markerColor; }
    qreal markerThickness() const { return m_markerThickness; }
    void setPenColor(const QColor& color) { setPenColors(color, color); }
    /// As it is to look on a page that looks light, and on a dark one
    void setPenColors(const QColor& onLight, const QColor& onDark);
    void setPenThickness(qreal thickness);      ///< Clamped to 0.5-100
    void setPenMinStrokeWidth(qreal minWidth);  ///< Clamped to 0-100
    void setMarkerColor(const QColor& color) { setMarkerColors(color, color); }
    void setMarkerColors(const QColor& onLight, const QColor& onDark);
    void setMarkerThickness(qreal thickness);   ///< Clamped to 1-100

    /**
     * @brief Soft start: a pen that lands hard still begins thin.
     *
     * Over the first few points of a stroke the pressure can't be higher than a
     * limit that rises. Those that begin lightly anyway don't change, nor do dots.
     * It only changes how thick these points are, so it adds no lag.
     */
    bool softStart() const { return m_softStart; }
    void setSoftStart(bool on) { m_softStart = on; }

    /// What is pulled open instead of writing. None: it writes.
    Shape::Kind shapeKind() const { return m_shapeKind; }
    void setShapeKind(Shape::Kind kind) { m_shapeKind = kind; }
    /// Something drawn by hand becomes a shape if the pen rests at its end.
    void setHoldMakesShapes(bool on) { m_holdMakesShapes = on; }

    bool straightLineMode() const { return m_shapeKind == Shape::Kind::Line; }
    /// Abandon a straight line being drawn (its preview disappears).
    void cancelStraightLine();
    /// The page that is being written on has another number now.
    void pageHasMoved(int index) { m_straightLinePageIndex = m_straightLinePageIndex >= 0 ? index : -1; }

    /**
     * @brief Clamp the pen's capture pressure to the preset's minimum width.
     *
     * The floor is `penMinStrokeWidth / baseThickness`, kept within
     * `[0.1, 1.0]`, so a light touch can never make a stroke thinner than the
     * preset allows. Markers return their raw pressure clamped to the same
     * `[0.1, 1.0]` range (they already use a fixed pressure of 1.0).
     */
    qreal applyPenPressureFloor(qreal rawPressure) const;

private:
    Document* document() const { return m_services.document(); }
    const ViewportCamera& camera() const { return m_services.camera(); }

    void startStroke(const PointerEvent& pe);
    void continueStroke(const PointerEvent& pe);
    void finishStroke();
    void finishStrokeEdgeless();
    /// Stores a finished stroke (document coordinates), as one undo entry.
    void addEdgelessStroke(const VectorStroke& stroke);
    /// Adds a point to the stroke, in its coordinates. @return false if it is too
    /// close to the last one, which then only takes its pressure.
    bool takePoint(const QPointF& pos, qreal pressure, qint64 timestamp);
    /// What soft start allows at this point of the stroke.
    qreal mostPressureAt(qsizetype index) const;
    void addPointToStroke(const QPointF& pagePos, qreal pressure, qint64 timestamp = 0);
    void createStraightLineStroke(const QPointF& start, const QPointF& end);
    /// With the colour and width of the tool, or of the ink it is made @p from. Undo
    /// brings that back first (@p inkFirst).
    void addShape(const Shape& shape, int pageIndex, const VectorStroke* from = nullptr, bool inkFirst = true);
    VectorStroke strokeOf(const Shape& shape, const VectorStroke* from) const;
    /// A straight line from start to @p end, or another shape
    Shape pulledTo(const QPointF& end) const;
    QPointF onPage(const PointerEvent& pe, int pageIndex) const;

    // ----- Shapes by hand -----
    void lookIfItRests();
    void changeSnapped(const PointerEvent& pe);
    void showShape(OverlayList& out, const Shape& shape, int pageIndex, const VectorStroke* from);
    static constexpr int REST_MS = 450;
    static constexpr int REST_LOOK_MS = 90;
    static constexpr qreal REST_PX = 4.0;       ///< A hand is never quite still
    static constexpr qreal SNAPPED_PX = 8.0;    ///< So far, and it changes the shape
    Shape::Kind m_shapeKind = Shape::Kind::None;
    bool m_holdMakesShapes = false;
    bool m_regular = false;            ///< Shift is held
    QTimer m_restTimer;                ///< Only while drawing
    QElapsedTimer m_resting;
    QPointF m_restsAt;                 ///< In the view
    bool m_lookedAtRest = false;
    Shape m_snapped;                   ///< What the stroke has become, or not valid
    Shape m_snappedFirst;
    QPointF m_snappedAt;               ///< Where the pen was then, on the page
    bool m_changesSnapped = false;
    VectorStroke m_shown;              ///< The shape in sight, as a stroke
    Shape m_shownShape;
    void resetLiveStrokeCache();
    void addLiveStroke(LiveStroke& out);
    void addStraightLinePreview(OverlayList& out) const;

    /// Point decimation threshold in screen pixels (performance tuning, not
    /// user-facing). The document-space threshold is MIN_SCREEN_DISTANCE / zoom,
    /// so decimation granularity is constant on screen at any zoom.
    static constexpr qreal MIN_SCREEN_DISTANCE = 1.5;

    /// Soft start, from recordings of four devices: natural strokes need as long to
    /// reach their full pressure, some 12 pixels or 45 ms.
    static constexpr int SOFT_START_POINTS = 6;
    static constexpr qreal SOFT_START_PRESSURE = 0.3;

    /// A finger has no pressure, so its lines get a little thinner the quicker it is.
    /// @p pos: in the view.
    qreal pressureOfFinger(QPointF pos, qint64 timestamp);
    static constexpr qreal FINGER_SLOW = 0.7;    ///< As the pressure of a pen
    static constexpr qreal FINGER_QUICK = 0.4;
    static constexpr qreal FINGER_QUICK_AT = 2.0;  ///< Pixels per ms
    static constexpr qreal FINGER_SMOOTH_MS = 60.0;
    QPointF m_fingerAt;
    qint64 m_fingerWhen = 0;
    qreal m_fingerSpeed = 0.0;

    // ----- Stroke in progress -----
    VectorStroke m_currentStroke;
    bool m_isDrawing = false;
    bool m_softens = false;            ///< Soft start applies to this stroke
    LiveStrokeCache m_liveStroke;                     ///< The stroke at viewport size
    Document::TileCoord m_edgelessDrawingTile = {0, 0};  ///< Edgeless: tile the stroke started in

    // ----- A shape that is pulled open (at first only lines) -----
    bool m_isDrawingStraightLine = false;
    QPointF m_straightLineStart;       ///< Document coords (edgeless) or page coords (paged)
    QPointF m_straightLinePreviewEnd;  ///< Current preview end point
    int m_straightLinePageIndex = -1;  ///< Paged: the line's page

    /// Of pen or marker, whichever is in hand: how it looks there
    QColor seenOn(PaperLook look) const;
    PaperLook m_strokeLook;            ///< Of the page or tile the stroke began on

    DotCursor m_cursor;

    // ----- Settings (CUSTOMIZABLE: user preferences) -----
    QColor m_penColor = Qt::black;
    QColor m_penColorOnDark = Qt::black;
    qreal m_penThickness = 5.0;        ///< Document units (range 1-50 in the UI)
    /// Per-preset minimum stroke width (pt) for the active Pen preset: the
    /// floor of pressure sensitivity. Equal to m_penThickness = uniform stroke.
    qreal m_penMinStrokeWidth = 0.3;
    bool m_softStart = false;
    QColor m_markerColor = QColor(0xE6, 0xFF, 0x6E, 128);  ///< #E6FF6E at 50% opacity
    QColor m_markerColorOnDark = QColor(0xE6, 0xFF, 0x6E, 128);
    qreal m_markerThickness = 8.0;     ///< Wider than the pen, no pressure

    friend class DocumentViewportTests;
    friend class ViewportGoldenTests;
    friend class InputRouterTests;
    friend class CanvasSceneTests;
    friend class ToolControllerTests;
    friend class EdgelessBorderTests;
    friend class GpuGoldenTests;
    friend class GpuHostTests;
    friend class PenToolsTests;
};
