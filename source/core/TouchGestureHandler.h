#pragma once

// ============================================================================
// TouchGestureHandler - Handles touch gestures for DocumentViewport
// ============================================================================
// Part of the Touch Gesture Hub (Phase TG)
//
// This class encapsulates all touch gesture logic:
// - Single-finger pan with inertia
// - Pinch-to-zoom (in Full mode)
// - 3-finger tap detection
//
// It calls back to DocumentViewport's deferred gesture APIs for smooth rendering.
// ============================================================================

#include "../viewport/PanMomentum.h"

#include <QObject>
#include <QPointF>
#include <QVector>
#include <QSet>
#include <QHash>
#include <QElapsedTimer>

// Forward declarations
class QTouchEvent;
class DocumentViewport;

// TouchGestureMode enum (shared definition with MainWindow.h)
#ifndef TOUCHGESTUREMODE_DEFINED
#define TOUCHGESTUREMODE_DEFINED
enum class TouchGestureMode {
    Disabled,     // Touch gestures completely off
    YAxisOnly,    // Only Y-axis panning allowed (no X-axis, no zoom)
    Full          // Full touch gestures (pan + pinch-to-zoom)
};
#endif

/**
 * @brief Handles touch gestures for DocumentViewport.
 * 
 * Processes touch events and translates them into pan/zoom operations
 * by calling the viewport's deferred gesture API. This keeps touch logic
 * separate from the main viewport rendering code.
 */
class TouchGestureHandler : public QObject
{
    Q_OBJECT

public:
    /**
     * @brief Construct a touch gesture handler.
     * @param viewport The viewport to control (not owned).
     * @param parent QObject parent for memory management.
     */
    explicit TouchGestureHandler(DocumentViewport* viewport, QObject* parent = nullptr);
    ~TouchGestureHandler();
    
    /**
     * @brief Handle a touch event.
     * @param event The touch event to process.
     * @return True if event was handled, false otherwise.
     */
    bool handleTouchEvent(QTouchEvent* event);
    
    /**
     * @brief Reset all gesture state.
     * 
     * Call this when the viewport is hidden, document changes, or app resumes.
     * Clears all tracking state. The viewport's own gesture, a coasting page
     * included, is left to the caller.
     */
    void reset();
    
    /**
     * @brief Set the touch gesture mode.
     * @param mode New mode (Disabled, YAxisOnly, Full).
     * 
     * Ends any active gesture if mode changes.
     */
    void setMode(TouchGestureMode mode);
    
    /**
     * @brief Get the current touch gesture mode.
     */
    TouchGestureMode mode() const { return m_mode; }
    
    /**
     * @brief Check if a touch gesture is currently active.
     * Includes active pan, pinch, or a page coasting on after a flick.
     */
    bool isActive() const;

private:
    // ===== Viewport Reference =====
    DocumentViewport* m_viewport;  ///< Viewport to control (not owned)
    
    // ===== Mode =====
    TouchGestureMode m_mode = TouchGestureMode::Disabled;
    
    // ===== Single-finger Pan Tracking =====
    bool m_panActive = false;                ///< Whether a touch pan is in progress
    QPointF m_lastPos;                       ///< Last touch position (viewport coords)
    
    // ===== Pinch-to-zoom Tracking =====
    bool m_pinchActive = false;              ///< Whether a pinch gesture is in progress
    qreal m_pinchStartDistance = 0;          ///< Distance between fingers at start (for incremental scaling)
    qreal m_initialDistance = 0;             ///< Distance at gesture start (for zoom threshold)
    bool m_zoomActivated = false;            ///< Whether zoom threshold has been exceeded
    qreal m_smoothedScale = 1.0;             ///< Exponentially smoothed scale factor
    
    // Zoom dead zone: don't zoom until finger distance changes by this percentage
    // This prevents zoom "shaking" during pan-only 2-finger gestures
    static constexpr qreal ZOOM_ACTIVATION_THRESHOLD = 0.1;  ///< 10% change required to activate
    
    // Scale dead zone: treat scale values within this range of 1.0 as exactly 1.0
    // This prevents zoom jitter from small finger distance variations
    static constexpr qreal ZOOM_SCALE_DEAD_ZONE = 0.007;  ///< 0.7% dead zone
    
    // Zoom smoothing: exponential moving average factor (0-1)
    // Higher = more responsive but jittery, Lower = smoother but laggy
    static constexpr qreal ZOOM_SMOOTHING_FACTOR = 0.4;
    
    // ===== Velocity Tracking for Inertia =====
    FlickVelocity m_flick;  ///< Of the panning finger; the viewport does the coasting
    
    // ===== Multi-touch Tracking =====
    int m_activeTouchPoints = 0;             ///< Number of active touch points (derived from tracked IDs)
    QSet<int> m_trackedTouchIds;             ///< Track touch point IDs across events (fixes Android event splitting)
    QHash<int, QPointF> m_lastTouchPositions; ///< Last known position for each touch ID (fixes Android partial updates)
    QHash<int, qint64> m_touchIdLastSeenTime; ///< Timestamp (ms) when each ID was last seen in an event
    static constexpr qint64 STALE_TIMEOUT_MS = 500; ///< Remove ID if not seen for this many milliseconds
    
    // ===== 3-Finger Tap Detection =====
    QElapsedTimer m_threeFingerTimer;        ///< Timer for 3-finger tap detection
    bool m_threeFingerTimerActive = false;   ///< Whether 3-finger timer is running
    static constexpr qint64 TAP_MAX_DURATION_MS = 300;  ///< Max duration for tap detection
    
    // ===== Helper Methods =====
    
    /**
     * @brief End the current touch pan gesture.
     * @param velocity What the page coasts on with (viewport pixels per ms), if it
     *        is fast enough. None: the page stops here.
     */
    void endTouchPan(QPointF velocity = QPointF());
    
    /**
     * @brief End the current pinch-to-zoom gesture.
     */
    void endTouchPinch();
    
    /**
     * @brief Handle a 3-finger tap gesture.
     */
    void on3FingerTap();
    
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    /**
     * @brief Handle 2-finger gesture using native platform positions.
     * 
     * Called when Qt's touch tracking seems corrupted but native platform
     * reports 2 fingers. Uses platform-provided positions to ensure pinch works.
     * Android: positions via JNI from SpeedyNoteActivity.
     * iOS: positions via IOSTouchTracker gesture recognizer.
     * 
     * @param event The touch event (for accepting)
     * @param pos1 Native position of first finger (widget-local coords)
     * @param pos2 Native position of second finger (widget-local coords)
     * @return true (always handles the event)
     */
    bool handleTwoFingerGestureNative(QTouchEvent* event, QPointF pos1, QPointF pos2);
#endif
};
