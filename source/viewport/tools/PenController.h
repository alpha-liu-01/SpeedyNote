#pragma once

// ============================================================================
// PenController - the Pen and Marker tools (R1 Phase 4, Task 4.2)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Freehand strokes (paged, and edgeless split at tile boundaries), straight
// line mode, the live stroke while drawing (incremental cache) and the tools'
// settings. The Marker is the Pen with its own colour and width and a fixed
// pressure.
// ============================================================================

#include "DotCursor.h"
#include "ToolController.h"
#include "../OverlayCaches.h"  // LiveStrokeCache

#include <QColor>

class Document;
class ViewportCamera;

class PenController final : public ToolController {
public:
    using ToolController::ToolController;

    void press(const PointerEvent& pe) override;
    void move(const PointerEvent& pe) override;
    void release(const PointerEvent& pe) override;

    void contributeOverlays(OverlayList& out, OverlaySlot slot) override;
    bool contributeLiveStroke(LiveStroke& out) override;

    /// A dot, as large as the line at full pressure
    void updateCursor() override;

    // ----- State -----
    bool isDrawing() const { return m_isDrawing; }
    bool isDrawingStraightLine() const { return m_isDrawingStraightLine; }
    /// A stroke or a straight line is in progress.
    bool gestureInFlight() const { return m_isDrawing || m_isDrawingStraightLine; }
    /// Free the live-stroke pixmap (hidden viewport, new document).
    void releaseCaches() { m_liveStroke.release(); }

    // ----- Settings -----
    QColor penColor() const { return m_penColor; }
    qreal penThickness() const { return m_penThickness; }
    qreal penMinStrokeWidth() const { return m_penMinStrokeWidth; }
    QColor markerColor() const { return m_markerColor; }
    qreal markerThickness() const { return m_markerThickness; }
    void setPenColor(const QColor& color);
    void setPenThickness(qreal thickness);      ///< Clamped to 0.5-100
    void setPenMinStrokeWidth(qreal minWidth);  ///< Clamped to 0-100
    void setMarkerColor(const QColor& color);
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

    bool straightLineMode() const { return m_straightLineMode; }
    void setStraightLineMode(bool enabled) { m_straightLineMode = enabled; }
    /// Abandon a straight line being drawn (its preview disappears).
    void cancelStraightLine();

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

    // ----- Stroke in progress -----
    VectorStroke m_currentStroke;
    bool m_isDrawing = false;
    bool m_softens = false;            ///< Soft start applies to this stroke
    LiveStrokeCache m_liveStroke;                     ///< The stroke at viewport size
    Document::TileCoord m_edgelessDrawingTile = {0, 0};  ///< Edgeless: tile the stroke started in

    // ----- Straight line (Task 2.9) -----
    bool m_straightLineMode = false;
    bool m_isDrawingStraightLine = false;
    QPointF m_straightLineStart;       ///< Document coords (edgeless) or page coords (paged)
    QPointF m_straightLinePreviewEnd;  ///< Current preview end point
    int m_straightLinePageIndex = -1;  ///< Paged: the line's page

    DotCursor m_cursor;

    // ----- Settings (CUSTOMIZABLE: user preferences) -----
    QColor m_penColor = Qt::black;
    qreal m_penThickness = 5.0;        ///< Document units (range 1-50 in the UI)
    /// Per-preset minimum stroke width (pt) for the active Pen preset: the
    /// floor of pressure sensitivity. Equal to m_penThickness = uniform stroke.
    qreal m_penMinStrokeWidth = 0.3;
    bool m_softStart = false;
    QColor m_markerColor = QColor(0xE6, 0xFF, 0x6E, 128);  ///< #E6FF6E at 50% opacity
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
