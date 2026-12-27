#include "TouchGestureHandler.h"
#include "DocumentViewport.h"
#include <QLineF>
#include <QDebug>
#include <cmath>  // For std::abs

/// When the finger was there, in ms. Only differences count.
static qint64 frameTime(const TouchFrame& frame)
{
    return frame.stamp > 0 ? frame.stamp : InputSystem::nowMs();
}

// ===== Constructor =====

TouchGestureHandler::TouchGestureHandler(DocumentViewport* viewport, QObject* parent)
    : QObject(parent)
    , m_viewport(viewport)
{
}

TouchGestureHandler::~TouchGestureHandler() = default;

bool TouchGestureHandler::isActive() const
{
    return m_panActive || m_pinchActive || m_viewport->isCoasting();
}

// ===== Reset =====

void TouchGestureHandler::reset()
{
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[TouchGestureHandler] reset() called"
             << "panActive:" << m_panActive
             << "pinchActive:" << m_pinchActive
             << "coasting:" << m_viewport->isCoasting();
#endif
    
    // Clear gesture state (don't call endTouchPan/endTouchPinch as viewport may be in invalid state)
    m_panActive = false;
    m_pinchActive = false;
    
    // Clear position-based state (prevents stale values after resume)
    m_lastPos = QPointF();
    m_pinchStartDistance = 0;
    
    // Clear zoom smoothing state
    m_initialDistance = 0;
    m_zoomActivated = false;
    m_smoothedScale = 1.0;
    
    m_flick.clear();
    
    // Clear tracking state
    m_activeTouchPoints = 0;
    m_trackedTouchIds.clear();
    m_lastTouchPositions.clear();
    m_touchIdLastSeenTime.clear();
    
    // Clear 3-finger tap state
    m_threeFingerTimerActive = false;
}

// ===== Mode =====

void TouchGestureHandler::setMode(TouchGestureMode mode)
{
    if (m_mode == mode) {
        return;
    }
    
    // A flicked page must not coast on in the new mode
    m_viewport->stopCoasting();
    
    // End any active gesture when mode changes
    if (m_panActive) {
        endTouchPan();
    }
    if (m_pinchActive) {
        endTouchPinch();
    }
    
    // Clear all tracking state for clean start in new mode
    m_trackedTouchIds.clear();
    m_lastTouchPositions.clear();
    m_touchIdLastSeenTime.clear();
    m_activeTouchPoints = 0;
    
    // Clear zoom smoothing state
    m_initialDistance = 0;
    m_zoomActivated = false;
    m_smoothedScale = 1.0;
    
    m_mode = mode;
}

// ===== Touch Event Handling =====

bool TouchGestureHandler::handleTouch(const TouchFrame& frame)
{
    if (m_mode == TouchGestureMode::Disabled) {
        return false;  // Don't consume event
    }
    
    const auto& points = frame.points;
    
    // ===== Track touch point IDs across events (Android fix) =====
    // On Android, touch events may not include all active points in every event.
    // For example, a TouchUpdate may only include the point that moved, not
    // stationary points. By tracking IDs across events, we know the TRUE finger count.
    //
    // BUG-A005 v3: This fixes ~40% failure rate where 2-finger pinch was detected
    // as 1-finger pan because Android only reported one finger per event.
    //
    // BUG-A005 v4: On Android, spurious TouchCancel events can be generated when
    // input focus changes (e.g., stylus hovers to toolbar). These cancels can
    // corrupt the ID tracking state. On TouchBegin, we reset tracking to ensure
    // a clean start for the new gesture sequence.
    if (frame.kind == TouchFrame::Begin) {
        // iOS sends a separate TouchBegin for each new finger. When a second
        // finger arrives while a pan is active, the nuclear reset below would
        // destroy the existing gesture and forget the first finger — making
        // pinch-to-zoom nearly impossible.
        //
        // Detect this case using native touch count: if we already have an
        // active gesture and native reports 2+ fingers, this TouchBegin is
        // a second finger joining, not a brand-new gesture. Skip the reset
        // and transition directly to a 2-finger gesture using native positions.
        if (InputSystem::platform() == InputSystem::Platform::IOS && (m_panActive || m_pinchActive)) {
            const InputSystem::Fingers native = InputSystem::fingers();
            if (native.count >= 2 && native.fresh()) {
                // Add the new point to our tracking (don't clear existing IDs)
                qint64 now = InputSystem::nowMs();
                for (const auto& pt : points) {
                    if (pt.state == TouchFrame::Pressed) {
                        m_trackedTouchIds.insert(pt.id);
                        m_lastTouchPositions.insert(pt.id, pt.pos);
                        m_touchIdLastSeenTime.insert(pt.id, now);
                    }
                }
                m_activeTouchPoints = static_cast<int>(m_trackedTouchIds.size());

                QPointF pos1, pos2;
                if (InputSystem::fingerPositions(*m_viewport, pos1, pos2)) {
                    return handleTwoFingerGestureNative(pos1, pos2);
                }
            }
        }
        // NUCLEAR RESET - forget everything from before
        // This prevents stale state from previous (possibly corrupted) sequence
        m_trackedTouchIds.clear();
        m_lastTouchPositions.clear();
        m_touchIdLastSeenTime.clear();
        m_activeTouchPoints = 0;
        
        // Clear handler's gesture flags
        m_panActive = false;
        m_pinchActive = false;
        
        // CRITICAL: Also reset the viewport's gesture state
        // Without this, the viewport keeps a stale grabbed pixmap and
        // subsequent gestures would transform it instead of capturing fresh.
        // This was the difference between Android and desktop behavior.
        if (m_viewport->isPanGestureActive()) {
        m_viewport->endPanGesture();
        }
        if (m_viewport->isZoomGestureActive()) {
            m_viewport->endZoomGesture();
        }
    }
    
    // BUG-A005 v6/v7: Track when each ID was last seen
    // Used to detect stale IDs that Android "forgot" to send Released for
    qint64 currentTime = InputSystem::nowMs();
    
    for (const auto& pt : points) {
        int id = pt.id;
        
        if (pt.state == TouchFrame::Pressed) {
            m_trackedTouchIds.insert(id);
            m_lastTouchPositions.insert(id, pt.pos);
            m_touchIdLastSeenTime.insert(id, currentTime);
        } else if (pt.state == TouchFrame::Released) {
            m_trackedTouchIds.remove(id);
            m_lastTouchPositions.remove(id);
            m_touchIdLastSeenTime.remove(id);
        } else {
            // Updated or Stationary - cache latest position and update timestamp
            m_lastTouchPositions.insert(id, pt.pos);
            m_touchIdLastSeenTime.insert(id, currentTime);
        }
    }
    
    // BUG-A005 v7: Time-based stale detection
    // After sleep/wake, Android may not send Released events for lifted fingers.
    // If a tracked ID hasn't been seen for STALE_TIMEOUT_MS, assume it lifted.
    // Using time-based detection prevents removing stationary fingers that are
    // simply not included in fast-firing move events.
    QVector<int> staleIds;
    for (int trackedId : m_trackedTouchIds) {
        qint64 lastSeen = m_touchIdLastSeenTime.value(trackedId, 0);
        qint64 elapsed = currentTime - lastSeen;
        if (elapsed > STALE_TIMEOUT_MS) {
            staleIds.append(trackedId);
        }
    }
    
    // Remove stale IDs (can't modify set while iterating)
    bool staleRemovalDuringPinch = false;
    for (int staleId : staleIds) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[TouchGestureHandler] Removing stale touch ID" << staleId
                 << "(not seen for" << STALE_TIMEOUT_MS << "ms)";
#endif
        m_trackedTouchIds.remove(staleId);
        m_lastTouchPositions.remove(staleId);
        m_touchIdLastSeenTime.remove(staleId);
        
        if (m_pinchActive) {
            staleRemovalDuringPinch = true;
        }
    }
    
    // Use tracked ID count for true finger count
    m_activeTouchPoints = static_cast<int>(m_trackedTouchIds.size());
    
    // BUG-A005 v7: If stale removal during pinch dropped us to 1 finger,
    // now we're confident the second finger is truly gone (500ms passed).
    // End pinch and transition to pan with remaining finger.
    if (staleRemovalDuringPinch && m_activeTouchPoints == 1 && m_pinchActive) {
        endTouchPinch();
        // Note: Pan transition will happen in the 2→1 block below since m_pinchActive is now false
    }
    
    // Also build activePoints list for accessing current event's point data
    // (still needed for position calculations)
    QVector<const TouchFrame::Point*> activePoints;
    activePoints.reserve(points.size());
    for (const auto& pt : points) {
        if (pt.state != TouchFrame::Released) {
            activePoints.append(&pt);
        }
    }
    
    // ===== Verify Qt touch count with native platform (Android, iOS) =====
    // After sleep/wake, Qt's touch tracking can become corrupted.
    // If the native platform says we have 2 fingers but Qt only reports 1,
    // use native positions to ensure the pinch gesture works.
    if (activePoints.size() < 2) {
        const InputSystem::Fingers native = InputSystem::fingers();
        if (native.count >= 2 && native.fresh()) {
            QPointF pos1, pos2;
            if (InputSystem::fingerPositions(*m_viewport, pos1, pos2)) {
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "[TouchGestureHandler] MISMATCH: native=" << native.count
                         << "qt=" << activePoints.size() << "at" << pos1 << pos2;
#endif
                return handleTwoFingerGestureNative(pos1, pos2);
            }
        }
    }
    
    // ===== TouchBegin =====
    if (frame.kind == TouchFrame::Begin) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[TouchGestureHandler] TouchBegin"
                 << "activePoints:" << activePoints.size()
                 << "trackedIds:" << m_trackedTouchIds.size()
                 << "activeTouchPoints:" << m_activeTouchPoints;
#endif
        if (activePoints.size() == 1) {
            // TG.2.1: Single finger touch - start pan
            const auto& point = *activePoints.first();
            m_lastPos = point.pos;
            m_panActive = true;
            m_pinchActive = false;  // Ensure clean state
            
            // Start velocity tracking
            m_flick.clear();
            m_flick.add(frameTime(frame), m_lastPos);
            
            // Begin deferred pan gesture (captures frame for smooth scrolling)
            m_viewport->beginPanGesture();

            return true;
        } else if (activePoints.size() == 2) {
            // TG.4: Two fingers touch simultaneously - start pinch directly
            // This is common on Android where both fingers can arrive in same event
            const auto& p1 = *activePoints[0];
            const auto& p2 = *activePoints[1];
            
            QPointF pos1 = p1.pos;
            QPointF pos2 = p2.pos;
            QPointF centroid = (pos1 + pos2) / 2.0;
            qreal distance = QLineF(pos1, pos2).length();
            
            if (distance < 1.0) {
                distance = 1.0;
            }
            
            m_panActive = false;  // Ensure clean state
            m_pinchActive = true;
            m_pinchStartDistance = distance;
            m_initialDistance = distance;   // For zoom threshold calculation
            m_zoomActivated = false;        // Zoom starts inactive (dead zone)
            m_smoothedScale = 1.0;          // Reset smoothed scale
            
            m_viewport->beginZoomGesture(centroid);

            return true;
        } else if (activePoints.size() >= 3) {
            // TG.5: 3+ finger touch - start tap timer and suspend other gestures
            m_threeFingerSince = InputSystem::nowMs();
            m_threeFingerTimerActive = true;
            
            // Suspend any active gesture (will resume if fingers reduce)
            if (m_panActive) {
                endTouchPan();
            }
            if (m_pinchActive) {
                endTouchPinch();
        }

        return true;
    }
    }
    
    // ===== TouchUpdate =====
    if (frame.kind == TouchFrame::Update) {
        // ===== Handle 3+ finger gestures =====
        if (m_activeTouchPoints >= 3) {
            // TG.5: Track when we reach 3 fingers (may be added one-by-one)
            if (!m_threeFingerTimerActive) {
                m_threeFingerSince = InputSystem::nowMs();
                m_threeFingerTimerActive = true;
    }
    
            // Suspend any active gesture while 3+ fingers are down
            if (m_panActive) {
                endTouchPan();
            }
            if (m_pinchActive) {
                endTouchPinch();
            }

            return true;
        }
        
        // ===== Handle 3+→2 finger transition =====
        // Guard: need position data for both fingers
        if (m_activeTouchPoints == 2 && !m_pinchActive && !m_panActive && activePoints.size() >= 2) {
            // Coming from 3+ fingers, start pinch
            const auto& p1 = *activePoints[0];
            const auto& p2 = *activePoints[1];
            
            QPointF pos1 = p1.pos;
            QPointF pos2 = p2.pos;
            QPointF centroid = (pos1 + pos2) / 2.0;
            qreal distance = QLineF(pos1, pos2).length();
            
            if (distance < 1.0) {
                distance = 1.0;
            }
            
            m_pinchActive = true;
            m_pinchStartDistance = distance;
            m_initialDistance = distance;   // For zoom threshold calculation
            m_zoomActivated = false;        // Zoom starts inactive (dead zone)
            m_smoothedScale = 1.0;          // Reset smoothed scale
            m_viewport->beginZoomGesture(centroid);

            return true;
        }
        
        // ===== Handle 3+→1 or 2→1 finger transition =====
        // Guard: need at least 1 point's data
        if (m_activeTouchPoints == 1 && !m_panActive && !activePoints.isEmpty()) {
            // If coming from pinch (2→1 transition), end pinch and start pan
            if (m_pinchActive) {
                endTouchPinch();  // End the zoom gesture
            }
            
            // Start pan with remaining finger
            const auto& point = *activePoints.first();
            m_lastPos = point.pos;
            m_panActive = true;
            
            m_flick.clear();
            m_flick.add(frameTime(frame), m_lastPos);
            m_viewport->beginPanGesture();

            return true;
        }
        
        // TG.2.2: Single-finger pan update
        // Guard: need at least 1 point's data
#ifdef SPEEDYNOTE_DEBUG
        // Log mismatch between tracked IDs and active points (helps diagnose Android issues)
        if (m_activeTouchPoints == 2 && !m_pinchActive && activePoints.size() < 2) {
            qDebug() << "[TouchGestureHandler] MISMATCH: trackedIds=" << m_activeTouchPoints
                     << "but activePoints=" << activePoints.size()
                     << "(waiting for full event data)";
        }
#endif
        if (m_panActive && m_activeTouchPoints == 1 && !activePoints.isEmpty()) {
            const auto& point = *activePoints.first();
            QPointF currentPos = point.pos;
            QPointF delta = currentPos - m_lastPos;
            
            m_flick.add(frameTime(frame), currentPos);
            
            // Convert pixel delta to document coords and NEGATE
            // When finger moves UP (negative delta.y), we want content to move UP
            // which means pan offset increases (same convention as wheel events)
            QPointF panDelta = -delta / m_viewport->zoomLevel();
            
            // Y-axis only mode: lock X axis
            if (m_mode == TouchGestureMode::YAxisOnly) {
                panDelta.setX(0);
            }
            
            // Update pan via deferred API (uses cached frame for smooth display)
            m_viewport->updatePanGesture(panDelta);
            
            m_lastPos = currentPos;
            return true;
        }
        
        // ===== Handle 1→2 finger transition (pan to pinch) =====
        // Note: m_activeTouchPoints uses ID tracking, but we need position data for both fingers
        // Guard against case where event only has 1 point's data (wait for full event)
        if (m_activeTouchPoints == 2 && !m_pinchActive && activePoints.size() >= 2) {
#ifdef SPEEDYNOTE_DEBUG
            qDebug() << "[TouchGestureHandler] Starting pinch (1→2 transition)"
                     << "trackedIds:" << m_trackedTouchIds.size()
                     << "viewportGestureActive:" << m_viewport->isGestureActive();
#endif
            m_viewport->stopCoasting();
            
            // Transition from pan to pinch
            if (m_panActive) {
                endTouchPan();
            }
            
            const auto& p1 = *activePoints[0];
            const auto& p2 = *activePoints[1];
            
            QPointF pos1 = p1.pos;
            QPointF pos2 = p2.pos;
            QPointF centroid = (pos1 + pos2) / 2.0;
            qreal distance = QLineF(pos1, pos2).length();
            
            if (distance < 1.0) {
                distance = 1.0;
            }
            
            // Start pinch gesture
            m_pinchActive = true;
            m_pinchStartDistance = distance;
            m_initialDistance = distance;   // For zoom threshold calculation
            m_zoomActivated = false;        // Zoom starts inactive (dead zone)
            m_smoothedScale = 1.0;          // Reset smoothed scale
            
            // Begin deferred zoom gesture at centroid
            m_viewport->beginZoomGesture(centroid);

            return true;
        }
        
        // TG.4: Pinch-to-zoom update (already in pinch mode)
        // BUG-A005 v5: After sleep/wake, Android may only send 1 point per TouchUpdate
        // even when 2 fingers are down. Use cached positions to get both finger locations.
        if (m_activeTouchPoints == 2 && m_pinchActive) {
            // Get positions for both fingers - use event data if available, else cached positions
            QPointF pos1, pos2;
            bool havePos1 = false, havePos2 = false;
            int pos1Id = -1;  // Track which ID we used for pos1
            
            // Get positions from current event (prefer fresh data)
            for (const auto* pt : activePoints) {
                if (!havePos1) {
                    pos1 = pt->pos;
                    pos1Id = pt->id;
                    havePos1 = true;
                } else if (!havePos2) {
                    pos2 = pt->pos;
                    havePos2 = true;
                    break;
                }
            }
            
            // If we only got 1 position from event, get the other finger's position from cache
            if (havePos1 && !havePos2 && m_lastTouchPositions.size() >= 2) {
                // Find the cached position for the OTHER finger (not pos1Id)
                for (auto it = m_lastTouchPositions.constBegin(); it != m_lastTouchPositions.constEnd(); ++it) {
                    if (it.key() != pos1Id) {
                        pos2 = it.value();
                        havePos2 = true;
                        break;
                    }
                }
            }
            
            // Only process if we have both positions
            if (havePos1 && havePos2) {
#ifdef SPEEDYNOTE_DEBUG
                static int pinchUpdateCount = 0;
                pinchUpdateCount++;
                if (pinchUpdateCount % 20 == 1) {  // Log every 20th to avoid spam
                    qDebug() << "[TouchGestureHandler] Pinch update #" << pinchUpdateCount
                             << "activePoints:" << activePoints.size()
                             << "cachedPositions:" << m_lastTouchPositions.size()
                             << "zoomActivated:" << m_zoomActivated;
                }
#endif
                qreal distance = QLineF(pos1, pos2).length();
                
                // Avoid division by zero
                if (distance < 1.0) {
                    distance = 1.0;
                }
                
                // Check if zoom should be activated (activation threshold)
                // This prevents accidental zoom during 2-finger pan
                if (!m_zoomActivated && m_initialDistance > 0) {
                    qreal distanceChange = std::abs(distance - m_initialDistance) / m_initialDistance;
                    if (distanceChange > ZOOM_ACTIVATION_THRESHOLD) {
                        m_zoomActivated = true;
#ifdef SPEEDYNOTE_DEBUG
                        qDebug() << "[TouchGestureHandler] Zoom activated! change:" << distanceChange;
#endif
                    }
                }
                
                // Calculate frame-to-frame scale ratio
                qreal rawScale = distance / m_pinchStartDistance;
                
                // Apply zoom only if activated, otherwise scale = 1.0 (no zoom)
                qreal targetScale = 1.0;
                if (m_zoomActivated) {
                    // Apply scale dead zone: treat values very close to 1.0 as exactly 1.0
                    // This prevents zoom jitter from small finger distance variations
                    if (std::abs(rawScale - 1.0) > ZOOM_SCALE_DEAD_ZONE) {
                        targetScale = rawScale;
                    }
                }
                
                // Apply exponential smoothing for smoother zoom
                // smoothedScale = previousSmoothed * (1-alpha) + target * alpha
                m_smoothedScale = m_smoothedScale * (1.0 - ZOOM_SMOOTHING_FACTOR) 
                                + targetScale * ZOOM_SMOOTHING_FACTOR;
                
                // Pass CURRENT centroid to viewport for combined zoom+pan
                // The viewport tracks centroid movement (delta from initial) and applies pan
                // Zoom stays centered on the moving centroid, which feels natural
                QPointF currentCentroid = (pos1 + pos2) / 2.0;
                m_viewport->updateZoomGesture(m_smoothedScale, currentCentroid);
                
                // Update distance tracking for next frame's scale calculation
                m_pinchStartDistance = distance;
            }
#ifdef SPEEDYNOTE_DEBUG
            else {
                qDebug() << "[TouchGestureHandler] Pinch update SKIPPED - missing position data"
                         << "havePos1:" << havePos1 << "havePos2:" << havePos2
                         << "activePoints:" << activePoints.size()
                         << "cachedPositions:" << m_lastTouchPositions.size();
        }
#endif

        return true;
        }
    }
    
    // ===== TouchEnd / TouchCancel =====
    if (frame.kind == TouchFrame::End || frame.kind == TouchFrame::Cancel) {
        // Verify with native platform before ending gesture (Android, iOS)
        // Qt may send spurious TouchEnd when native still has fingers down
        if (frame.kind == TouchFrame::End) {
            const InputSystem::Fingers native = InputSystem::fingers();
            if (native.count >= 2 && native.fresh()) {
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "[TouchGestureHandler] TouchEnd but native has" << native.count
                         << "touches - ignoring spurious end event";
#endif
                return true;  // Ignore spurious TouchEnd, keep gesture active
            }
        }

#ifdef SPEEDYNOTE_DEBUG
        if (frame.kind == TouchFrame::Cancel) {
            qDebug() << "[TouchGestureHandler] TouchCancel received!"
                     << "panActive:" << m_panActive
                     << "pinchActive:" << m_pinchActive
                     << "trackedIds:" << m_trackedTouchIds.size();
        }
#endif
                
        // TG.2.3: End pan gesture
        if (m_panActive) {
            // Coast on only after a normal end (not a cancel)
            endTouchPan(frame.kind == TouchFrame::Cancel ? QPointF()
                                                             : m_flick.at(frameTime(frame)));
        }
        
        if (m_pinchActive) {
            endTouchPinch();
                    }
                    
        // TG.5: Check for 3-finger tap
        // A valid tap requires: 3 fingers were down, duration < 300ms, all fingers released
        if (frame.kind == TouchFrame::End && m_threeFingerTimerActive) {
            // Check if all touch points are now released
            bool allReleased = (m_activeTouchPoints == 0);
            
            if (allReleased) {
                qint64 duration = InputSystem::nowMs() - m_threeFingerSince;
                if (duration > 0 && duration < TAP_MAX_DURATION_MS) {
                    on3FingerTap();
                }
            }
        }
        
        // Reset all tracking for next touch sequence
        // Note: Even if this is a spurious TouchCancel, the next TouchBegin will
        // reset tracking anyway (BUG-A005 v4 fix), so clearing here is safe.
        m_threeFingerTimerActive = false;
        m_activeTouchPoints = 0;
        m_trackedTouchIds.clear();
        m_lastTouchPositions.clear();
        m_touchIdLastSeenTime.clear();

        return true;
    }
    
    // Fallback - accept but don't claim handling
    return true;
}

// ===== Gesture End Helpers =====

void TouchGestureHandler::endTouchPan(QPointF velocity)
{
    if (!m_panActive) {
        return;
    }
    
    m_panActive = false;
    m_flick.clear();
    
    // The page follows the finger, so the pan goes the other way. In document
    // units, as the pan is.
    velocity = -velocity / m_viewport->zoomLevel();
    if (m_mode == TouchGestureMode::YAxisOnly) {
        velocity.setX(0);
    }

    // Ends the pan, now or when the page has come to rest
    m_viewport->coastPanGesture(velocity);
}

void TouchGestureHandler::endTouchPinch()
{
    if (!m_pinchActive) {
        return;
    }
    
    m_pinchActive = false;
    m_viewport->endZoomGesture();
}

void TouchGestureHandler::on3FingerTap()
{
    #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[Touch] 3-finger tap detected - ready for future feature connection";
    #endif
}

// ===== Native Platform Two-Finger Gesture Handler =====

bool TouchGestureHandler::handleTwoFingerGestureNative(QPointF pos1, QPointF pos2)
{
    QPointF centroid = (pos1 + pos2) / 2.0;
    qreal distance = QLineF(pos1, pos2).length();
    if (distance < 1.0) distance = 1.0;
    
    if (!m_pinchActive) {
        // Transition from pan to pinch (or start fresh pinch)
        if (m_panActive) {
            endTouchPan();
        }
        
        m_viewport->stopCoasting();
        
        m_pinchActive = true;
        m_pinchStartDistance = distance;
        m_initialDistance = distance;
        m_zoomActivated = false;
        m_smoothedScale = 1.0;
        m_viewport->beginZoomGesture(centroid);
        
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[TouchGestureHandler] Started NATIVE 2-finger gesture"
                 << "distance:" << distance << "centroid:" << centroid;
#endif
    } else {
        // Update existing pinch - apply zoom smoothing
        qreal rawScale = distance / m_pinchStartDistance;
        
        // Activate zoom if threshold exceeded
        if (!m_zoomActivated && m_initialDistance > 0) {
            qreal distanceChange = std::abs(distance - m_initialDistance) / m_initialDistance;
            if (distanceChange > ZOOM_ACTIVATION_THRESHOLD) {
                m_zoomActivated = true;
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "[TouchGestureHandler] NATIVE zoom activated! change:" << distanceChange;
#endif
            }
        }
        
        // Apply scale dead zone and smoothing
        qreal targetScale = 1.0;
        if (m_zoomActivated) {
            if (std::abs(rawScale - 1.0) > ZOOM_SCALE_DEAD_ZONE) {
                targetScale = rawScale;
            }
        }
        
        m_smoothedScale = m_smoothedScale * (1.0 - ZOOM_SMOOTHING_FACTOR) 
                        + targetScale * ZOOM_SMOOTHING_FACTOR;
        
        m_viewport->updateZoomGesture(m_smoothedScale, centroid);
        m_pinchStartDistance = distance;
    }

    return true;
}
