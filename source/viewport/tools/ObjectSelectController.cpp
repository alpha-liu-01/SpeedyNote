// ============================================================================
// ObjectSelectController - Implementation
// ============================================================================
// R1 Task 6.1. Moved out of DocumentViewport (the ObjectSelect pointer
// handlers, selection, drag and resize with their snapshot frame, insertion,
// deletion, z-order and affinity, the object clipboard, OCR conversion, the
// object overlays and the ObjectSelect branches of the command switches)
// unchanged, with the viewport reached through ViewportServices and
// ObjectHost.
// ============================================================================

#include "ObjectSelectController.h"

#include "../CanvasHost.h"

#include "../../core/NewId.h"
#include "SelectionHandles.h"
#include "../InputRouter.h"
#include "../ObjectLocator.h"
#include "../OverlayCaches.h"
#include "../UndoSink.h"
#include "../ViewportCamera.h"
#include "../../app/Settings.h"
#include "../../core/Document.h"
#include "../../core/ObjectConstraints.h"
#include "../../core/Page.h"
#include "../../layers/VectorLayer.h"
#include "../../objects/ImageObject.h"
#include "../../objects/LinkObject.h"
#include "../../objects/OcrTextObject.h"
#include "../../objects/TextBoxObject.h"

#include <QBuffer>
#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDebug>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImageReader>
#include <QLineF>
#include <QMimeData>
#include <QRegularExpression>
#include <QUrl>
#include <QtMath>

#include <algorithm>
#include <climits>
#include <cmath>
#include <set>

QList<QJsonObject> ObjectSelectController::s_objectClipboard;
QList<QPointF> ObjectSelectController::s_objectClipboardCenters;
QMap<QString, ObjectSelectController::ClipboardImageAsset>
    ObjectSelectController::s_objectClipboardAssets;
QMap<QString, ObjectSelectController::ClipboardFile>
    ObjectSelectController::s_objectClipboardFiles;

namespace {

/// Rotate @p pt around @p center (degrees); exact identity below 0.01°.
QPointF rotatePoint(const QPointF& pt, const QPointF& center, qreal angleDegrees)
{
    if (qAbs(angleDegrees) < 0.01) return pt;
    const qreal rad = qDegreesToRadians(angleDegrees);
    const qreal cosA = qCos(rad);
    const qreal sinA = qSin(rad);
    const QPointF translated = pt - center;
    return QPointF(translated.x() * cosA - translated.y() * sinA + center.x(),
                   translated.x() * sinA + translated.y() * cosA + center.y());
}

}  // namespace

ObjectSelectController::ObjectSelectController(ViewportServices& services, ObjectHost& host)
    : ToolController(services)
    , m_host(host)
    , m_objectGeometryFeedbackTimer(std::make_unique<QTimer>())
{
    m_objectGeometryFeedbackTimer->setSingleShot(true);
    m_objectGeometryFeedbackTimer->setInterval(900);
    QObject::connect(m_objectGeometryFeedbackTimer.get(), &QTimer::timeout, [this]() {
        const QRect dirty = m_objectGeometryFeedbackAnchor
            .adjusted(-16.0, -16.0, 260.0, 80.0).toAlignedRect();
        m_objectGeometryFeedbackText.clear();
        m_objectGeometryFeedbackAnchor = QRectF();
        m_services.requestRepaint(dirty);
    });
}

ObjectSelectController::~ObjectSelectController() = default;

// ============================================================================
// ToolController
// ============================================================================

void ObjectSelectController::deactivate(ToolType from, ToolType to)
{
    // Clear object selection and cancel creation when switching away from ObjectSelect tool.
    // Entering Adjust is the exception: it switches to the Highlighter precisely
    // in order to keep working on the annotation that is selected right now.
    if (from == ToolType::ObjectSelect && to != ToolType::ObjectSelect
        && !m_host.enteringAdjustMode()) {
        clearObjectSelection();
    }
}

void ObjectSelectController::press(const PointerEvent& pe)
{
    if (!document()) return;

    beginObjectPointerGesture(pe);
    const bool finger = pe.source == PointerEvent::Touch;
    if (finger) {
        m_objectGestureActionMode = ObjectActionMode::Select;  // it only comes for what is selected
    }

    // The right button is a quick inverse of the persistent mode, so a
    // right-press that lands on an object means "act on this one" rather than
    // "stack a new one on top of it". The left button in Create mode still
    // inserts wherever it is pressed.
    InsertedObject* const alternateTarget =
        (pe.source == PointerEvent::Mouse
         && m_objectGestureButton == Qt::RightButton)
        ? m_host.objectAtPoint(camera().viewportToDocument(pe.viewportPos))
        : nullptr;
    m_contextMenuObjectId = alternateTarget ? alternateTarget->id : QString();
    if (m_selectsFirst && m_objectGestureActionMode == ObjectActionMode::Create) {
        const InsertedObject* there = m_host.objectAtPoint(camera().viewportToDocument(pe.viewportPos));
        const bool atHandle = m_selectedObjects.size() == 1 && objectHandleAtPoint(pe.viewportPos) != HandleHit::None;
        if (atHandle || (there && there->type() == QLatin1String("textbox"))) {
            m_objectGestureActionMode = ObjectActionMode::Select;
        }
    }

    // The right mouse button temporarily uses the opposite action mode without
    // changing the persistent action-bar state.
    if (m_objectGestureActionMode == ObjectActionMode::Create
        && !alternateTarget) {
        PageHit hit = camera().viewportToPage(pe.viewportPos);
        if (hit.pageIndex < 0) {
            // Click not on any page - ignore in paged mode
            if (!document()->isEdgeless()) {
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "handlePointerPress_ObjectSelect: Create mode click not on page";
#endif
                cancelObjectPointerGesture();
                return;
            }
            // Edgeless: use document coordinates directly
            QPointF docPos = camera().viewportToDocument(pe.viewportPos);
            auto coord = document()->tileCoordForPoint(docPos);
            hit.pageIndex = 0;  // Placeholder - edgeless uses tiles
            hit.pagePoint = docPos - QPointF(coord.first * Document::EDGELESS_TILE_SIZE,
                                              coord.second * Document::EDGELESS_TILE_SIZE);
        }
        
        if (m_objectInsertMode == ObjectInsertMode::Image) {
            // Re-entrancy guard: see m_objectInsertDialogActive comment in
            // DocumentViewport.h. Without this, stylus presses leaked into
            // the modal QFileDialog's nested event loop on ChromeOS Crostini /
            // KDE Plasma 6 Wayland re-trigger this branch and open another
            // dialog (stack-of-dialogs crash).
            if (m_objectInsertDialogActive) {
                cancelObjectPointerGesture();
                return;
            }
            m_objectInsertDialogActive = true;
            // Open file dialog and insert image
            // Note: insertImageFromDialog() positions at viewport center for now
            // TODO: Create insertImageAtPosition() for click-to-place
            insertImageFromDialog();   // may block, or answer later
            cancelObjectPointerGesture();
        } else if (m_objectInsertMode == ObjectInsertMode::Link) {
            // Create empty LinkObject at position
            // Pass viewportPos so edgeless mode can determine correct tile
            m_host.createLinkObjectAtPosition(hit.pageIndex, hit.pagePoint, pe.viewportPos);
            cancelObjectPointerGesture();
        } else if (m_objectInsertMode == ObjectInsertMode::Text) {
            m_isCreatingTextBox = true;
            if (document() && document()->isEdgeless()) {
                m_textBoxCreateStartDoc = camera().viewportToDocument(pe.viewportPos);
            } else {
                m_textBoxCreateStartDoc = hit.pagePoint;
            }
            m_textBoxCreatePageIndex = hit.pageIndex;
            m_services.input().setPointerActive(true);
            return;
        }
        return;
    }
    
    // Phase O3.1.3: Check for resize handle click FIRST (single selection only)
    if (m_selectedObjects.size() == 1) {
        HandleHit handle = objectHandleAtPoint(pe.viewportPos, finger);
        if (handle != HandleHit::None && handle != HandleHit::Inside) {
            InsertedObject* obj = m_selectedObjects.first();
            
            // Annotations don't resize. objectHandleAtPoint() already returns
            // None for them, so this is belt and braces; the click falls
            // through to drag logic.
            if (obj->hasHandles()) {
                // Start resize operation
            m_isResizingObject = true;
            m_objectResizeHandle = handle;
            m_resizeStartViewport = pe.viewportPos;
            m_resizeOriginalSize = obj->size;
            m_resizeOriginalPosition = obj->position;  // Tile-local, for undo
            m_resizeOriginalRotation = obj->rotation;  // Phase O3.1.8.2
            m_resizeObjectPageIndex = -1;              // Resolved by the search below
            m_hasResizeTextBoxState = false;
            m_textBoxResizeActivated = false;
            m_textBoxResizeChanged = false;
            m_waitingResize.reset();
            m_resizeStepShown = true;
            if (obj->type() == QLatin1String("textbox")
                && (handle == HandleHit::Left || handle == HandleHit::Right)) {
                auto* textBox = static_cast<TextBoxObject*>(obj);
                m_resizeOriginalTextBoxState = textBox->captureState();
                m_resizeBaseTextBoxState = m_resizeOriginalTextBoxState;
                m_resizeLastAcceptedTextBoxState = m_resizeOriginalTextBoxState;
                m_hasResizeTextBoxState = true;
            }
            m_services.input().setPointerActive(true);
            
            // BF: Calculate document-global center for scale calculations
            // In edgeless mode, obj->position is tile-local, but pointer events
            // give document-global coordinates. Must use consistent coordinate system!
            QPointF docPos;
            if (document()->isEdgeless()) {
                // Find tile containing this object and add tile origin
                if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id)) {
                    QPointF tileOrigin(located.tile.first * Document::EDGELESS_TILE_SIZE,
                                       located.tile.second * Document::EDGELESS_TILE_SIZE);
                    docPos = tileOrigin + obj->position;
                }
            } else {
                // Paged: find page containing object
                // PERF FIX: Only search loaded pages to avoid triggering lazy loading
                if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id, m_services.currentPage())) {
                    docPos = camera().pagePosition(located.pageIndex) + obj->position;
                    // Cache for the per-frame page containment clamp
                    m_resizeObjectPageIndex = located.pageIndex;
                }
            }
            m_resizeObjectDocCenter = docPos + QPointF(obj->size.width() / 2.0, 
                                                        obj->size.height() / 2.0);
            
            // Phase O4.1: Capture background for fast resize rendering
            captureObjectDragBackground();
            if (m_hasResizeTextBoxState) {
                // Reflow changes line breaks and height; stretching the old
                // pixmap would visually scale text and contradict the model.
                m_dragObjectRenderedCache = QPixmap();
            }
            
            return;  // Don't start object drag
            }
            // Without handles: fall through to handle as drag instead
        }
    }
    
    // Convert to document coordinates
    QPointF docPoint = camera().viewportToDocument(pe.viewportPos);
    
    // Hit test for object
    InsertedObject* hitObject = finger ? selectedUnderFinger(pe.viewportPos) : m_host.objectAtPoint(docPoint);

    // Ctrl+Click link following (Phase 2E)
    if ((pe.modifiers & Qt::ControlModifier) && hitObject) {
        auto* textBox = dynamic_cast<TextBoxObject*>(hitObject);
        if (textBox && !textBox->text.isEmpty()) {
            QString href;

            // Strategy 1: use the same layout and coordinate transform as
            // rendering/search. The helper also handles rotated text boxes.
            bool foundLocal = false;
            QPointF localPos;
            if (document()->isEdgeless()) {
                if (const ObjectLocator::Location located = m_services.objectLocator().locate(hitObject)) {
                    const QPointF tileOrigin(
                        located.tile.first * Document::EDGELESS_TILE_SIZE,
                        located.tile.second * Document::EDGELESS_TILE_SIZE);
                    localPos =
                        docPoint - tileOrigin - textBox->position;
                    foundLocal = true;
                }
            } else {
                const int pageIdx = camera().pageAtPoint(docPoint);
                if (pageIdx >= 0) {
                    localPos =
                        docPoint - camera().pagePosition(pageIdx) - textBox->position;
                    foundLocal = true;
                }
            }
            if (foundLocal)
                href = textBox->anchorAtLocalPoint(localPos, camera().zoom());

            // Strategy 2: Regex for Markdown [text](url) links
            if (href.isEmpty()) {
                static const QRegularExpression mdLinkRx(
                    QStringLiteral("\\[([^\\]]*)\\]\\(([^)]+)\\)"));
                QRegularExpressionMatchIterator it = mdLinkRx.globalMatch(textBox->text);
                if (it.hasNext()) {
                    href = it.next().captured(2).trimmed();
                }
            }

            // Strategy 3: Regex for bare URLs (https://..., http://...)
            if (href.isEmpty()) {
                static const QRegularExpression bareUrlRx(
                    QStringLiteral("\\bhttps?://[^\\s)>]+"));
                QRegularExpressionMatch m = bareUrlRx.match(textBox->text);
                if (m.hasMatch()) {
                    href = m.captured(0).trimmed();
                }
            }

            if (!href.isEmpty()) {
                cancelObjectPointerGesture();
                QDesktopServices::openUrl(QUrl(href));
                return;
            }
        }
    }

    // Double-click: edit a user text box, or offer to convert OCR text
    static qint64 lastObjClickMs = -1;
    static QPointF lastObjClickPos;
    static int objClickCount = 0;

    const qint64 nowMs = InputSystem::nowMs();
    if (hitObject && !finger && lastObjClickMs >= 0
        && nowMs - lastObjClickMs < 400
        && QLineF(lastObjClickPos, pe.viewportPos).length() < 5.0) {
        objClickCount++;
    } else {
        objClickCount = 1;
    }
    lastObjClickMs = nowMs;
    lastObjClickPos = pe.viewportPos;

    if (objClickCount == 2 && hitObject) {
        const QString t = hitObject->type();
        if (t == QLatin1String("textbox")) {
            cancelObjectPointerGesture();
            if (!m_selectedObjects.contains(hitObject)) {
                deselectAllObjects();
                selectObject(hitObject, false);
            }
            m_host.startInlineTextEdit(
                static_cast<TextBoxObject*>(hitObject), false);
            return;
        }
        if (t == QLatin1String("ocr_text")) {
            cancelObjectPointerGesture();
            if (!m_selectedObjects.contains(hitObject)) {
                deselectAllObjects();
                selectObject(hitObject, false);
            }
            m_host.requestOcrConversion(hitObject);
            return;
        }
    }

    bool shiftHeld = (pe.modifiers & Qt::ShiftModifier);
    
    m_pressedSelectedText = false;
    if (hitObject) {
        // Check if clicking on already-selected object (start drag)
        bool alreadySelected = m_selectedObjects.contains(hitObject);
        m_pressedSelectedText = m_selectsFirst && !finger && alreadySelected && !shiftHeld && m_selectedObjects.size() == 1
            && hitObject->type() == QLatin1String("textbox");
        
        if (shiftHeld) {
            // Shift+click: toggle selection (uses API for signal emission)
            if (alreadySelected) {
                deselectObject(hitObject);
            } else {
                selectObject(hitObject, true);  // Add to selection
            }
        } else {
            // Regular click
            if (!alreadySelected) {
                // Replace selection with this object (uses API for signal emission)
                selectObject(hitObject, false);
            }
            // If already selected, keep selection (allows multi-drag)
        }
        
        // Start dragging if we have a selection
        if (!m_selectedObjects.isEmpty()) {
            // O2.3.2: Store original positions for undo, and so every move can
            // be recomputed from the start position instead of accumulated.
            // Annotations are left out: dragging one off its words leaves a
            // mark that means nothing and exports to the PDF in the wrong
            // place, which is the same reason resize and rotation refuse them.
            // Every loop that moves an object keys off this map, so omitting
            // one here is what refuses it.
            m_objectOriginalPositions.clear();
            for (InsertedObject* obj : m_selectedObjects) {
                if (obj && !LinkObject::isAnnotation(obj)) {
                    m_objectOriginalPositions[obj->id] = obj->position;
                }
            }
            
            // Nothing movable in the selection, so there is no gesture to run.
            // Returning here also skips the drag snapshot an annotation would
            // never use.
            if (!m_objectOriginalPositions.isEmpty()) {
                m_isDraggingObjects = true;
                m_objectDragStartViewport = pe.viewportPos;
                m_objectDragStartDoc = docPoint;
                m_services.input().setPointerActive(true);
                
                captureObjectDragOriginPages();
                
                // Phase O4.1: Capture background for fast drag rendering
                captureObjectDragBackground();
            }
        }
    } else {
        // Clicked on empty space
        if (!shiftHeld) {
            // Deselect all (uses API for signal emission)
            deselectAllObjects();
        }
    }
}

void ObjectSelectController::move(const PointerEvent& pe)
{
    if (!document()) return;

    // Phase 2C: Rubber-band for text box creation
    if (m_isCreatingTextBox) {
        m_services.input().setLastPointerPos(pe.viewportPos);
        m_services.requestRepaint();
        return;
    }
    
    // Phase O3.1.3: Handle resize drag
    if (m_isResizingObject) {
        // Phase O4.1.3: Throttle ALL resize/rotate processing, because a step
        // can lay out text: to one per frame, or to ~60fps with a snapshot
        m_waitingResize = pe.viewportPos;
        if (m_services.overlaysAsGeometry()
                ? !m_resizeStepShown
                : m_dragUpdateTimer.isValid()
                    && m_dragUpdateTimer.elapsed() < DRAG_UPDATE_INTERVAL_MS) {
            return;  // The next step, the next frame or the release applies it
        }
        m_dragUpdateTimer.restart();
        applyWaitingResize();
        return;
    }
    
    QPointF docPoint = camera().viewportToDocument(pe.viewportPos);
    
    if (m_isDraggingObjects && !m_selectedObjects.isEmpty()) {
        // Total delta from the drag start, NOT an incremental step: page
        // clamping would otherwise swallow movement and pin the selection to
        // the edge it first touched.
        updateObjectDrag(docPoint - m_objectDragStartDoc);
    } else {
        // Not dragging - update hover state
        InsertedObject* newHover = m_host.objectAtPoint(docPoint);
        
        if (newHover != m_hoveredObject) {
            m_hoveredObject = newHover;
            m_services.requestRepaint();  // Repaint for hover feedback
        }
    }
}

void ObjectSelectController::release(const PointerEvent& pe)
{
    if (pe.source == PointerEvent::Mouse
        && m_objectGestureButton != Qt::NoButton
        && pe.button != m_objectGestureButton) {
        if (!(pe.buttons & m_objectGestureButton)) {
            // The initiating release was lost (for example during input-source
            // interleaving). Roll back rather than leaving a stuck preview.
            cancelObjectPointerGesture();
        }
        return;
    }

    auto finishGesture = [this]() {
        m_services.input().endPointer();
        resetObjectPointerGesture();
    };

    // Phase 2C: Finalize text box creation
    if (m_isCreatingTextBox) {
        m_isCreatingTextBox = false;

        PageHit releaseHit = camera().viewportToPage(pe.viewportPos);
        QPointF releasePagePoint;
        int pageIndex = m_textBoxCreatePageIndex;

        if (document() && document()->isEdgeless()) {
            releasePagePoint = camera().viewportToDocument(pe.viewportPos);
        } else {
            releasePagePoint = (releaseHit.pageIndex == pageIndex && releaseHit.pageIndex >= 0)
                ? releaseHit.pagePoint : m_textBoxCreateStartDoc;
        }

        const QRectF rect = proposedTextBoxCreationRect(
            m_textBoxCreateStartDoc, releasePagePoint, pageIndex);

        finishGesture();
        m_host.createTextBoxAtRect(pageIndex, rect, pe.viewportPos);
        return;
    }
    
    // Phase O3.1.3: Finalize resize/rotate operation
    if (m_isResizingObject) {
        applyWaitingResize();
        InsertedObject* obj = m_selectedObjects.isEmpty() ? nullptr : m_selectedObjects.first();
        // Check if any transform property changed (position, size, or rotation)
        bool changed = m_hasResizeTextBoxState
            ? m_textBoxResizeChanged
            : obj && (obj->size != m_resizeOriginalSize ||
                      obj->position != m_resizeOriginalPosition ||
                      obj->rotation != m_resizeOriginalRotation);
        if (m_hasResizeTextBoxState && !changed && obj
            && obj->type() == QLatin1String("textbox")) {
            static_cast<TextBoxObject*>(obj)->applyState(
                m_resizeOriginalTextBoxState);
        }
        if (changed) {
            // Phase O3.1.5/O3.1.8.3: Create undo entry for resize/rotate
            bool aspectLock = true;
            if (auto* img = dynamic_cast<ImageObject*>(obj))
                aspectLock = img->maintainAspectRatio;
            
            // Mark dirty
            if (document()) {
                if (document()->isEdgeless()) {
                    // May need to relocate to different tile if position changed
                    relocateObjectsToCorrectTiles();
                    // Mark tile dirty - use cached tile coord for efficiency
                    document()->markTileDirty(m_dragObjectTileCoord);
                } else {
                    int pageIdx = m_resizeObjectPageIndex >= 0
                        ? m_resizeObjectPageIndex
                        : ((m_dragObjectPageIndex >= 0)
                            ? m_dragObjectPageIndex
                            : m_services.currentPage());
                    document()->markPageDirty(pageIdx);
                    markThumbnailDirty(pageIdx);
                    m_services.notify(ViewportEvent::PageModified, pageIdx);
                }
            }
            pushObjectResizeUndo(obj, m_resizeOriginalPosition,
                                 m_resizeOriginalSize,
                                 m_resizeOriginalRotation, aspectLock,
                                 m_hasResizeTextBoxState
                                     ? &m_resizeOriginalTextBoxState
                                     : nullptr);
            
            m_services.notify(ViewportEvent::DocumentModified);
            if (m_hasResizeTextBoxState)
                m_services.notify(ViewportEvent::TextBoxLayoutCommitted);
        }
        
        m_isResizingObject = false;
        m_objectResizeHandle = HandleHit::None;
        m_resizeObjectPageIndex = -1;
        m_hasResizeTextBoxState = false;
        m_textBoxResizeActivated = false;
        m_textBoxResizeChanged = false;
        finishGesture();
        
        // Phase O4.1: Clear background snapshot and object cache, trigger full re-render
        m_objectDragBackgroundSnapshot = QPixmap();
        m_dragObjectRenderedCache = QPixmap();
        m_services.requestRepaint();
        return;
    }
    
    if (m_isDraggingObjects) {
        // O2.3.2: Finalize drag
        // Check if any object actually moved
        bool moved = false;
        for (InsertedObject* obj : m_selectedObjects) {
            if (!obj) continue;
            auto it = m_objectOriginalPositions.find(obj->id);
            if (it != m_objectOriginalPositions.end() && it.value() != obj->position) {
                moved = true;
                break;
            }
        }
        
        if (moved) {
            // Mark pages/tiles dirty and handle tile boundary crossing
            if (document()) {
                if (document()->isEdgeless()) {
                    // O2.3.4: Handle tile boundary crossing
                    // This will relocate objects to correct tiles and mark them dirty
                    int relocated = relocateObjectsToCorrectTiles();
                    
                    // Also mark tiles dirty for objects that didn't relocate
                    // (they still moved within their tile)
                    if (relocated < m_selectedObjects.size()) {
                        // PERF: For single selection, use cached tile coord
                        if (m_selectedObjects.size() == 1 && 
                            (m_dragObjectTileCoord.first != 0 || m_dragObjectTileCoord.second != 0 ||
                             document()->getTile(0, 0))) {
                            document()->markTileDirty(m_dragObjectTileCoord);
                        } else {
                            // Multi-selection: need to search for each object's tile
                            for (InsertedObject* obj : m_selectedObjects) {
                                if (!obj) continue;
                                // Only what this drag moved; the map is the
                                // record of that, so a refused annotation in
                                // the selection dirties nothing.
                                if (!m_objectOriginalPositions.contains(obj->id)) continue;
                                if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id)) {
                                    document()->markTileDirty(located.tile);
                                }
                            }
                        }
                    }
                } else {
                    // Paged mode: relocate objects that crossed page boundaries
                    relocateObjectsToCorrectPages();
                    
                    // Safety net for objects that were already outside their
                    // page (saved by an older build, or whose origin page was
                    // not loaded when the drag started). Runs before the undo
                    // entries below so the repair is undoable.
                    for (InsertedObject* obj : m_selectedObjects) {
                        if (!obj) continue;
                        // Restricted to what this drag moved. In a mixed
                        // selection an image moving is not licence to nudge a
                        // refused annotation off the text it marks.
                        if (!m_objectOriginalPositions.contains(obj->id)) continue;
                        clampObjectToPage(obj, m_host.pageIndexForObject(obj));
                    }
                    
                    int pageIdx = (m_dragObjectPageIndex >= 0) ? m_dragObjectPageIndex : m_services.currentPage();
                    document()->markPageDirty(pageIdx);
                }
            }
            
            // Create undo entry for each moved object
            for (InsertedObject* obj : m_selectedObjects) {
                if (!obj) continue;
                auto it = m_objectOriginalPositions.find(obj->id);
                if (it == m_objectOriginalPositions.end()) continue;
                QPointF oldPos = it.value();

                Document::TileCoord oldTile = {0, 0};
                Document::TileCoord newTile = {0, 0};
                int oldPageIdx = -1;
                int newPageIdx = -1;

                if (document()->isEdgeless()) {
                    if (m_selectedObjects.size() == 1) {
                        newTile = m_dragObjectTileCoord;
                    } else {
                        if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id)) {
                            newTile = located.tile;
                        }
                    }
                    oldTile = newTile;
                } else {
                    // Per-object origin recorded at drag start. The cached
                    // m_dragObjectPageIndex only covers single selections, so
                    // a multi-select drag across pages used to record the
                    // wrong source page in the undo entry.
                    int srcPage = (m_dragObjectPageIndex >= 0) ? m_dragObjectPageIndex : m_services.currentPage();
                    oldPageIdx = m_objectOriginalPageIndices.value(obj->id, srcPage);
                    
                    // Where it ended up (relocation may have moved it). Loaded
                    // pages only - Document::page() loads from disk on demand,
                    // so a full sweep would page in the whole notebook.
                    newPageIdx = m_host.pageIndexForObject(obj);
                    if (newPageIdx < 0) newPageIdx = oldPageIdx;
                }

                if (oldPos != obj->position || oldPageIdx != newPageIdx) {
                    pushObjectMoveUndo(obj, oldPos, m_services.currentPage(), oldTile, newTile,
                                       oldPageIdx, newPageIdx);
                    if (!document()->isEdgeless()) {
                        markThumbnailDirty(oldPageIdx >= 0 ? oldPageIdx : m_services.currentPage());
                        if (newPageIdx >= 0 && newPageIdx != oldPageIdx)
                            markThumbnailDirty(newPageIdx);
                    }
                }
            }
        }
        
        // Clear original positions
        m_objectOriginalPositions.clear();
        m_objectOriginalPageIndices.clear();
        m_isDraggingObjects = false;
        
        if (moved)
            m_services.notify(ViewportEvent::DocumentModified);

        // Phase O4.1: Clear background snapshot and object cache, trigger full re-render
        m_objectDragBackgroundSnapshot = QPixmap();
        m_dragObjectRenderedCache = QPixmap();
        m_services.requestRepaint();

        if (std::exchange(m_pressedSelectedText, false) && !moved && m_selectedObjects.size() == 1) {
            finishGesture();
            m_host.startInlineTextEdit(static_cast<TextBoxObject*>(m_selectedObjects.first()), false);
            return;
        }
    }
    
    finishGesture();
}

bool ObjectSelectController::escapeGesture()
{
    // Priority 2: Cancel an in-progress ObjectSelect gesture.
    if (m_isCreatingTextBox || m_isDraggingObjects || m_isResizingObject) {
        cancelObjectPointerGesture();
        return true;
    }
    return false;
}

bool ObjectSelectController::escapeSelection()
{
    // Priority 4: Deselect objects or clear object clipboard
    if (hasSelectedObjects() || !s_objectClipboard.isEmpty()) {
        cancelObjectSelectAction();
        return true;
    }
    return false;
}

bool ObjectSelectController::selectAll()
{
    if (!document() || gestureInFlight()) {
        return false;
    }
    deselectAllObjects();
    const auto add = [this](Page* container, int layer, const QRectF& seen) {
        if (!container) {
            return;
        }
        for (const auto& object : container->objects) {
            if (object && object->visible && object->layerAffinity == layer - 1
                && (seen.isNull() || seen.intersects(object->boundingRect()))) {
                selectObject(object.get(), true);
            }
        }
    };
    if (document()->isEdgeless()) {
        const QRectF seen = camera().visibleRect();
        for (const Document::TileCoord& at : document()->tilesInRect(seen)) {
            add(document()->getTile(at.first, at.second), m_services.edgelessActiveLayer(),
                seen.translated(-StrokeTiles::tileOrigin(at)));
        }
    } else if (Page* page = document()->page(m_services.currentPage())) {
        add(page, page->activeLayerIndex, QRectF());
    }
    m_services.requestRepaint();
    return hasSelectedObjects();
}

void ObjectSelectController::copy()
{
    // An annotation's copyable content is its text, not the object. The
    // object itself carries link slots that mean nothing at a second
    // location, which is why it has no object-copy path at all.
    if (m_host.selectedLinkForBar()) {
        m_host.copyAnnotationText();
    } else if (hasSelectedObjects()) {
        copySelectedObjects();
    }
}

void ObjectSelectController::cut()
{
    // Gated the way the context menu's Cut is, so the key and the menu
    // offer it on exactly the same selections. A link is excluded
    // because cutting is an object operation and a link has none; its
    // text is reachable through Copy.
    if (!m_host.selectedLinkForBar() && hasSelectedObjects()) {
        copy();
        deleteSelection();
    }
}

void ObjectSelectController::paste()
{
    pasteForObjectSelect();
}

void ObjectSelectController::deleteSelection()
{
    if (hasSelectedObjects()) {
        deleteSelectedObjects();
    }
}

bool ObjectSelectController::claimsOffPagePress(const PointerEvent& pe) const
{
    // The rotate handle sits above the object's top edge, so it is
    // off-page by construction for an object at the top of a page.
    if (m_selectedObjects.size() == 1
        && objectHandleAtPoint(pe.viewportPos) != HandleHit::None) {
        return true;
    }
    // Positions are clamped to the page, but rotation can push the
    // visual bounds past the edge.
    return m_host.objectAtPoint(camera().viewportToDocument(pe.viewportPos)) != nullptr;
}

void ObjectSelectController::offPageTap(Qt::KeyboardModifiers modifiers)
{
    const bool shiftHeld = (modifiers & Qt::ShiftModifier);
    if (!shiftHeld && !m_selectedObjects.isEmpty()) {
        deselectAllObjects();
    }
}

void ObjectSelectController::contributeOverlays(OverlayList& out, OverlaySlot slot)
{
    // Object selection: boxes, handles, hover (O2). Drawn under any tool
    // while something is selected (the Highlighter selects annotations).
    // Left out while its background snapshot is captured (O4.1).
    if (slot == OverlaySlot::Selection
        && (m_services.currentTool() == ToolType::ObjectSelect || !m_selectedObjects.isEmpty())
        && !m_skipSelectedObjectRendering) {
        if (selectionIsLifted()) {
            addSelectedObjectsOverlays(out);
        } else {
            addObjectSelectionOverlays(out);
        }
    }
    if (slot == OverlaySlot::Selection && m_isResizingObject && !m_resizeStepShown) {
        m_resizeStepShown = true;
        if (m_waitingResize) {
            // Not here: laying out text and moving bars has no place in a paint
            QTimer::singleShot(0, m_services.context(), [this] {
                if (m_waitingResize && m_isResizingObject) {
                    applyWaitingResize();
                }
            });
        }
    }
}

void ObjectSelectController::updateCursor()
{
    // The tool's only cursor distinction: annotations refuse to be dragged,
    // and with no move cursor to withhold, saying so needs a cursor of its
    // own. Reaches mouse users only - a pen or a finger shows no cursor -
    // so the refusal itself is what carries the behaviour.
    const QPointF pos = m_services.canvasHost().canvasFromGlobal(QCursor::pos());
    m_services.setToolCursor(pointerOverUndraggableAnnotation(pos) ? Qt::ForbiddenCursor
                                                                   : Qt::ArrowCursor);
}

// ============================================================================
// Selection
// ============================================================================

ObjectSelectController::ObjectActionMode
ObjectSelectController::effectiveObjectActionModeForPointer(
    ObjectActionMode persistentMode,
    PointerEvent::Source source,
    Qt::MouseButton button)
{
    if (source == PointerEvent::Mouse && button == Qt::RightButton) {
        return persistentMode == ObjectActionMode::Select
            ? ObjectActionMode::Create
            : ObjectActionMode::Select;
    }
    return persistentMode;
}

bool ObjectSelectController::takesAlternateButton(Qt::MouseButton button) const
{
    return button == Qt::RightButton;
}

bool ObjectSelectController::tracksAlternateDrag(Qt::MouseButtons buttons) const
{
    return (buttons & Qt::RightButton) && !m_host.inlineEditorClaimsContextMenu();
}

void ObjectSelectController::hover(QPointF viewportPos)
{
    Q_UNUSED(viewportPos);
    updateCursor();
}

bool ObjectSelectController::contextMenu(const QPoint& viewportPos, const QPoint& globalPos)
{
    Q_UNUSED(viewportPos);
    const QString target = m_contextMenuObjectId;
    m_contextMenuObjectId.clear();
    // Only a right-press that landed on an object opens a menu. Pressing
    // bare page is how a new object gets created, and that must not be
    // interrupted by one.
    if (!target.isEmpty()
        && m_services.objectLocator().locate(target, m_services.currentPage()).object) {
        m_host.showObjectContextMenu(globalPos);
    }
    return true;
}

bool ObjectSelectController::releaseObject(const InsertedObject* obj)
{
    if (m_hoveredObject == obj) {
        m_hoveredObject = nullptr;
    }
    return m_selectedObjects.removeAll(const_cast<InsertedObject*>(obj)) > 0;
}

bool ObjectSelectController::dropSelectionSilently()
{
    const bool hadSelection = !m_selectedObjects.isEmpty();
    m_selectedObjects.clear();
    m_hoveredObject = nullptr;
    return hadSelection;
}

void ObjectSelectController::selectObject(InsertedObject* obj, bool addToSelection)
{
    if (!obj) return;

    // Commit a pending description edit while its object is still the selected
    // one. Doing this after the selection moves would apply the text to the
    // newly selected object instead.
    m_host.closeLinkObjectBarPopups(true);

    bool changed = false;
    
    if (!addToSelection) {
        // Replace selection
        if (m_selectedObjects.size() != 1 || !m_selectedObjects.contains(obj)) {
            m_selectedObjects.clear();
            m_selectedObjects.append(obj);
            changed = true;
        }
    } else {
        // Add to selection
        if (!m_selectedObjects.contains(obj)) {
            m_selectedObjects.append(obj);
            changed = true;
        }
    }
    
    if (changed) {
        m_host.closeTextBoxFormatPopups(true);
        m_host.finishTextBoxFormatInteraction(true);
        m_services.notify(ViewportEvent::ObjectSelectionChanged);
        
        // Phase C.2.4: Auto-switch insert mode based on selected object type.
        // Assign directly rather than calling setObjectInsertMode(): selection
        // happens during a Select press, and the public setter intentionally
        // cancels active gestures initiated by an external mode change.
        if (m_selectedObjects.size() == 1) {
            InsertedObject* selected = m_selectedObjects.first();
            ObjectInsertMode newMode = m_objectInsertMode;
            
            if (selected->type() == "image") {
                newMode = ObjectInsertMode::Image;
            } else if (selected->type() == "link") {
                newMode = ObjectInsertMode::Link;
            } else if (selected->type() == "textbox") {
                newMode = ObjectInsertMode::Text;
            }
            
            if (newMode != m_objectInsertMode) {
                m_objectInsertMode = newMode;
                m_services.notify(ViewportEvent::ObjectInsertModeChanged);
            }
        }
        
        m_services.requestRepaint();
    }
}

void ObjectSelectController::deselectObject(InsertedObject* obj)
{
    if (!obj) return;
    
    if (m_selectedObjects.contains(obj)) {
        m_host.closeTextBoxFormatPopups(true);
        m_host.closeLinkObjectBarPopups(true);
        m_host.finishTextBoxFormatInteraction(true);
    }
    if (m_selectedObjects.removeOne(obj)) {
        m_services.notify(ViewportEvent::ObjectSelectionChanged);
        m_services.requestRepaint();
    }
}

void ObjectSelectController::deselectAllObjects()
{
    if (hasActiveObjectPointerGesture()) {
        cancelObjectPointerGesture();
    }

    // Commit before the early return: page deletion deselects first and then
    // snapshots the page, so committing here is what puts in-progress text into
    // the undo snapshot instead of losing it behind a still-visible editor.
    if (m_host.inlineEditActive())
        m_host.commitInlineTextEdit();
    // Adjust's target is the selection, and its gestures are already applied to
    // the mark, so the session has to land its undo entry here for the same
    // reason.
    m_host.commitHighlightAdjust();

    if (m_selectedObjects.isEmpty()) return;

    m_host.closeTextBoxFormatPopups(true);
    m_host.closeLinkObjectBarPopups(true);
    m_host.finishTextBoxFormatInteraction(true);
    m_selectedObjects.clear();
    for (int p : m_pendingThumbnailPages)
        m_services.notify(ViewportEvent::PageModified, p);
    m_pendingThumbnailPages.clear();
    m_services.notify(ViewportEvent::ObjectSelectionChanged);
    m_services.requestRepaint();
}

void ObjectSelectController::deselectObjectById(const QString& objectId)
{
    for (int i = static_cast<int>(m_selectedObjects.size()) - 1; i >= 0; --i) {
        if (m_selectedObjects[i] && m_selectedObjects[i]->id == objectId) {
            m_host.closeTextBoxFormatPopups(true);
            m_host.closeLinkObjectBarPopups(true);
            m_host.finishTextBoxFormatInteraction(true);
            m_selectedObjects.removeAt(i);
            m_services.notify(ViewportEvent::ObjectSelectionChanged);
            m_services.requestRepaint();
            return;
        }
    }
}

void ObjectSelectController::clearObjectSelection()
{
    // The inline editor is anchored to a selected object, so it cannot outlive
    // the selection: leaving it up would float a live editor over a canvas with
    // nothing selected and silently drop whatever the user typed next.
    if (m_host.inlineEditActive())
        m_host.commitInlineTextEdit();
    // Same reasoning for Adjust: its target is the selected annotation.
    m_host.commitHighlightAdjust();

    m_host.closeTextBoxFormatPopups(true);
    m_host.closeLinkObjectBarPopups(true);
    m_host.finishTextBoxFormatInteraction(true);
    cancelObjectPointerGesture();

    bool hadSelection = !m_selectedObjects.isEmpty();
    m_selectedObjects.clear();
    m_hoveredObject = nullptr;
    if (hadSelection) {
        for (int p : m_pendingThumbnailPages)
            m_services.notify(ViewportEvent::PageModified, p);
        m_pendingThumbnailPages.clear();
        m_services.notify(ViewportEvent::ObjectSelectionChanged);
    }
    m_services.requestRepaint();
}

void ObjectSelectController::cancelObjectSelectAction()
{
    // Step 1: If objects are selected, deselect them
    if (!m_selectedObjects.isEmpty()) {
        deselectAllObjects();
        return;
    }
    
    // Step 2: If no objects selected but clipboard has content, clear clipboard
    if (!s_objectClipboard.isEmpty()) {
        clearObjectClipboard();
    }
}

void ObjectSelectController::clearObjectClipboard()
{
    if (s_objectClipboard.isEmpty()) return;
    
    s_objectClipboard.clear();
    s_objectClipboardAssets.clear();
    s_objectClipboardFiles.clear();
    m_services.notify(ViewportEvent::ObjectClipboardChanged);
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "clearObjectClipboard: Object clipboard cleared";
#endif
}

bool ObjectSelectController::pointerOverUndraggableAnnotation(const QPointF& viewportPos) const
{
    if (m_services.currentTool() != ToolType::ObjectSelect) return false;
    // Mid-gesture the cursor belongs to whatever is being dragged.
    if (m_isDraggingObjects || m_isResizingObject) return false;
    if (m_selectedObjects.isEmpty()) return false;

    InsertedObject* under = m_host.objectAtPoint(camera().viewportToDocument(viewportPos));
    if (!under || !LinkObject::isAnnotation(under)) return false;

    // Selected ones only, which is where a drag would otherwise begin. Pressing
    // an unselected annotation to select it works fine, so refusing there would
    // be a lie about what the click does.
    if (!m_selectedObjects.contains(under)) return false;

    // And only when the whole selection is refused. In a mixed selection a
    // press here still drags the movable members, so the gesture is not refused
    // and advertising it as such would be the same kind of lie.
    for (InsertedObject* obj : m_selectedObjects) {
        if (obj && !LinkObject::isAnnotation(obj)) return false;
    }
    return true;
}

// ============================================================================
// Pointer gesture, drag and resize
// ============================================================================

bool ObjectSelectController::hasActiveObjectPointerGesture() const
{
    return m_services.currentTool() == ToolType::ObjectSelect
        && (m_services.input().pointerActive() || m_objectGestureButton != Qt::NoButton
            || m_isCreatingTextBox || m_isDraggingObjects || m_isResizingObject);
}

void ObjectSelectController::beginObjectPointerGesture(const PointerEvent& pe)
{
    m_objectGestureButton =
        pe.source == PointerEvent::Mouse ? pe.button : Qt::NoButton;
    m_objectGestureActionMode = effectiveObjectActionModeForPointer(
        m_objectActionMode, pe.source, pe.button);
}

void ObjectSelectController::cancelObjectPointerGesture()
{
    // Drag and resize previews mutate the live object. Restore their snapshots
    // so Escape, a tool switch, or a mode switch is a true cancellation rather
    // than an untracked document edit with no undo entry or dirty signal.
    if (m_isDraggingObjects) {
        for (InsertedObject* obj : m_selectedObjects) {
            if (!obj) continue;
            auto it = m_objectOriginalPositions.constFind(obj->id);
            if (it != m_objectOriginalPositions.constEnd()) {
                obj->position = *it;
            }
        }
    }

    if (m_isResizingObject && !m_selectedObjects.isEmpty()) {
        if (InsertedObject* obj = m_selectedObjects.first()) {
            if (m_hasResizeTextBoxState
                && obj->type() == QLatin1String("textbox")) {
                static_cast<TextBoxObject*>(obj)->applyState(
                    m_resizeOriginalTextBoxState);
            } else {
                obj->position = m_resizeOriginalPosition;
                obj->size = m_resizeOriginalSize;
                obj->rotation = m_resizeOriginalRotation;
            }
        }
    }

    noteChangingObjects();  // back to where they were
    m_isDraggingObjects = false;
    m_isCreatingTextBox = false;
    m_isResizingObject = false;
    m_objectResizeHandle = HandleHit::None;
    m_resizeObjectPageIndex = -1;
    m_hasResizeTextBoxState = false;
    m_textBoxResizeActivated = false;
    m_textBoxResizeChanged = false;
    m_objectOriginalPositions.clear();
    m_objectOriginalPageIndices.clear();
    m_waitingResize.reset();
    m_objectDragBackgroundSnapshot = QPixmap();
    m_dragObjectRenderedCache = QPixmap();
    m_services.abortPointerSequence();
    resetObjectPointerGesture();
    m_services.requestRepaint();
}

void ObjectSelectController::resetObjectPointerGesture()
{
    m_objectGestureButton = Qt::NoButton;
    m_objectGestureActionMode = m_objectActionMode;
}

void ObjectSelectController::captureObjectDragOriginPages()
{
    m_objectOriginalPageIndices.clear();
    if (!document() || document()->isEdgeless()) {
        return;
    }
    
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        if (const ObjectLocator::Location located =
                m_services.objectLocator().locate(obj->id, m_services.currentPage())) {
            m_objectOriginalPageIndices[obj->id] = located.pageIndex;
        }
    }
}

void ObjectSelectController::updateObjectDrag(const QPointF& totalDelta)
{
    if (m_selectedObjects.isEmpty()) {
        return;
    }
    
    // Unclamped ("free") bounding box of the whole selection, in document
    // coordinates. Objects still hold their origin page's local coordinates --
    // ownership only changes on release.
    QRectF freeGroupRect;
    bool haveGroupRect = false;
    int sharedOriginPage = -1;
    bool oneOriginPage = true;
    
    const bool paged = document() && !document()->isEdgeless();
    
    if (paged) {
        for (InsertedObject* obj : m_selectedObjects) {
            if (!obj) continue;
            auto posIt = m_objectOriginalPositions.constFind(obj->id);
            if (posIt == m_objectOriginalPositions.constEnd()) continue;
            
            int originPage = m_objectOriginalPageIndices.value(obj->id, -1);
            if (originPage < 0) continue;
            
            if (sharedOriginPage < 0) {
                sharedOriginPage = originPage;
            } else if (sharedOriginPage != originPage) {
                oneOriginPage = false;
            }
            
            QRectF objRect(camera().pagePosition(originPage) + *posIt + totalDelta, obj->size);
            freeGroupRect = haveGroupRect ? freeGroupRect.united(objRect) : objRect;
            haveGroupRect = true;
        }
    }
    
    if (paged && !oneOriginPage) {
        // A selection spanning several pages has no single target page, and its
        // bounding box is larger than any page. Clamping that box would yank
        // the whole group to a page centre, so clamp each object against the
        // page it came from instead. The trade-off is that such a selection
        // cannot be carried onto another page in one drag.
        for (InsertedObject* obj : m_selectedObjects) {
            if (!obj) continue;
            auto posIt = m_objectOriginalPositions.constFind(obj->id);
            if (posIt == m_objectOriginalPositions.constEnd()) continue;
            
            const int page = m_objectOriginalPageIndices.value(obj->id, -1);
            obj->position = clampObjectPositionToPage(page, *posIt + totalDelta, obj->size);
            if (page >= 0 && standsOnLines(obj)) {
                obj->position = onPaper(obj->position, obj->size, paperFor(page), document()->pageSizeAt(page));
            }
        }
    } else {
        // Correction that keeps the selection inside a page. Stays zero in
        // edgeless mode, which has no edges to clamp against.
        QPointF correction;
        int onPage = -1;
        
        if (haveGroupRect) {
            // Resolve the target page from the FREE centre, not the clamped
            // one: that is what lets a drag carry the selection across a page
            // gap onto the next page instead of sticking at the edge.
            int targetPage = camera().nearestPageToPoint(freeGroupRect.center());
            
            if (targetPage >= 0) {
                onPage = targetPage;
                QRectF localRect = freeGroupRect.translated(-camera().pagePosition(targetPage));
                correction = ObjectConstraints::correctionToPage(
                    localRect, document()->pageSizeAt(targetPage));
            }
        }
        
        QPointF appliedDelta = totalDelta + correction;
        const QPointF snap = dragOntoLines(appliedDelta, onPage);
        // Others that are selected with it stay on the page
        if (m_selectedObjects.size() == 1 || onPage < 0
            || ObjectConstraints::correctionToPage(freeGroupRect.translated(correction + snap - camera().pagePosition(onPage)),
                                                   document()->pageSizeAt(onPage)).manhattanLength() < 0.01) {
            appliedDelta += snap;
        }
        for (InsertedObject* obj : m_selectedObjects) {
            if (!obj) continue;
            auto posIt = m_objectOriginalPositions.constFind(obj->id);
            if (posIt == m_objectOriginalPositions.constEnd()) continue;
            obj->position = *posIt + appliedDelta;
        }
    }
    
    // Note: Page/tile dirty marking is done on drag release (O2.3.2)
    // to avoid marking dirty on every micro-movement during drag.
    // Tile boundary crossing is handled in O2.3.4.
    m_host.updateTextBoxFormatBarGeometry();
    m_host.updateLinkObjectBarGeometry();
    
    // Phase O4.1.3: Throttle updates to ~60fps
    // High-DPI mice/tablets can send 100s of events per second.
    // Only trigger repaint if enough time has passed since last update. A
    // canvas with a surface does that itself: one frame per refresh.
    if (m_services.overlaysAsGeometry() || !m_dragUpdateTimer.isValid() ||
        m_dragUpdateTimer.elapsed() >= DRAG_UPDATE_INTERVAL_MS) {
        m_dragUpdateTimer.restart();
        m_services.requestRepaint();
    }
    // If throttled, the final position will be rendered on pointer release.
}

// ----- On the lines of the paper -----

ObjectSelectController::Paper ObjectSelectController::paperFor(int pageIndex) const
{
    if (!document() || !m_selectsFirst || !Settings::get(Option::textOnLines)) {
        return {};
    }
    Page::BackgroundType type = document()->defaultBackgroundType;
    int grid = document()->defaultGridSpacing, lines = document()->defaultLineSpacing;
    if (!document()->isEdgeless()) {
        const Page* page = pageIndex >= 0 && pageIndex < document()->pageCount() ? document()->page(pageIndex) : nullptr;
        if (!page) {
            return {};
        }
        type = page->backgroundType;
        grid = page->gridSpacing;
        lines = page->lineSpacing;
    }
    constexpr int kFinest = 4;
    if (type == Page::BackgroundType::Grid && grid >= kFinest) {
        return {qreal(grid), qreal(grid)};
    }
    if (type == Page::BackgroundType::Lines && lines >= kFinest) {
        return {0.0, qreal(lines)};
    }
    return {};
}

qreal ObjectSelectController::newTextSize(const Paper& paper)
{
    return qBound(4.0, paper.line > 0.0 && !Settings::has(Option::textSize) ? StyledText::sizeForLines(paper.line)
                                                                            : Settings::get(Option::textSize), 400.0);
}

QPointF ObjectSelectController::onPaper(const QPointF& corner, const QSizeF& size, const Paper& paper, const QSizeF& page)
{
    constexpr qreal kTile = Document::EDGELESS_TILE_SIZE;
    const auto nearest = [](qreal at, qreal length, qreal step, qreal end) {
        if (step <= 0.0) {
            return at;
        }
        if (end <= 0.0) {
            const qreal tile = kTile * std::floor(at / kTile);
            const qreal line = tile + step * std::round((at - tile) / step);
            return line > tile + kTile || tile + kTile - at < std::abs(line - at) ? tile + kTile : line;
        }
        const qreal last = step * std::floor((end - length) / step + 0.001);
        return qMax(0.0, qMin(step * std::round(at / step), last));
    };
    return {nearest(corner.x(), size.width(), paper.column, page.width()),
            nearest(corner.y(), size.height(), paper.line, page.height())};
}

bool ObjectSelectController::standsOnLines(const InsertedObject* object)
{
    return object && object->type() == QLatin1String("textbox") && object->rotation == 0.0
        && static_cast<const TextBoxObject*>(object)->isOnLines();
}

QPointF ObjectSelectController::originOf(const InsertedObject* object, int pageIndex) const
{
    if (!document()->isEdgeless()) {
        return camera().pagePosition(pageIndex);
    }
    const ObjectLocator::Location located = m_services.objectLocator().locate(object);
    return located ? QPointF(located.tile.first, located.tile.second) * Document::EDGELESS_TILE_SIZE : QPointF();
}

QPointF ObjectSelectController::dragOntoLines(const QPointF& delta, int targetPage) const
{
    const auto first = std::find_if(m_selectedObjects.cbegin(), m_selectedObjects.cend(), [this](const InsertedObject* obj) {
        return standsOnLines(obj) && m_objectOriginalPositions.contains(obj->id);
    });
    const bool canvas = document() && document()->isEdgeless();
    if (first == m_selectedObjects.cend() || (!canvas && targetPage < 0)) {
        return {};
    }
    const InsertedObject* text = *first;
    const QPointF target = canvas ? QPointF() : camera().pagePosition(targetPage);
    const QPointF at = originOf(text, m_objectOriginalPageIndices.value(text->id, -1))
        + m_objectOriginalPositions.value(text->id) + delta - target;
    return onPaper(at, text->size, paperFor(targetPage), canvas ? QSizeF() : document()->pageSizeAt(targetPage)) - at;
}

void ObjectSelectController::noteChangingObjects() const
{
    if ((!m_isDraggingObjects && !m_isResizingObject) || !document() || !document()->isEdgeless()) {
        return;
    }
    for (const InsertedObject* obj : m_selectedObjects) {
        if (const ObjectLocator::Location located =
                obj ? m_services.objectLocator().locate(obj) : ObjectLocator::Location()) {
            document()->noteObjectsChanged(located.tile);
        }
    }
}

void ObjectSelectController::moveSelectedObjects(const QPointF& delta)
{
    if (m_selectedObjects.isEmpty() || delta.isNull()) {
        return;
    }
    
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        // An annotation's geometry belongs to the text it marks, the same
        // reason the drag path refuses it. Unused today, but this is where a
        // keyboard nudge would land and would otherwise reopen the hole.
        if (LinkObject::isAnnotation(obj)) continue;
        obj->position += delta;
        clampObjectToPage(obj, m_host.pageIndexForObject(obj));
    }
    m_host.updateTextBoxFormatBarGeometry();
    m_host.updateLinkObjectBarGeometry();
    
    if (!m_dragUpdateTimer.isValid() || 
        m_dragUpdateTimer.elapsed() >= DRAG_UPDATE_INTERVAL_MS) {
        m_dragUpdateTimer.restart();
        m_services.requestRepaint();
    }
}

void ObjectSelectController::updateObjectResize(const QPointF& currentViewport)
{
    // Phase O3.1.4: Resize logic implementation
    // BF-Rotation: Fixed to work correctly with rotated objects by converting
    // delta to local coordinates (same approach as lasso updateScaleFromHandle)
    
    if (m_selectedObjects.size() != 1) return;
    InsertedObject* obj = m_selectedObjects.first();
    if (!obj) return;
    
    // Annotations don't resize - only move is allowed. An icon-only annotation
    // has a fixed 24x24 badge, and a highlight's bounds are its text rects, so
    // either way resizing would only distort it.
    if (!obj->hasHandles()) {
        return;
    }
    
    // Convert positions to document coordinates
    QPointF currentDoc = camera().viewportToDocument(currentViewport);
    
        // -----------------------------------------------------------------
        // Rotation (Phase O3.1.8.1): Rotate object around its center
        // -----------------------------------------------------------------
    if (m_objectResizeHandle == HandleHit::Rotate) {
        // BF: Use m_resizeObjectDocCenter (document-global) for consistent coordinates
        // with the pointer position from camera().viewportToDocument()
            
            // Angle from center to current pointer (in document coords)
            // atan2 returns radians, with 0 pointing right (+X), positive going counterclockwise
            // We add 90° because the rotation handle starts above the object (at 12 o'clock)
            qreal angle = qRadiansToDegrees(
            qAtan2(currentDoc.y() - m_resizeObjectDocCenter.y(), 
                   currentDoc.x() - m_resizeObjectDocCenter.x())
            ) + 90.0;
            
            // Normalize to 0-360 range
            while (angle < 0) angle += 360.0;
            while (angle >= 360) angle -= 360.0;
            
            // Snap to 15° increments by default
            // TODO O3.1.8.1: Check Shift key for free rotation (no snap)
            angle = qRound(angle / 15.0) * 15.0;
            
            obj->rotation = angle;
            
            // Rotation leaves position/size alone, but clamp anyway so a
            // rotated object near an edge can never end up unreachable.
            clampObjectToPage(obj, m_resizeObjectPageIndex);
            m_host.updateTextBoxFormatBarGeometry();
            m_host.updateLinkObjectBarGeometry();
            return;  // Don't apply resize logic below
        }
    
    // -----------------------------------------------------------------
    // Scale: Use same approach as lasso selection (updateScaleFromHandle)
    // Convert delta to local coordinates using inverse rotation
    // -----------------------------------------------------------------
    
    // BF: Use m_resizeObjectDocCenter (document-global) for scale factor calculation
    // because the pointer position from camera().viewportToDocument() is document-global.
    // In edgeless mode, m_resizeOriginalPosition is tile-local but currentDoc is
    // document-global - this mismatch caused extreme scaling jumps!
    
    // Tile-local center (for final position calculation - obj->position is tile-local)
    QPointF center = m_resizeOriginalPosition + 
                     QPointF(m_resizeOriginalSize.width() / 2.0, 
                             m_resizeOriginalSize.height() / 2.0);
    
    // Original half-sizes (distances from center to edges in local space)
    qreal halfW = m_resizeOriginalSize.width() / 2.0;
    qreal halfH = m_resizeOriginalSize.height() / 2.0;
    
    // Get current pointer position relative to document-global center
    // (both values are now in document coordinates)
    qreal dx = currentDoc.x() - m_resizeObjectDocCenter.x();
    qreal dy = currentDoc.y() - m_resizeObjectDocCenter.y();
    
    // Convert to local coordinates using inverse rotation
    // (same math as lasso updateScaleFromHandle)
    qreal rotRad = qDegreesToRadians(m_resizeOriginalRotation);
    qreal cosR = qCos(-rotRad);  // Inverse rotation
    qreal sinR = qSin(-rotRad);
    qreal localX = dx * cosR - dy * sinR;
    qreal localY = dx * sinR + dy * cosR;

    if (m_hasResizeTextBoxState
        && (m_objectResizeHandle == HandleHit::Left
            || m_objectResizeHandle == HandleHit::Right)) {
        auto* textBox = static_cast<TextBoxObject*>(obj);
        qreal proposedWidth = m_objectResizeHandle == HandleHit::Right
            ? localX + halfW
            : halfW - localX;
        proposedWidth = qMax(TextBoxObject::MINIMUM_WIDTH, proposedWidth);
        if (document() && !document()->isEdgeless()
            && m_resizeObjectPageIndex >= 0) {
            proposedWidth = qMin(
                proposedWidth,
                qMax<qreal>(TextBoxObject::MINIMUM_WIDTH,
                            document()->pageSizeAt(
                                m_resizeObjectPageIndex).width()));
        }

        if (const Paper paper = paperFor(m_resizeObjectPageIndex); paper.column > 0.0 && standsOnLines(obj)) {
            // The edge goes from one column to the next
            const bool canvas = document()->isEdgeless();
            const qreal origin = canvas ? originOf(obj, -1).x() : 0.0;
            const qreal left = origin + m_resizeOriginalPosition.x(), right = left + m_resizeOriginalSize.width();
            const qreal end = canvas ? 0.0 : document()->pageSizeAt(m_resizeObjectPageIndex).width();
            const auto column = [&](qreal x) { return onPaper({x, 0.0}, QSizeF(0, 0), paper, QSizeF(end, 0.0)).x(); };
            proposedWidth = m_objectResizeHandle == HandleHit::Right ? column(left + proposedWidth) - left
                                                                     : right - column(right - proposedWidth);
            while (proposedWidth < TextBoxObject::MINIMUM_WIDTH) {
                proposedWidth += paper.column;
            }
        }

        if (!m_textBoxResizeActivated
            && qAbs(proposedWidth - m_resizeOriginalSize.width()) < 0.01) {
            return;
        }

        if (!m_textBoxResizeActivated) {
            textBox->applyState(m_resizeOriginalTextBoxState);
            if (textBox->usesLegacyLayout())
                textBox->upgradeToCurrentLayout();
            m_resizeBaseTextBoxState = textBox->captureState();
            m_resizeLastAcceptedTextBoxState =
                m_resizeOriginalTextBoxState;
            m_textBoxResizeActivated = true;
        }

        textBox->applyState(m_resizeBaseTextBoxState);
        textBox->reflowToWidth(proposedWidth);
        TextBoxState candidate = textBox->captureState();

        auto rotatedObjectPoint = [](const TextBoxState& state,
                                     const QPointF& localPoint) {
            const QPointF center(
                state.size.width() / 2.0, state.size.height() / 2.0);
            const QPointF delta = localPoint - center;
            const qreal radians = qDegreesToRadians(state.rotation);
            const QPointF rotated(
                delta.x() * qCos(radians) - delta.y() * qSin(radians),
                delta.x() * qSin(radians) + delta.y() * qCos(radians));
            return state.position + center + rotated;
        };
        auto positionForAnchoredPoint = [](const TextBoxState& state,
                                           const QPointF& localPoint,
                                           const QPointF& targetPoint) {
            const QPointF center(
                state.size.width() / 2.0, state.size.height() / 2.0);
            const QPointF delta = localPoint - center;
            const qreal radians = qDegreesToRadians(state.rotation);
            const QPointF rotated(
                delta.x() * qCos(radians) - delta.y() * qSin(radians),
                delta.x() * qSin(radians) + delta.y() * qCos(radians));
            return targetPoint - center - rotated;
        };

        const bool resizingRight =
            m_objectResizeHandle == HandleHit::Right;
        const QPointF originalAnchor = rotatedObjectPoint(
            m_resizeOriginalTextBoxState,
            resizingRight
                ? QPointF(0.0, 0.0)
                : QPointF(m_resizeOriginalTextBoxState.size.width(), 0.0));
        const QPointF candidateLocalAnchor = resizingRight
            ? QPointF(0.0, 0.0)
            : QPointF(candidate.size.width(), 0.0);
        candidate.position = positionForAnchoredPoint(
            candidate, candidateLocalAnchor, originalAnchor);

        if (!m_host.textBoxGeometryProposalAllowed(
                m_resizeOriginalTextBoxState, candidate,
                m_resizeObjectPageIndex)) {
            textBox->applyState(m_resizeLastAcceptedTextBoxState);
            showObjectGeometryFeedback(
                QCoreApplication::translate("DocumentViewport", "Text box cannot grow beyond the page"),
                objectBoundsInViewport(textBox));
            m_host.updateTextBoxFormatBarGeometry();
            return;
        }

        textBox->applyState(candidate);
        m_resizeLastAcceptedTextBoxState = candidate;
        m_textBoxResizeChanged =
            candidate.size != m_resizeOriginalTextBoxState.size
            || candidate.position != m_resizeOriginalTextBoxState.position
            || candidate.textLayoutVersion
                != m_resizeOriginalTextBoxState.textLayoutVersion
            || !qFuzzyCompare(1.0 + candidate.fontSize,
                              1.0 + m_resizeOriginalTextBoxState.fontSize);
        m_host.updateTextBoxFormatBarGeometry();
        return;
    }
    
    // Calculate scale factors based on which handle is being dragged
    qreal scaleX = 1.0;
    qreal scaleY = 1.0;
    
    // Determine which edges are being scaled
    // Positive half-size = right/bottom edge, negative = left/top edge
    switch (m_objectResizeHandle) {
        case HandleHit::TopLeft:
            if (halfW > 0.001) scaleX = -localX / halfW;  // Left edge: -halfW
            if (halfH > 0.001) scaleY = -localY / halfH;  // Top edge: -halfH
            break;
        case HandleHit::Top:
            if (halfH > 0.001) scaleY = -localY / halfH;
            break;
        case HandleHit::TopRight:
            if (halfW > 0.001) scaleX = localX / halfW;   // Right edge: +halfW
            if (halfH > 0.001) scaleY = -localY / halfH;
            break;
        case HandleHit::Left:
            if (halfW > 0.001) scaleX = -localX / halfW;
            break;
        case HandleHit::Right:
            if (halfW > 0.001) scaleX = localX / halfW;
            break;
        case HandleHit::BottomLeft:
            if (halfW > 0.001) scaleX = -localX / halfW;
            if (halfH > 0.001) scaleY = localY / halfH;   // Bottom edge: +halfH
            break;
        case HandleHit::Bottom:
            if (halfH > 0.001) scaleY = localY / halfH;
            break;
        case HandleHit::BottomRight:
            if (halfW > 0.001) scaleX = localX / halfW;
            if (halfH > 0.001) scaleY = localY / halfH;
            break;
        default:
            return;
    }
    
    // Aspect ratio enforcement for locked ImageObjects
    if (auto* img = dynamic_cast<ImageObject*>(obj)) {
        if (img->maintainAspectRatio && img->originalAspectRatio > 0.0) {
            bool isCorner = (m_objectResizeHandle == HandleHit::TopLeft ||
                             m_objectResizeHandle == HandleHit::TopRight ||
                             m_objectResizeHandle == HandleHit::BottomLeft ||
                             m_objectResizeHandle == HandleHit::BottomRight);
            bool isHorizontalEdge = (m_objectResizeHandle == HandleHit::Left ||
                                     m_objectResizeHandle == HandleHit::Right);
            if (isCorner) {
                qreal uniform = (scaleX + scaleY) / 2.0;
                scaleX = uniform;
                scaleY = uniform;
            } else if (isHorizontalEdge) {
                scaleY = scaleX;
            } else {
                scaleX = scaleY;
            }
        }
    }
    
    // Clamp scale factors (prevent flip and ensure minimum size)
    const qreal MIN_SCALE = 0.1;
    qreal maxScaleX = 10.0;
    qreal maxScaleY = 10.0;
    
    // Paged mode: cap the scale so the object cannot grow larger than the page.
    // The cap depends only on the page size, not on where the object sits: an
    // object flush against an edge still grows, and the position clamp below
    // slides it inward. Capping the scale rather than the resulting rect keeps
    // this compatible with the aspect-ratio lock above, so a locked image
    // shrinks uniformly instead of distorting.
    if (document() && !document()->isEdgeless() && m_resizeObjectPageIndex >= 0) {
        QSizeF pageSize = document()->pageSizeAt(m_resizeObjectPageIndex);
        qreal pageLimitX = ObjectConstraints::maxScaleToFitPage(
            m_resizeOriginalSize.width(), pageSize.width());
        qreal pageLimitY = ObjectConstraints::maxScaleToFitPage(
            m_resizeOriginalSize.height(), pageSize.height());
        
        // A locked aspect ratio scales both axes together, so the tighter of
        // the two limits has to apply to both.
        auto* lockedImage = dynamic_cast<ImageObject*>(obj);
        if (lockedImage && lockedImage->maintainAspectRatio &&
            lockedImage->originalAspectRatio > 0.0) {
            qreal uniformLimit = qMin(pageLimitX, pageLimitY);
            pageLimitX = uniformLimit;
            pageLimitY = uniformLimit;
        }
        
        // Never cap below MIN_SCALE: an object that already overflows its page
        // must still be shrinkable back into bounds.
        maxScaleX = qMin(maxScaleX, qMax(pageLimitX, MIN_SCALE));
        maxScaleY = qMin(maxScaleY, qMax(pageLimitY, MIN_SCALE));
    }
    
    scaleX = qBound(MIN_SCALE, scaleX, maxScaleX);
    scaleY = qBound(MIN_SCALE, scaleY, maxScaleY);
    
    // Calculate new size
    QSizeF newSize(m_resizeOriginalSize.width() * scaleX,
                   m_resizeOriginalSize.height() * scaleY);
    
    // Enforce minimum size
    const qreal MIN_SIZE = 10.0;
    if (newSize.width() < MIN_SIZE) newSize.setWidth(MIN_SIZE);
    if (newSize.height() < MIN_SIZE) newSize.setHeight(MIN_SIZE);
    
    // Calculate new position (keeping center fixed)
    // Position is top-left corner, which is center - half of new size
    QPointF newPos = center - QPointF(newSize.width() / 2.0, newSize.height() / 2.0);
    
    // Growth is symmetric about the centre, so an object near an edge would
    // spill over it. Sliding the result back in lets it keep growing away from
    // the edge instead of refusing to resize at all.
    newPos = clampObjectPositionToPage(m_resizeObjectPageIndex, newPos, newSize);
    
    // Apply to object
    obj->position = newPos;
    obj->size = newSize;
}

int ObjectSelectController::relocateObjectsToCorrectTiles()
{
    if (!document() || !document()->isEdgeless() || m_selectedObjects.isEmpty()) {
        return 0;
    }
    
    int relocatedCount = 0;
    const int tileSize = Document::EDGELESS_TILE_SIZE;
    
    // We need to iterate carefully because we're modifying selection pointers
    // Build list of objects that need relocation first
    struct RelocationInfo {
        QString objectId;
        Document::TileCoord currentTile;
        Document::TileCoord targetTile;
        QPointF newLocalPos;
    };
    QVector<RelocationInfo> toRelocate;
    
    // Find which tile each object is currently in and where it should be
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        
        // Find current tile by searching loaded tiles
        Document::TileCoord currentTile = {0, 0};
        bool foundTile = false;
        
        if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id)) {
            currentTile = located.tile;
            foundTile = true;
        }
        
        if (!foundTile) continue;  // Object not in any loaded tile?
        
        // Calculate object's document position
        QPointF tileOrigin(currentTile.first * tileSize, currentTile.second * tileSize);
        QPointF docPos = tileOrigin + obj->position;
        
        // Determine which tile it should be in based on top-left corner
        Document::TileCoord targetTile = document()->tileCoordForPoint(docPos);
        
        if (targetTile != currentTile) {
            // Needs relocation
            QPointF newTileOrigin(targetTile.first * tileSize, targetTile.second * tileSize);
            QPointF newLocalPos = docPos - newTileOrigin;
            
            toRelocate.append({obj->id, currentTile, targetTile, newLocalPos});
        }
    }
    
    // Now perform the relocations
    for (const auto& info : toRelocate) {
        Page* oldTile = document()->getTile(info.currentTile.first, info.currentTile.second);
        if (!oldTile) continue;
        
        // Extract from old tile
        std::unique_ptr<InsertedObject> extracted = oldTile->extractObject(info.objectId);
        if (!extracted) continue;
        
        // Update position to new tile-local coordinates
        extracted->position = info.newLocalPos;
        
        // Get or create target tile
        Page* newTile = document()->getOrCreateTile(info.targetTile.first, info.targetTile.second);
        if (!newTile) {
            // Failed to get/create tile, put object back
            oldTile->addObject(std::move(extracted));
            continue;
        }
        
        // Get raw pointer BEFORE std::move (for updating selection)
        InsertedObject* newPtr = extracted.get();
        Q_UNUSED(newPtr);  // Selection update not needed - see note below
        
        // Add to new tile (transfers ownership)
        newTile->addObject(std::move(extracted));
        
        // Note on m_selectedObjects: The raw pointer in m_selectedObjects remains valid
        // because unique_ptr::get() returns the same address before and after moving
        // the unique_ptr. The object itself doesn't move in memory - only ownership
        // is transferred from oldTile to newTile. So m_selectedObjects still points
        // to the same valid object, now owned by newTile.
        
        // Mark both tiles dirty
        document()->markTileDirty(info.currentTile);
        document()->markTileDirty(info.targetTile);
        
        relocatedCount++;
    }
    
    return relocatedCount;
}

QVector<ObjectSelectController::PageRelocation> ObjectSelectController::relocateObjectsToCorrectPages()
{
    QVector<PageRelocation> result;
    if (!document() || document()->isEdgeless() || m_selectedObjects.isEmpty())
        return result;

    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;

        // Find which page currently owns this object. Loaded pages only:
        // Document::page() loads from disk on demand, so walking every index
        // would pull an entire notebook into memory on each drag release.
        int currentPage = m_host.pageIndexForObject(obj);
        if (currentPage < 0) continue;

        QPointF pageOrigin = camera().pagePosition(currentPage);
        QPointF docCenter = pageOrigin + obj->position + QPointF(obj->size.width() / 2.0,
                                                                  obj->size.height() / 2.0);
        // Resolved by centre; points in a page gap snap to the nearest page
        int targetPage = camera().nearestPageToPoint(docCenter);
        if (targetPage < 0) targetPage = currentPage;

        if (targetPage == currentPage) continue;

        QPointF oldPos = obj->position;
        QPointF targetOrigin = camera().pagePosition(targetPage);
        QPointF newPos = (pageOrigin + obj->position) - targetOrigin;
        
        // Pages can differ in size, so a position that was valid on the old
        // page is not necessarily inside the new one.
        newPos = ObjectConstraints::clampPosition(newPos, obj->size,
                                                  document()->pageSizeAt(targetPage));

        Page* oldPage = document()->page(currentPage);
        Page* newPage = document()->page(targetPage);
        if (!oldPage || !newPage) continue;

        auto extracted = oldPage->extractObject(obj->id);
        if (!extracted) continue;
        extracted->position = newPos;
        InsertedObject* newPtr = extracted.get();
        newPage->addObject(std::move(extracted));

        // Update the pointer in m_selectedObjects (old unique_ptr moved,
        // but Page::addObject takes ownership of a new unique_ptr;
        // the raw pointer is still valid because extractObject returns
        // ownership and addObject takes it, keeping the same heap address).
        Q_UNUSED(newPtr);

        document()->markPageDirty(currentPage);
        document()->markPageDirty(targetPage);

        result.append({obj->id, currentPage, targetPage, oldPos, newPos});
    }

    return result;
}

QPointF ObjectSelectController::clampObjectPositionToPage(int pageIndex, QPointF pagePos, QSizeF size) const
{
    // Edgeless mode is an infinite canvas -- nothing to clamp against
    if (!document() || document()->isEdgeless()) {
        return pagePos;
    }
    if (pageIndex < 0 || pageIndex >= document()->pageCount()) {
        return pagePos;
    }
    
    return ObjectConstraints::clampPosition(pagePos, size, document()->pageSizeAt(pageIndex));
}

bool ObjectSelectController::clampObjectToPage(InsertedObject* obj, int pageIndex) const
{
    if (!obj) {
        return false;
    }
    
    QPointF clamped = clampObjectPositionToPage(pageIndex, obj->position, obj->size);
    if (clamped == obj->position) {
        return false;
    }
    
    obj->position = clamped;
    return true;
}

QRectF ObjectSelectController::proposedTextBoxCreationRect(
    const QPointF& startPoint, const QPointF& currentPoint,
    int pageIndex) const
{
    const qreal horizontalDistance =
        qAbs(currentPoint.x() - startPoint.x());
    const bool clickCreation =
        horizontalDistance < TextBoxObject::MINIMUM_WIDTH;
    qreal width = clickCreation
        ? TextBoxObject::DEFAULT_CREATION_WIDTH
        : qMax(TextBoxObject::MINIMUM_WIDTH, horizontalDistance);

    if (document() && !document()->isEdgeless() && pageIndex >= 0) {
        const QSizeF pageSize = document()->pageSizeAt(pageIndex);
        if (pageSize.width() > 0.0)
            width = qMin(width, pageSize.width());
    }
    width = qMax<qreal>(1.0, width);
    if (clickCreation && m_selectsFirst) {
        return roomForText(startPoint, pageIndex);
    }

    TextBoxObject probe;
    probe.textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
    const Paper paper = paperFor(pageIndex);
    probe.fontSize = paper.line > 0.0 ? newTextSize(paper) : TextBoxObject::DEFAULT_BASE_FONT_SIZE;
    probe.lineStep = paper.line;
    probe.fontColor = m_host.newTextBoxColor();
    probe.text.clear();
    probe.size = QSizeF(width, 1.0);
    probe.reflowToWidth(width);

    const qreal left = clickCreation
        ? startPoint.x() - width / 2.0
        : qMin(startPoint.x(), currentPoint.x());
    QPointF topLeft(left, startPoint.y() - probe.size.height() / 2.0);
    if (paper.line > 0.0) {
        const bool canvas = document()->isEdgeless();
        return QRectF(onPaper({left, startPoint.y() - paper.line / 2.0}, probe.size, paper,
                              canvas ? QSizeF() : document()->pageSizeAt(pageIndex)), probe.size);
    }

    if (document() && !document()->isEdgeless() && pageIndex >= 0) {
        topLeft = ObjectConstraints::clampPosition(
            topLeft, probe.size, document()->pageSizeAt(pageIndex));
    }
    return QRectF(topLeft, probe.size);
}

QRectF ObjectSelectController::roomForText(const QPointF& start, int pageIndex) const
{
    constexpr qreal kMargin = 24.0, kLeast = 160.0;
    constexpr qreal kColumn = 520.0;     // on a canvas, where nothing else ends a line
    const Paper paper = paperFor(pageIndex);
    const qreal size = newTextSize(paper);
    qreal left = start.x() - TextBoxObject::CONTENT_PADDING;
    qreal top = start.y() - 0.75 * size - TextBoxObject::CONTENT_PADDING;
    qreal height = 1.5 * size + 2 * TextBoxObject::CONTENT_PADDING;
    if (paper.line > 0.0) {
        // Its first base line is the paper's line below the place
        const qreal above = paper.line * qMax(0.0, std::ceil(size / paper.line - 1.02));
        top = start.y() - paper.line / 2.0 - above;
        height = above + 1.5 * paper.line;
    }
    // Between two columns there
    const auto columns = [&paper](qreal width) {
        return paper.column > 0.0 && width >= paper.column ? paper.column * std::floor(width / paper.column + 0.001) : width;
    };
    if (!document()->isEdgeless() && pageIndex >= 0) {
        const QSizeF page = document()->pageSizeAt(pageIndex);
        const qreal end = page.width() - qMin(kMargin, page.width() / 10);
        left = qMax<qreal>(0.0, qMin(left, end - kLeast));
        qreal width = end - left;
        if (const qreal view = camera().viewportSize().width(); view < kPhone)
            width = qMin(width, qMax(kLeast, (view - 24.0) / qMax(camera().zoom(), kReadable / qMax<qreal>(4.0, size))));
        if (paper.line > 0.0) {
            const QPointF corner = onPaper({left, top}, QSizeF(kLeast, height), paper, page);
            return QRectF(corner, QSizeF(columns(qMin(width, end - corner.x())), height));
        }
        const QSizeF box(width, height);
        return QRectF(ObjectConstraints::clampPosition(QPointF(left, top), box, page), box);
    }
    const QRectF view = camera().visibleRect();
    const qreal edge = 12.0 / camera().zoom();
    qreal width = kColumn;
    if (camera().viewportSize().width() < kPhone) {
        left = view.left() + edge;       // like a sheet of notes
        width = view.width() - 2 * edge;
    } else {
        width = qMin(kColumn, view.right() - edge - left);
        if (width < kLeast) {
            width = kLeast;
            left = view.right() - edge - width;
        }
    }
    if (paper.line > 0.0) {
        const qreal right = left + width;
        QPointF corner = onPaper({left, top}, QSizeF(), paper, QSizeF());
        if (corner.x() < view.left()) {
            corner.rx() += paper.column;
        }
        return QRectF(corner, QSizeF(qMax(TextBoxObject::MINIMUM_WIDTH, columns(right - corner.x())), 1.0));
    }
    return QRectF(left, top, qMax(TextBoxObject::MINIMUM_WIDTH, width), 1.0);
}

void ObjectSelectController::createTextAt(const QPointF& viewportPos)
{
    const PageHit hit = camera().viewportToPage(viewportPos);
    if (document()->isEdgeless()) {
        m_host.createTextBoxAtRect(0, roomForText(camera().viewportToDocument(viewportPos), -1), viewportPos);
    } else if (hit.pageIndex >= 0) {
        m_host.createTextBoxAtRect(hit.pageIndex, roomForText(hit.pagePoint, hit.pageIndex), viewportPos);
    }
}

QRectF ObjectSelectController::proposedTextBoxCreationRectInViewport() const
{
    if (!document() || !m_isCreatingTextBox)
        return QRectF();

    QPointF currentPoint;
    if (document()->isEdgeless()) {
        currentPoint = camera().viewportToDocument(m_services.input().lastPointerPos());
        const QRectF documentRect = proposedTextBoxCreationRect(
            m_textBoxCreateStartDoc, currentPoint, -1);
        return QRectF(camera().documentToViewport(documentRect.topLeft()),
                      documentRect.size() * camera().zoom());
    }

    const PageHit hit = camera().viewportToPage(m_services.input().lastPointerPos());
    currentPoint =
        hit.pageIndex == m_textBoxCreatePageIndex && hit.pageIndex >= 0
        ? hit.pagePoint
        : m_textBoxCreateStartDoc;
    const QRectF pageRect = proposedTextBoxCreationRect(
        m_textBoxCreateStartDoc, currentPoint, m_textBoxCreatePageIndex);
    const QPointF documentTopLeft =
        camera().pagePosition(m_textBoxCreatePageIndex) + pageRect.topLeft();
    return QRectF(camera().documentToViewport(documentTopLeft),
                  pageRect.size() * camera().zoom());
}

void ObjectSelectController::showObjectGeometryFeedback(
    const QString& message, const QRectF& anchorViewportRect)
{
    m_objectGeometryFeedbackText = message;
    m_objectGeometryFeedbackAnchor = anchorViewportRect;
    if (m_objectGeometryFeedbackTimer)
        m_objectGeometryFeedbackTimer->start();
    m_services.requestRepaint(anchorViewportRect.adjusted(-16.0, -16.0, 260.0, 80.0)
               .toAlignedRect());
}

// ============================================================================
// Commands
// ============================================================================

void ObjectSelectController::setObjectInsertMode(ObjectInsertMode mode)
{
    if (m_objectInsertMode == mode) {
        return;
    }

    // A mode change must not let an in-flight gesture complete under stale UI
    // state (most visibly, a Text rubber band creating after Image is chosen).
    if (hasActiveObjectPointerGesture()) {
        cancelObjectPointerGesture();
    }
    m_objectInsertMode = mode;
    m_services.notify(ViewportEvent::ObjectInsertModeChanged);
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Object insert mode changed to:" << static_cast<int>(mode);
#endif
}

void ObjectSelectController::setObjectActionMode(ObjectActionMode mode)
{
    if (m_objectActionMode == mode) {
        return;
    }

    // The effective mode is cached at press time. Cancel the active gesture
    // instead of allowing release to perform the old mode after the toggle.
    if (hasActiveObjectPointerGesture()) {
        cancelObjectPointerGesture();
    }
    m_objectActionMode = mode;
    m_objectGestureActionMode = mode;
    m_services.notify(ViewportEvent::ObjectActionModeChanged);
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Object action mode changed to:" << (mode == ObjectActionMode::Select ? "Select" : "Create");
#endif
}

void ObjectSelectController::pasteForObjectSelect()
{
#ifdef SPEEDYNOTE_DEBUG
    const char* modeName = m_objectInsertMode == ObjectInsertMode::Image ? "Image"
        : m_objectInsertMode == ObjectInsertMode::Link ? "Link" : "Text";
    qDebug() << "pasteForObjectSelect: Called, insertMode =" << modeName;
#endif
    
    // Phase O2.4.2: Tool-aware paste for ObjectSelect tool
    // Paste priority depends on ObjectInsertMode:
    // - Image mode: System clipboard images take priority, then internal clipboard
    // - Link/Text mode: paste internal objects only
    
    QClipboard* clipboard = QGuiApplication::clipboard();
    if (!clipboard || !clipboard->mimeData()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "pasteForObjectSelect: No clipboard or mimeData";
#endif
        return;
    }
    
    const QMimeData* mimeData = clipboard->mimeData();
    
    // ===== Link/Text modes: Internal object clipboard only =====
    // System images belong to the dedicated Image tool and must not interrupt
    // pasting copied objects while another subtype is active.
    if (m_objectInsertMode != ObjectInsertMode::Image) {
        if (!s_objectClipboard.isEmpty()) {
#ifdef SPEEDYNOTE_DEBUG
            qDebug() << "pasteForObjectSelect (non-Image mode): Internal clipboard has"
                     << s_objectClipboard.size() << "objects";
#endif
            pasteObjects();
            return;
        }

#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "pasteForObjectSelect (non-Image mode): "
                    "No internal clipboard content, skipping system image";
#endif
        return;
    }
    
    // ===== Image mode: System clipboard takes priority =====
    if (pasteSystemImage()) {
        return;
    }
    
    // Internal object clipboard
    // Even in Image mode, paste internal objects if no system clipboard image
    if (!s_objectClipboard.isEmpty()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "pasteForObjectSelect (Image mode): Internal clipboard has" 
                 << s_objectClipboard.size() << "objects";
#endif
        pasteObjects();
        return;
    }
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "pasteForObjectSelect: Nothing to paste";
#endif
}

bool ObjectSelectController::pasteSystemImage()
{
    const QClipboard* clipboard = QGuiApplication::clipboard();
    const QMimeData* mimeData = clipboard ? clipboard->mimeData() : nullptr;
    if (!mimeData) {
        return false;
    }
    // Prefer local files because Explorer often advertises both a URL and a
    // decoded image; the URL preserves the original bytes and format.
    if (mimeData->hasUrls()) {
        QList<QUrl> urls = mimeData->urls();
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "pasteForObjectSelect (Image mode): Clipboard has URLs:" << urls;
#endif
        
        for (const QUrl& url : urls) {
            if (url.isLocalFile()) {
                QString filePath = url.toLocalFile();
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "pasteForObjectSelect (Image mode): Checking file:" << filePath;
#endif
                
                QImageReader reader(filePath);
                if (reader.canRead()) {
#ifdef SPEEDYNOTE_DEBUG
                    qDebug() << "pasteForObjectSelect (Image mode): Loading image from file:" << filePath;
#endif
                    insertImageFromFile(filePath);
                    return true;  // Only insert first image
                }
            }
        }
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "pasteForObjectSelect (Image mode): No valid image files in URLs";
#endif
    }

    // Fall back to raw image data for screenshots and application clipboards.
    if (mimeData->hasImage()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "pasteForObjectSelect (Image mode): Clipboard has raw image";
#endif
        insertImageFromClipboard();
        return true;
    }
    return false;
}

QRectF ObjectSelectController::selectionBounds() const
{
    QRectF bounds;
    for (InsertedObject* object : m_selectedObjects) {
        bounds = bounds.united(objectBoundsInViewport(object));
    }
    return bounds;
}

bool ObjectSelectController::prepareFreshImageForInsertion(ImageObject& imageObject)
{
    if (!document() || imageObject.pixmap().isNull()) {
        return false;
    }

    const QSizeF insertionBounds = document()->isEdgeless()
        ? QSizeF(Document::EDGELESS_TILE_SIZE, Document::EDGELESS_TILE_SIZE)
        : document()->pageSizeAt(m_services.currentPage());
    if (!insertionBounds.isValid() || insertionBounds.isEmpty()
        || !qIsFinite(insertionBounds.width()) || !qIsFinite(insertionBounds.height())) {
        return false;
    }

    imageObject.size = ObjectConstraints::freshImageInsertSize(
        QSizeF(imageObject.pixmap().size()),
        imageObject.pixmap().devicePixelRatio(),
        m_services.viewportDpr(),
        insertionBounds);
    const QPointF center = camera().viewportCenterInDocument();
    imageObject.position = center - QPointF(imageObject.size.width() / 2.0,
                                             imageObject.size.height() / 2.0);
    return true;
}

void ObjectSelectController::insertImageFromClipboard()
{
    if (!document()) {
        return;
    }

    QElapsedTimer timer;
    timer.start();
    QClipboard* clipboard = QGuiApplication::clipboard();
    if (!clipboard) {
        return;
    }

    QImage image = clipboard->image();
    if (image.isNull()) {
        return;
    }
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[ImageInsert] clipboard transfer:" << timer.elapsed() << "ms"
             << image.size();
#endif
    insertPreparedImage(image);
}

void ObjectSelectController::cannotRead(const QString& file)
{
    m_host.warnUser(QCoreApplication::translate("DocumentViewport", "This picture can't be read: %1").arg(QFileInfo(file).fileName()));
}

void ObjectSelectController::insertImageFromFile(const QString& filePath)
{
    if (!document()) {
        return;
    }

    QElapsedTimer timer;
    timer.start();
    constexpr qint64 MAX_RETAINED_SOURCE_BYTES = 64LL * 1024 * 1024;
    const qint64 sourceSize = QFileInfo(filePath).size();
    if (sourceSize < 0 || sourceSize > MAX_RETAINED_SOURCE_BYTES) {
        // Avoid duplicating arbitrarily large encoded files in RAM. These rare
        // inputs still get the fast insertion path, but their decoded pixels
        // are persisted as a background PNG instead of preserving source bytes.
        QImageReader reader(filePath);
        QImage image = reader.read();
        if (image.isNull()) {
            qWarning() << "insertImageFromFile: Failed to decode" << filePath
                       << reader.errorString();
            cannotRead(filePath);
            return;
        }
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[ImageInsert] streamed large source:" << sourceSize
                 << "bytes, decode:" << timer.elapsed() << "ms";
#endif
        insertPreparedImage(image);
        return;
    }

    QFile source(filePath);
    if (!source.open(QIODevice::ReadOnly)) {
        qWarning() << "insertImageFromFile: Failed to open" << filePath;
        cannotRead(filePath);
        return;
    }
    const QByteArray encodedData = source.readAll();
    if (encodedData.size() != sourceSize) {
        qWarning() << "insertImageFromFile: Incomplete read from" << filePath;
        cannotRead(filePath);
        return;
    }
    source.close();
    const qint64 readMs = timer.elapsed();

    QBuffer sourceBuffer;
    sourceBuffer.setData(encodedData);
    sourceBuffer.open(QIODevice::ReadOnly);
    QImageReader reader(&sourceBuffer);
    const QByteArray format = reader.format();
    QImage image = reader.read();
    if (image.isNull()) {
        qWarning() << "insertImageFromFile: Failed to decode" << filePath
                   << reader.errorString();
        cannotRead(filePath);
        return;
    }
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[ImageInsert] file read:" << readMs << "ms, decode:"
             << (timer.elapsed() - readMs) << "ms, bytes:" << encodedData.size()
             << "format:" << format << "pixels:" << image.size();
#endif
    insertPreparedImage(image, encodedData, format);
}

void ObjectSelectController::insertPreparedImage(const QImage& image,
                                           const QByteArray& encodedData,
                                           const QByteArray& encodedFormat)
{
    if (!document() || image.isNull()) {
        return;
    }

    QElapsedTimer timer;
    timer.start();
    auto imgObj = std::make_unique<ImageObject>();
    imgObj->setSourceImage(image, encodedData, encodedFormat);
    const qint64 pixmapMs = timer.elapsed();

    if (!prepareFreshImageForInsertion(*imgObj)) {
        qWarning() << "insertPreparedImage: Invalid image insertion bounds";
        return;
    }

    const int activeLayer = document()->isEdgeless()
        ? m_services.edgelessActiveLayer()
        : (document()->page(m_services.currentPage())
           ? document()->page(m_services.currentPage())->activeLayerIndex : 0);
    const int defaultAffinity = activeLayer - 1;
    imgObj->setLayerAffinity(defaultAffinity);

    ImageObject* rawPtr = imgObj.get();
    Document::TileCoord insertedTileCoord = {0, 0};
    if (document()->isEdgeless()) {
        const auto coord = document()->tileCoordForPoint(imgObj->position);
        Page* targetTile = document()->getOrCreateTile(coord.first, coord.second);
        if (!targetTile) {
            return;
        }
        imgObj->zOrder = getNextZOrderForAffinity(targetTile, defaultAffinity);
        imgObj->position -= QPointF(coord.first * Document::EDGELESS_TILE_SIZE,
                                    coord.second * Document::EDGELESS_TILE_SIZE);
        targetTile->addObject(std::move(imgObj));
        document()->markTileDirty(coord);
        insertedTileCoord = coord;
    } else {
        Page* targetPage = document()->page(m_services.currentPage());
        if (!targetPage) {
            return;
        }
        imgObj->zOrder = getNextZOrderForAffinity(targetPage, defaultAffinity);
        imgObj->position = clampObjectPositionToPage(
            m_services.currentPage(),
            imgObj->position - camera().pagePosition(m_services.currentPage()),
            imgObj->size);
        targetPage->addObject(std::move(imgObj));
        document()->markPageDirty(m_services.currentPage());
    }

    const qint64 modelMs = timer.elapsed();

    m_host.pushObjectInsertUndo(rawPtr, m_services.currentPage(), insertedTileCoord);
    const qint64 undoMs = timer.elapsed();
    deselectAllObjects();
    selectObject(rawPtr, false);
    m_services.notify(ViewportEvent::DocumentModified);

    const QRect dirty = objectBoundsInViewport(rawPtr)
        .adjusted(-32.0, -32.0, 32.0, 32.0).toAlignedRect();
    m_services.requestRepaint(dirty);

    const qint64 enqueueStart = timer.elapsed();
    if (!document()->bundlePath().isEmpty()) {
        if (!document()->enqueueImageAssetWrite(rawPtr, image)) {
            qWarning() << "insertPreparedImage: Background asset write was not queued";
        }
    }
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[ImageInsert] pixmap:" << pixmapMs << "ms, model:"
             << (modelMs - pixmapMs) << "ms, undo:" << (undoMs - modelMs)
             << "ms, enqueue:" << (timer.elapsed() - enqueueStart)
             << "ms, visible work total:" << undoMs << "ms";
#endif
}

void ObjectSelectController::insertImageFromDialog()
{
    const QPointer<QObject> alive = m_services.context();
    m_services.canvasHost().askForImage([this, alive](const QString& path) {
        if (!alive) {
            return;
        }
        if (!path.isEmpty()) {
            insertImageFromFile(path);  // in the middle of the view
        }
        // Clear the guard one event-loop tick later, so that pen events from while
        // the dialog was open, still queued when it closes, are turned away before a
        // fresh tap is accepted.
        QTimer::singleShot(0, m_services.context(), [this] {
            m_objectInsertDialogActive = false;
        });
    });
}

void ObjectSelectController::deleteSelectedObjects()
{
    // Phase O2.5.2: Delete all selected objects
    if (!document() || m_selectedObjects.isEmpty()) {
        return;
    }
    m_host.closeTextBoxFormatPopups(true);
    // Discard: the object is about to be deleted, so committing text to it is
    // pointless and would push a stray undo entry ahead of the delete.
    m_host.closeLinkObjectBarPopups(false);
    m_host.finishTextBoxFormatInteraction(true);
    if (m_host.inlineEditActive()) {
        m_host.endInlineTextEdit(false, true);
        if (m_selectedObjects.isEmpty())
            return;
    }
    // Same reasoning as the popup discard above: the delete snapshot already
    // captures the adjusted region, so undo restores what was on screen.
    m_host.discardHighlightAdjust();

    // A half-made position link whose origin is among the doomed objects has no
    // other end left to write, so it goes with them.
    if (m_host.positionPairingActive()) {
        for (InsertedObject* obj : m_selectedObjects) {
            if (obj && obj->id == m_host.positionPairingOriginId()) {
                m_host.cancelPositionLinkPairing();
                break;
            }
        }
    }

    // Separate OcrTextObjects (derived cache — no undo) from regular objects
    QVector<InsertedObject*> regularObjects;
    QVector<InsertedObject*> ocrObjects;
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        if (obj->type() == QStringLiteral("ocr_text"))
            ocrObjects.append(obj);
        else
            regularObjects.append(obj);
    }
    
    // Handle OcrTextObject deletion (no undo, update suppressedStrokeIds)
    int ocrDeletedCount = 0;
    for (InsertedObject* obj : ocrObjects) {
        auto* ocrObj = static_cast<OcrTextObject*>(obj);
        
        auto deleteOcrFromPage = [&](Page* page, const QString& pageId,
                                     int pageIndex, Document::TileCoord tileCoord) {
            if (!page || !page->objectById(ocrObj->id))
                return false;
            
            for (const auto& sid : ocrObj->sourceStrokeIds)
                page->suppressedStrokeIds.insert(sid);
            
            // Remove matching OcrTextBlock
            bool removedBlock = false;
            for (int b = page->ocrTextBlocks.size() - 1; b >= 0; --b) {
                if (page->ocrTextBlocks[b].id == ocrObj->id) {
                    // A block with no strokes cannot be kept out by stroke
                    // suppression, so remember it by fingerprint instead.
                    if (ocrObj->sourceStrokeIds.isEmpty()) {
                        page->dismissedOcrBlockKeys.insert(
                            ocrBlockDismissalKey(page->ocrTextBlocks[b]));
                    }
                    page->ocrTextBlocks.removeAt(b);
                    removedBlock = true;
                    break;
                }
            }

            // Keep the Highlighter's OCR cache in sync for this page/tile.
            if (removedBlock) {
                m_host.invalidateOcrBlockCache(pageIndex);
            }
            
            m_services.removeObject(page, ocrObj->id);
            
            if (document()->isEdgeless()) {
                document()->markTileDirty(tileCoord);
                document()->saveTileOcr(tileCoord);
            } else {
                document()->markPageDirty(pageIndex);
                document()->savePageOcr(pageId, page);
            }
            ocrDeletedCount++;
            return true;
        };
        
        if (document()->isEdgeless()) {
            for (const auto& coord : document()->allLoadedTileCoords()) {
                Page* tile = document()->getTile(coord.first, coord.second);
                if (tile && deleteOcrFromPage(tile, tile->uuid, -1, coord))
                    break;
            }
        } else {
            Page* currentPage = document()->page(m_services.currentPage());
            if (currentPage && deleteOcrFromPage(currentPage, currentPage->uuid,
                                                  m_services.currentPage(), {})) {
                // found on current page
            } else {
                for (int i : document()->loadedPageIndices()) {
                    Page* page = document()->page(i);
                    if (page && deleteOcrFromPage(page, page->uuid, i, {}))
                        break;
                }
            }
        }
    }
    
    // Phase M.2: Cascade delete markdown notes linked to LinkObjects
    int noteCount = 0;
    for (InsertedObject* obj : regularObjects) {
        if (LinkObject* link = dynamic_cast<LinkObject*>(obj)) {
            for (int i = 0; i < LinkObject::SLOT_COUNT; ++i) {
                if (link->linkSlots[i].type == LinkSlot::Type::Markdown) {
                    noteCount++;
                }
            }
        }
    }
    
    if (noteCount > 0) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "deleteSelectedObjects: Cascade deleting" << noteCount << "markdown note(s)";
        #endif
    }
    
    // Delete markdown note files before removing LinkObjects
    for (InsertedObject* obj : regularObjects) {
        if (LinkObject* link = dynamic_cast<LinkObject*>(obj)) {
            for (int i = 0; i < LinkObject::SLOT_COUNT; ++i) {
                if (link->linkSlots[i].type == LinkSlot::Type::Markdown) {
                    QString noteId = link->linkSlots[i].markdownNoteId;
                    if (!noteId.isEmpty()) {
                        document()->deleteNoteFile(noteId);
                    }
                }
            }
        }
    }
    
    int deletedCount = 0;
    // Phase M.9: Track containers whose outline contribution may have
    // changed, so we can refresh the cache without rescanning the world.

    if (document()->isEdgeless()) {
        // ========== EDGELESS MODE ==========
        for (InsertedObject* obj : regularObjects) {
            if (!obj) continue;
            
            bool found = false;
            if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id)) {
                pushObjectDeleteUndo(obj, -1, located.tile);
                m_services.removeObject(located.container, obj->id);
                document()->markTileDirty(located.tile);
                deletedCount++;
                found = true;
            }
            
            if (!found) {
                #ifdef SPEEDYNOTE_DEBUG
                qWarning() << "deleteSelectedObjects: Object" << obj->id << "not found in any tile";
                #endif
            }
        }
    } else {
        // ========== PAGED MODE ==========
        Page* currentPage = document()->page(m_services.currentPage());
        if (currentPage) {
            for (InsertedObject* obj : regularObjects) {
                if (!obj) continue;
                
                if (currentPage->objectById(obj->id)) {
                    pushObjectDeleteUndo(obj, m_services.currentPage(), {});
                    m_services.removeObject(currentPage, obj->id);
                    document()->markPageDirty(m_services.currentPage());
                    deletedCount++;
                } else {
                    bool found = false;
                    if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id, m_services.currentPage())) {
                        pushObjectDeleteUndo(obj, located.pageIndex, {});
                        m_services.removeObject(located.container, obj->id);
                        document()->markPageDirty(located.pageIndex);
                        deletedCount++;
                        found = true;
                    }
                    if (!found) {
                        qWarning() << "deleteSelectedObjects: Object" << obj->id << "not found on any loaded page";
                    }
                }
            }
        }
    }
    
    
    // Clear selection (objects are now deleted, pointers are invalid)
    m_selectedObjects.clear();
    m_hoveredObject = nullptr;
    m_services.notify(ViewportEvent::ObjectSelectionChanged);
    
    // Emit modification signal
    if (deletedCount > 0 || ocrDeletedCount > 0) {
        m_services.notify(ViewportEvent::DocumentModified);
        m_services.notify(ViewportEvent::LinkObjectListMayHaveChanged);  // M.7.3: Refresh sidebar
    }
    
    m_services.requestRepaint();
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "deleteSelectedObjects: Deleted" << deletedCount << "regular +" << ocrDeletedCount << "OCR objects";
    #endif
}

void ObjectSelectController::copySelectedObjects()
{
    // Phase O2.6.2: Copy selected objects to internal clipboard
    if (m_selectedObjects.isEmpty()) {
        return;
    }
    
    // Built locally so a selection holding nothing copyable can leave the
    // existing clipboard alone rather than silently emptying it.
    QList<QJsonObject> copied;
    QList<QPointF> centers;
    QMap<QString, ClipboardImageAsset> copiedAssets;
    QMap<QString, ClipboardFile> copiedFiles;
    constexpr qint64 MAX_CLIPBOARD_SOURCE_BYTES = 64LL * 1024 * 1024;
    
    // Serialize each selected object to JSON
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        if (obj->type() == QStringLiteral("ocr_text")) continue;
        // A link object is not meaningful at a second location: its slots point
        // at places, and a duplicated markdown note would be one file under two
        // annotations. Its copyable content is its text, which Copy reaches
        // through copyAnnotationText() instead.
        if (obj->type() == QStringLiteral("link")) continue;
        
        copied.append(obj->toJson());
        centers.append(camera().viewportToDocument(objectBoundsInViewport(obj).center()));
        
        // Cache image assets for cross-document paste
        if (auto* img = dynamic_cast<ImageObject*>(obj)) {
            if (img->isLoaded() && !img->imagePath.isEmpty()) {
                ClipboardImageAsset asset;
                asset.pixmap = img->pixmap();
                asset.encodedData = img->encodedAssetData();
                asset.format = img->assetFormat();
                if (asset.encodedData.isEmpty() && document()
                    && !document()->bundlePath().isEmpty()) {
                    QFile source(img->fullPath(document()->bundlePath()));
                    if (source.size() <= MAX_CLIPBOARD_SOURCE_BYTES
                        && source.open(QIODevice::ReadOnly)) {
                        asset.encodedData = source.readAll();
                    }
                }
                copiedAssets[img->imagePath] = std::move(asset);
            }
        }
        
        // Files of things only a newer version knows. In memory, as the notebook
        // may be gone by the time of pasting; large ones are taken from there.
        const QStringList files = document() ? obj->assets() : QStringList();
        for (const QString& file : files) {
            if (obj->type() == QLatin1String("image")
                && copiedAssets.contains(file.section(QLatin1Char('/'), 2))) {
                continue;
            }
            QFile source(document()->bundlePath() + QLatin1Char('/') + file);
            if (!source.exists()) {
                continue;  // no worse than the original
            }
            ClipboardFile& copy = copiedFiles[file];
            copy.path = source.fileName();
            if (source.size() <= MAX_CLIPBOARD_SOURCE_BYTES && source.open(QIODevice::ReadOnly)) {
                copy.data = source.readAll();
            }
        }
    }
    
    if (copied.isEmpty()) {
        // Nothing was copyable, so whatever was on the clipboard is still the
        // most recent thing the user actually copied. A selection of only links
        // or only recognized text lands here, and so does the plain-text step
        // below, since a text box would have been copied above.
        return;
    }
    
    s_objectClipboard = std::move(copied);
    s_objectClipboardCenters = std::move(centers);
    s_objectClipboardAssets = std::move(copiedAssets);
    s_objectClipboardFiles = std::move(copiedFiles);
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "copySelectedObjects: Copied" << s_objectClipboard.size() << "objects to internal clipboard";
    #endif

    // Put plain text on system clipboard for cross-app paste (Phase 2E)
    QString plainText;
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        auto* textBox = dynamic_cast<TextBoxObject*>(obj);
        if (textBox && !textBox->text.isEmpty()) {
            if (!plainText.isEmpty()) plainText += QLatin1Char('\n');
            plainText += textBox->plainText();
        }
    }
    if (!plainText.isEmpty()) {
        QGuiApplication::clipboard()->setText(plainText);
    }
    
    // Notify that object clipboard has content (for action bar paste button)
    m_services.notify(ViewportEvent::ObjectClipboardChanged);
}

void ObjectSelectController::pasteObjects(bool inMiddle)
{
    // Phase O2.6.3: Paste objects from internal clipboard
    if (!document() || s_objectClipboard.isEmpty()) {
        return;
    }
    
    // Clear current selection - we'll select the pasted objects
    deselectAllObjects();
    
    // Track newly pasted objects for selection
    QList<InsertedObject*> pastedObjects;
    std::set<int> touchedPages;
    
    // Calculate paste position based on mouse cursor
    const QPoint cursorViewport = m_services.canvasHost().canvasFromGlobal(QCursor::pos()).toPoint();
    bool useCursorPosition = false;
    QPointF pastePagePos;
    
    if (m_services.viewportRect().contains(cursorViewport)) {
        // Cursor is within the viewport - use its position
        if (document()->isEdgeless()) {
            // Edgeless: convert to document coordinates
            pastePagePos = camera().viewportToDocument(cursorViewport);
            useCursorPosition = true;
        } else {
            // Paged: convert to page-local coordinates using PageHit
            PageHit hit = camera().viewportToPage(QPointF(cursorViewport));
            if (hit.valid() && hit.pageIndex == m_services.currentPage()) {
                // Containment is applied per object below, once each one's
                // size is known - clamping the bare cursor point here would
                // still let a large object overhang the page.
                pastePagePos = hit.pagePoint;
                useCursorPosition = true;
            }
        }
    }
    
    // Fallback: paste at top-left with offset
    constexpr qreal PASTE_OFFSET = 20.0;
    if (!useCursorPosition) {
        pastePagePos = QPointF(PASTE_OFFSET, PASTE_OFFSET);
    }
    
    // In the middle of the view, arranged as they were
    QPointF middle, from;
    if (inMiddle) {
        const QPointF inDocument = camera().viewportToDocument(QRectF(m_services.viewportRect()).center());
        middle = document()->isEdgeless() ? inDocument : inDocument - camera().pagePosition(m_services.currentPage());
        QPolygonF centers;
        for (const QPointF& center : std::as_const(s_objectClipboardCenters)) {
            centers.append(center);
        }
        from = centers.boundingRect().center();
        // Not right on top of what was pasted, or copied, there before
        const Page* page = document()->isEdgeless() ? nullptr : document()->page(m_services.currentPage());
        const auto taken = [&] {
            return page && std::any_of(page->objects.cbegin(), page->objects.cend(), [&](const auto& other) {
                const QPointF away = other->boundingRect().center() - (middle + s_objectClipboardCenters.first() - from);
                return other->visible && away.manhattanLength() < PASTE_OFFSET / 2;
            });
        };
        for (int i = 0; i < 20 && taken(); ++i) {
            middle += QPointF(PASTE_OFFSET, PASTE_OFFSET);
        }
    }

    for (qsizetype index = 0; index < s_objectClipboard.size(); ++index) {
        const QJsonObject jsonObj = s_objectClipboard.at(index);
        // Deserialize object
        std::unique_ptr<InsertedObject> obj = InsertedObject::fromJson(jsonObj);
        if (!obj) {
            qWarning() << "pasteObjects: Failed to deserialize object from clipboard";
            continue;
        }
        
        // Its files first: without them it would only look like a copy
        const QStringList files = obj->assets();
        const bool complete = std::all_of(files.cbegin(), files.cend(), [&](const QString& file) {
            const auto it = s_objectClipboardFiles.constFind(file);
            return it == s_objectClipboardFiles.cend()  // an image, or missing before
                || document()->takeAsset(file, it->path, it->data);
        });
        if (!complete) {
            qWarning() << "pasteObjects: Files of an object of type" << obj->type() << "are missing";
            showObjectGeometryFeedback(
                QCoreApplication::translate("DocumentViewport", "Can't paste: its files are missing."),
                QRectF(QPointF(m_services.viewportRect().center()), QSizeF(1.0, 1.0)));
            continue;
        }
        
        // Assign new UUID (critical for uniqueness)
        obj->id = NewId::make();
        
        // Set position to paste location (cursor or fallback)
        obj->position = pastePagePos;
        if (inMiddle) {
            obj->position = middle + s_objectClipboardCenters.at(index) - from
                - QPointF(obj->size.width(), obj->size.height()) / 2.0;
            // On the layer in use: others can't be selected
            const Page* page = document()->isEdgeless() ? nullptr : document()->page(m_services.currentPage());
            obj->setLayerAffinity((page ? page->activeLayerIndex : m_services.edgelessActiveLayer()) - 1);
        }
        
        if (standsOnLines(obj.get())) {
            const int index = m_services.currentPage();
            const Paper paper = paperFor(index);
            const QSizeF end = document()->isEdgeless() ? QSizeF() : document()->pageSizeAt(index);
            obj->position = onPaper(obj->position, obj->size, paper, end);
            // Not right on top of another one
            const Page* page = document()->isEdgeless() ? nullptr : document()->page(index);
            const auto taken = [&] {
                return page && std::any_of(page->objects.cbegin(), page->objects.cend(), [&](const auto& other) {
                    return standsOnLines(other.get()) && (other->position - obj->position).manhattanLength() < 1.0;
                });
            };
            for (int i = 0; paper.line > 0.0 && i < 20 && taken(); ++i) {
                obj->position = onPaper(obj->position + QPointF(0, paper.line), obj->size, paper, end);
            }
        }

        // Phase O2.C: Load any external assets (type-agnostic)
        bool assetLoaded = false;
        if (!document()->bundlePath().isEmpty()) {
            assetLoaded = obj->loadAssets(document()->bundlePath());
        }
        
        // Cross-document fallback: use cached pixmap from clipboard
        if (!assetLoaded) {
            if (auto* img = dynamic_cast<ImageObject*>(obj.get())) {
                auto it = s_objectClipboardAssets.find(img->imagePath);
                if (it != s_objectClipboardAssets.end()) {
                    if (!it->encodedData.isEmpty()) {
                        QImage source;
                        source.loadFromData(it->encodedData);
                        if (!source.isNull()) {
                            img->setSourceImage(source, it->encodedData, it->format);
                        } else {
                            img->setPixmap(it->pixmap);
                        }
                    } else {
                        img->setPixmap(it->pixmap);
                    }
                }
            }
        }
        
        // Store raw pointer BEFORE std::move
        InsertedObject* rawPtr = obj.get();
        
        // Add to appropriate page/tile
        // Track tile coord for undo (edgeless mode)
        Document::TileCoord insertedTileCoord = {0, 0};
        
        if (document()->isEdgeless()) {
            // Calculate which tile the object belongs to based on its position
            auto coord = document()->tileCoordForPoint(obj->position);
            Page* targetTile = document()->getOrCreateTile(coord.first, coord.second);
            if (!targetTile) {
                qWarning() << "pasteObjects: Failed to get/create tile";
                continue;
            }
            
            // Set zOrder so pasted object appears on top of existing objects with same affinity
            int affinity = obj->getLayerAffinity();
            obj->zOrder = getNextZOrderForAffinity(targetTile, affinity);
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "pasteObjects: assigned zOrder =" << obj->zOrder << "for affinity =" << affinity;
            #endif
            
            // Convert to tile-local coordinates
            obj->position = obj->position - QPointF(
                coord.first * Document::EDGELESS_TILE_SIZE,
                coord.second * Document::EDGELESS_TILE_SIZE
            );
            
            targetTile->addObject(std::move(obj));
            document()->markTileDirty(coord);
            insertedTileCoord = coord;
        } else {
            // Paged mode: add to current page
            Page* targetPage = document()->page(m_services.currentPage());
            if (!targetPage) {
                qWarning() << "pasteObjects: No page at index" << m_services.currentPage();
                continue;
            }
            
            // Set zOrder so pasted object appears on top of existing objects with same affinity
            int affinity = obj->getLayerAffinity();
            obj->zOrder = getNextZOrderForAffinity(targetPage, affinity);
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "pasteObjects: assigned zOrder =" << obj->zOrder << "for affinity =" << affinity;
            #endif
            
            // Objects copied from a larger page (or another document) can be
            // too big for this one, so fit before clamping.
            if (obj->hasHandles()) {
                obj->size = ObjectConstraints::shrinkToFit(obj->size, targetPage->size);
            }
            obj->position = clampObjectPositionToPage(m_services.currentPage(), obj->position, obj->size);
            
            targetPage->addObject(std::move(obj));
            document()->markPageDirty(m_services.currentPage());
            touchedPages.insert(m_services.currentPage());
        }
        
        
        // Create undo entry for this pasted object
        m_host.pushObjectInsertUndo(rawPtr, m_services.currentPage(), insertedTileCoord);

        // Preserve the responsive insertion path for cross-document images.
        // Other asset-bearing object types retain their existing synchronous
        // persistence contract.
        if (!document()->bundlePath().isEmpty()) {
            if (auto* image = dynamic_cast<ImageObject*>(rawPtr)) {
                const QImage source = image->encodedAssetData().isEmpty()
                    ? image->pixmap().toImage() : QImage();
                if (!image->assetPersisted()
                    && !document()->enqueueImageAssetWrite(image, source)) {
                    qWarning() << "pasteObjects: Background image write was not queued";
                }
            } else {
                rawPtr->saveAssets(document()->bundlePath());
            }
        }
        
        // Track for selection
        pastedObjects.append(rawPtr);
    }
    
    // Select all pasted objects
    for (InsertedObject* obj : pastedObjects) {
        selectObject(obj, true);  // addToSelection = true
    }
    
    if (!pastedObjects.isEmpty()) {
        m_services.notify(ViewportEvent::DocumentModified);
        m_services.notify(ViewportEvent::LinkObjectListMayHaveChanged);  // M.7.3: Refresh sidebar

        // documentModified alone is not enough: the thumbnail refresh it drives
        // is skipped while the pasted objects are still selected, and the search
        // cache only listens for a layout commit. Pasted text would otherwise
        // stay unsearchable until something else committed.
        for (int p : touchedPages) {
            markThumbnailDirty(p);
            m_services.notify(ViewportEvent::PageModified, p);
        }
        m_services.notify(ViewportEvent::TextBoxLayoutCommitted);
    }
    
    m_services.requestRepaint();
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "pasteObjects: Pasted" << pastedObjects.size() << "objects from internal clipboard";
    #endif
}

bool ObjectSelectController::convertOcrTextToTextBox(OcrTextObject* ocr,
                                               bool startEditing)
{
    if (!ocr || !document())
        return false;

    int pageIndex = -1;
    Document::TileCoord tileCoord = {0, 0};
    Page* container = m_host.locateObjectContainer(ocr->id, pageIndex, tileCoord);
    if (!container)
        return false;

    m_host.closeTextBoxFormatPopups(true);
    m_host.finishTextBoxFormatInteraction(true);
    if (m_host.inlineEditActive())
        m_host.commitInlineTextEdit();

    // Build the replacement first: a paged conversion whose reflowed height
    // does not fit must leave the OCR block and its sidecar untouched.
    TextBoxObject textBox;
    textBox.id = NewId::make();
    textBox.position = ocr->position;
    textBox.rotation = ocr->rotation;
    textBox.setLayerAffinity(ocr->getLayerAffinity());
    // Conversion replaces the block in place, so it keeps the stacking the user
    // already sees. Promoting it to the top would reorder it against unrelated
    // neighbours on every convert.
    textBox.zOrder = ocr->zOrder;
    textBox.visible = true;
    textBox.text = ocr->text;
    textBox.fontFamily = ocr->fontFamily;
    textBox.fontColor = ocr->fontColor;
    textBox.backgroundColor = ocr->backgroundColor;
    textBox.alignment = ocr->alignment;
    textBox.showBorder = ocr->showBorder;
    textBox.fontSize = ocr->estimateBaseFontSize();
    textBox.textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;

    qreal width = qMax(ocr->size.width(), TextBoxObject::MINIMUM_WIDTH);
    if (!document()->isEdgeless() && pageIndex >= 0) {
        const qreal pageWidth =
            qMax<qreal>(1.0, document()->pageSizeAt(pageIndex).width());
        width = qMin(width, pageWidth);
    }
    textBox.size = QSizeF(width, 1.0);
    textBox.reflowToWidth(width);

    const QRectF ocrBounds = objectBoundsInViewport(ocr);
    if (!document()->isEdgeless() && pageIndex >= 0) {
        const QSizeF pageSize = document()->pageSizeAt(pageIndex);
        textBox.position = clampObjectPositionToPage(
            pageIndex, textBox.position, textBox.size);
        const QRectF bounds(textBox.position, textBox.size);
        if (bounds.bottom() > pageSize.height() + 0.01
            || bounds.right() > pageSize.width() + 0.01) {
            showObjectGeometryFeedback(
                QCoreApplication::translate("DocumentViewport", "Not enough room on this page to convert this text"),
                ocrBounds);
            return false;
        }
    }

    UndoAction action;
    action.type = UndoAction::OcrConvertToTextBox;
    action.objectPageIndex = pageIndex;
    action.objectTileCoord = tileCoord;
    action.objectId = textBox.id;
    action.objectData = textBox.toJson();
    action.ocrSourceObjectData = ocr->toJson();
    // Display-only flags are driven by the OCR toolbar and are deliberately
    // absent from the persisted OCR schema, so carry them in the snapshot.
    action.ocrSourceObjectData[QStringLiteral("uiShowConfidence")] =
        ocr->showConfidence;
    action.ocrSourceObjectData[QStringLiteral("uiSnapEnabled")] =
        ocr->ocrSnapEnabled;
    action.ocrSourceObjectData[QStringLiteral("uiCjkGridMode")] =
        ocr->ocrCjkGridMode;
    action.ocrSourceObjectData[QStringLiteral("uiGridSpacing")] =
        ocr->ocrGridSpacing;

    for (int i = 0; i < container->ocrTextBlocks.size(); ++i) {
        if (container->ocrTextBlocks[i].id == ocr->id) {
            action.ocrSourceBlock = container->ocrTextBlocks[i].toJson();
            action.ocrSourceBlockValid = true;
            action.ocrSourceBlockIndex = i;
            break;
        }
    }
    for (const auto& strokeId : ocr->sourceStrokeIds) {
        if (!container->suppressedStrokeIds.contains(strokeId))
            action.ocrSuppressedStrokeIdsAdded.append(strokeId);
    }

    // Without stroke ids there is nothing to suppress, so the block is recorded
    // by geometry fingerprint instead; otherwise a scan already in flight would
    // hand the block straight back.
    if (ocr->sourceStrokeIds.isEmpty() && action.ocrSourceBlockValid) {
        const QString key = ocrBlockDismissalKey(
            OcrTextBlock::fromJson(action.ocrSourceBlock));
        if (!container->dismissedOcrBlockKeys.contains(key))
            action.ocrDismissedBlockKeyAdded = key;
    }

    m_host.applyOcrConversion(action);
    m_services.undoSink().push(action);

    InsertedObject* created = container->objectById(action.objectId);
    deselectAllObjects();
    if (created)
        selectObject(created, false);

    if (!document()->isEdgeless() && pageIndex >= 0) {
        markThumbnailDirty(pageIndex);
        m_services.notify(ViewportEvent::PageModified, pageIndex);
    }
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.notify(ViewportEvent::TextBoxLayoutCommitted);
    m_services.requestRepaint();

    if (startEditing && created)
        m_host.startInlineTextEdit(static_cast<TextBoxObject*>(created), false);
    return true;
}

void ObjectSelectController::bringSelectedToFront()
{
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "bringSelectedToFront: called, selectedObjects count =" << m_selectedObjects.size();
    #endif
    if (!document() || m_selectedObjects.isEmpty()) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "bringSelectedToFront: early return - document:" << (document() != nullptr) 
                 << "selectedObjects empty:" << m_selectedObjects.isEmpty();
        #endif
        return;
    }
    
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "bringSelectedToFront: processing obj" << obj->id 
                 << "current zOrder =" << obj->zOrder;
        #endif
        // Find the page/tile containing this object
        Document::TileCoord tileCoord = {0, 0};
        Page* page = m_host.findPageContainingObject(obj, &tileCoord);
        if (!page) {
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "bringSelectedToFront: page not found for obj" << obj->id;
            #endif
            continue;
        }
        
        // Find max zOrder among objects with same affinity
        int affinity = obj->getLayerAffinity();
        int maxZOrder = obj->zOrder;
        
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "bringSelectedToFront: obj affinity =" << affinity 
                 << "page has" << page->objects.size() << "objects";
        #endif
        for (const auto& otherObj : page->objects) {
            if (otherObj.get() != obj && otherObj->getLayerAffinity() == affinity) {
                #ifdef SPEEDYNOTE_DEBUG
                qDebug() << "  other obj" << otherObj->id << "zOrder =" << otherObj->zOrder;
                #endif
                maxZOrder = qMax(maxZOrder, otherObj->zOrder);
            }
        }
        
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "bringSelectedToFront: maxZOrder found =" << maxZOrder;
        #endif
        
        // Set zOrder to max + 1
        if (obj->zOrder != maxZOrder + 1) {
            int oldZOrder = obj->zOrder;
            obj->zOrder = maxZOrder + 1;
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "bringSelectedToFront: changed zOrder from" << oldZOrder << "to" << obj->zOrder;
            #endif
            page->rebuildAffinityMap();  // Rebuild since zOrder changed
            
            if (document()->isEdgeless()) {
                document()->markTileDirty(tileCoord);
            } else {
                document()->markPageDirty(m_host.pageIndexForObject(obj));
            }
        } else {
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "bringSelectedToFront: zOrder unchanged (already at max+1)";
            #endif
        }
    }
    
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.requestRepaint();
}

void ObjectSelectController::sendSelectedToBack()
{
    if (!document() || m_selectedObjects.isEmpty()) return;
    
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        
        // Find the page/tile containing this object
        Document::TileCoord tileCoord = {0, 0};
        Page* page = m_host.findPageContainingObject(obj, &tileCoord);
        
        if (!page) continue;
        
        // Find min zOrder among objects with same affinity
        int affinity = obj->getLayerAffinity();
        int minZOrder = obj->zOrder;
        
        for (const auto& otherObj : page->objects) {
            if (otherObj.get() != obj && otherObj->getLayerAffinity() == affinity) {
                minZOrder = qMin(minZOrder, otherObj->zOrder);
            }
        }
        
        // Set zOrder to min - 1
        if (obj->zOrder != minZOrder - 1) {
            obj->zOrder = minZOrder - 1;
            page->rebuildAffinityMap();
            
            if (document()->isEdgeless()) {
                document()->markTileDirty(tileCoord);
            } else {
                document()->markPageDirty(m_host.pageIndexForObject(obj));
            }
        }
    }
    
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.requestRepaint();
}

void ObjectSelectController::bringSelectedForward()
{
    if (!document() || m_selectedObjects.isEmpty()) return;
    
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        
        // Find the page/tile containing this object
        Document::TileCoord tileCoord = {0, 0};
        Page* page = m_host.findPageContainingObject(obj, &tileCoord);
        
        if (!page) continue;
        
        // Find the object with the next higher zOrder in same affinity group
        int affinity = obj->getLayerAffinity();
        InsertedObject* nextHigher = nullptr;
        int nextHigherZOrder = INT_MAX;
        
        for (const auto& otherObj : page->objects) {
            if (otherObj.get() != obj && 
                otherObj->getLayerAffinity() == affinity &&
                otherObj->zOrder > obj->zOrder &&
                otherObj->zOrder < nextHigherZOrder) {
                nextHigher = otherObj.get();
                nextHigherZOrder = otherObj->zOrder;
            }
        }
        
        // Swap zOrders if found
        if (nextHigher) {
            int temp = obj->zOrder;
            obj->zOrder = nextHigher->zOrder;
            nextHigher->zOrder = temp;
            page->rebuildAffinityMap();
            
            if (document()->isEdgeless()) {
                document()->markTileDirty(tileCoord);
            } else {
                document()->markPageDirty(m_host.pageIndexForObject(obj));
            }
        }
    }
    
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.requestRepaint();
}

void ObjectSelectController::sendSelectedBackward()
{
    if (!document() || m_selectedObjects.isEmpty()) return;
    
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        
        // Find the page/tile containing this object
        Document::TileCoord tileCoord = {0, 0};
        Page* page = m_host.findPageContainingObject(obj, &tileCoord);
        
        if (!page) continue;
        
        // Find the object with the next lower zOrder in same affinity group
        int affinity = obj->getLayerAffinity();
        InsertedObject* nextLower = nullptr;
        int nextLowerZOrder = INT_MIN;
        
        for (const auto& otherObj : page->objects) {
            if (otherObj.get() != obj && 
                otherObj->getLayerAffinity() == affinity &&
                otherObj->zOrder < obj->zOrder &&
                otherObj->zOrder > nextLowerZOrder) {
                nextLower = otherObj.get();
                nextLowerZOrder = otherObj->zOrder;
            }
        }
        
        // Swap zOrders if found
        if (nextLower) {
            int temp = obj->zOrder;
            obj->zOrder = nextLower->zOrder;
            nextLower->zOrder = temp;
            page->rebuildAffinityMap();
            
            if (document()->isEdgeless()) {
                document()->markTileDirty(tileCoord);
            } else {
                document()->markPageDirty(m_host.pageIndexForObject(obj));
            }
        }
    }
    
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.requestRepaint();
}

void ObjectSelectController::increaseSelectedAffinity()
{
    if (!document() || m_selectedObjects.isEmpty()) return;
    
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        
        Document::TileCoord tileCoord = {0, 0};
        Page* page = m_host.findPageContainingObject(obj, &tileCoord);
        if (!page) continue;

        const int currentAffinity = obj->getLayerAffinity();
        if (currentAffinity >= page->layerCount() - 1) {
            continue;  // above all layers
        }
        
        int oldAffinity = currentAffinity;
        page->updateObjectAffinity(obj->id, currentAffinity + 1);
        
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "  obj" << obj->id << "affinity:" << oldAffinity 
                 << "->" << obj->getLayerAffinity();
        #endif
        
        // Phase O3.5.3: Push undo entry for affinity change
        pushObjectAffinityUndo(obj, oldAffinity);
        
        if (document()->isEdgeless()) {
            document()->markTileDirty(tileCoord);
        } else {
            document()->markPageDirty(m_host.pageIndexForObject(obj));
        }
    }
    
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.requestRepaint();
}

void ObjectSelectController::decreaseSelectedAffinity()
{
    if (!document() || m_selectedObjects.isEmpty()) return;
    
    const int minAffinity = -1;  // Background
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "decreaseSelectedAffinity: minAffinity =" << minAffinity;
    #endif
    
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        
        int currentAffinity = obj->getLayerAffinity();
        if (currentAffinity <= minAffinity) {
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "  obj" << obj->id << "already at min affinity" << currentAffinity;
            #endif
            continue;
        }
        
        Document::TileCoord tileCoord = {0, 0};
        Page* page = m_host.findPageContainingObject(obj, &tileCoord);
        if (!page) continue;
        
        int oldAffinity = currentAffinity;
        page->updateObjectAffinity(obj->id, currentAffinity - 1);
        
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "  obj" << obj->id << "affinity:" << oldAffinity 
                 << "->" << obj->getLayerAffinity();
        #endif
        // Phase O3.5.3: Push undo entry for affinity change
        pushObjectAffinityUndo(obj, oldAffinity);
        
        if (document()->isEdgeless()) {
            document()->markTileDirty(tileCoord);
        } else {
            document()->markPageDirty(m_host.pageIndexForObject(obj));
        }
    }
    
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.requestRepaint();
}

void ObjectSelectController::toggleImageAspectRatioLock()
{
    if (!document() || m_selectedObjects.size() != 1) return;
    
    InsertedObject* obj = m_selectedObjects.first();
    if (!obj || obj->type() != "image") return;
    
    auto* img = dynamic_cast<ImageObject*>(obj);
    if (!img) return;
    
    bool oldLock = img->maintainAspectRatio;
    QPointF oldPos = img->position;
    QSizeF oldSize = img->size;
    
    if (!oldLock) {
        // Locking: adjust width to match original aspect ratio, keeping height
        img->maintainAspectRatio = true;
        if (img->originalAspectRatio > 0.0) {
            QPointF oldCenter = img->center();
            img->size.setWidth(img->size.height() * img->originalAspectRatio);
            img->position.setX(oldCenter.x() - img->size.width() / 2.0);
            img->position.setY(oldCenter.y() - img->size.height() / 2.0);
            
            // Restoring the aspect ratio widens the image, which can push it
            // past a page edge
            int pageIndex = m_host.pageIndexForObject(obj);
            if (pageIndex >= 0) {
                img->size = ObjectConstraints::shrinkToFit(
                    img->size, document()->pageSizeAt(pageIndex));
                // Re-derive from the centre: fitting the size would otherwise
                // pin the top-left and undo the centring above
                img->position = oldCenter - QPointF(img->size.width() / 2.0,
                                                    img->size.height() / 2.0);
                clampObjectToPage(img, pageIndex);
            }
        }
    } else {
        // Unlocking: just clear the flag, no size change
        img->maintainAspectRatio = false;
    }
    
    pushObjectResizeUndo(obj, oldPos, oldSize, obj->rotation, oldLock);
    
    if (document()->isEdgeless()) {
        Document::TileCoord tileCoord = {0, 0};
        m_host.findPageContainingObject(obj, &tileCoord);
        document()->markTileDirty(tileCoord);
    } else {
        document()->markPageDirty(m_host.pageIndexForObject(obj));
    }
    
    m_services.notify(ViewportEvent::ObjectSelectionChanged);
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.requestRepaint();
}

void ObjectSelectController::sendSelectedToBackground()
{
    if (!document() || m_selectedObjects.isEmpty()) return;
    
    const int backgroundAffinity = -1;
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "sendSelectedToBackground: setting affinity to" << backgroundAffinity;
    #endif
    
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        
        int currentAffinity = obj->getLayerAffinity();
        if (currentAffinity == backgroundAffinity) {
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "  obj" << obj->id << "already at background";
            #endif
            continue;
        }
        
        Document::TileCoord tileCoord = {0, 0};
        Page* page = m_host.findPageContainingObject(obj, &tileCoord);
        if (!page) continue;
        
        int oldAffinity = currentAffinity;
        page->updateObjectAffinity(obj->id, backgroundAffinity);
        
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "  obj" << obj->id << "affinity:" << oldAffinity 
                 << "->" << backgroundAffinity;
        #endif
        // Phase O3.5.3: Push undo entry for affinity change
        pushObjectAffinityUndo(obj, oldAffinity);
        
        if (document()->isEdgeless()) {
            document()->markTileDirty(tileCoord);
        } else {
            document()->markPageDirty(m_host.pageIndexForObject(obj));
        }
    }
    
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.requestRepaint();
}

int ObjectSelectController::getNextZOrderForAffinity(Page* page, int affinity) const
{
    // Find the maximum zOrder among objects with the same affinity
    // New objects should get maxZOrder + 1 to appear on top
    if (!page) {
        return 0;
    }
    
    int maxZOrder = -1;  // Start below 0 so first object gets zOrder = 0
    for (const auto& obj : page->objects) {
        if (obj && obj->getLayerAffinity() == affinity) {
            maxZOrder = qMax(maxZOrder, obj->zOrder);
        }
    }
    
    return maxZOrder + 1;
}

// The maximum valid affinity value (layerCount - 1). Phase O3.5.3.
void ObjectSelectController::moveSelectedToLayer(int layer)
{
    if (!document() || layer < 0) {
        return;
    }
    const QList<InsertedObject*> objects = m_selectedObjects;  // the selection ends with it
    bool moved = false;
    for (InsertedObject* obj : objects) {
        Document::TileCoord tileCoord = {0, 0};
        Page* page = m_host.findPageContainingObject(obj, &tileCoord);
        const int before = obj->getLayerAffinity();
        if (!page || layer >= page->layerCount() || before == layer - 1) {
            continue;
        }
        const int pageIndex = m_host.pageIndexForObject(obj);
        obj->zOrder = getNextZOrderForAffinity(page, layer - 1);
        page->updateObjectAffinity(obj->id, layer - 1);
        pushObjectAffinityUndo(obj, before);
        if (document()->isEdgeless()) {
            document()->markTileDirty(tileCoord);
        } else {
            document()->markPageDirty(pageIndex);
        }
        moved = true;
    }
    if (moved) {
        deselectAllObjects();  // only those on the layer in use can be selected
        m_services.notify(ViewportEvent::DocumentModified);
        m_services.requestRepaint();
    }
}

// ============================================================================
// Undo entries
// ============================================================================

void ObjectSelectController::pushObjectDeleteUndo(InsertedObject* obj, int pageIndex,
                                            Document::TileCoord tileCoord)
{
    if (!obj) return;

    UndoAction action;
    action.type = UndoAction::ObjectDelete;
    if (auto* image = dynamic_cast<ImageObject*>(obj)) {
        action.objectData = image->toJsonWithoutRecoveryData();
        action.objectImageEncodedData = image->encodedAssetData();
        action.objectImageFormat = image->assetFormat();
        if (action.objectImageEncodedData.isEmpty()) {
            action.objectImageSnapshot = image->pixmap().toImage();
        }
    } else {
        action.objectData = obj->toJson();
    }
    action.objectId = obj->id;
    if (document() && document()->isEdgeless()) {
        action.objectTileCoord = tileCoord;
    } else {
        action.objectPageIndex = (pageIndex >= 0) ? pageIndex : m_services.currentPage();
    }
    m_services.undoSink().push(action);
}

void ObjectSelectController::pushObjectMoveUndo(InsertedObject* obj, const QPointF& oldPos,
                                          int pageIndex,
                                          Document::TileCoord oldTile,
                                          Document::TileCoord newTile,
                                          int oldPageIndex,
                                          int newPageIndex)
{
    if (!obj) return;

    UndoAction action;
    action.type = UndoAction::ObjectMove;
    action.objectId = obj->id;
    action.objectOldPosition = oldPos;
    action.objectNewPosition = obj->position;
    if (document() && document()->isEdgeless()) {
        action.objectOldTile = oldTile;
        action.objectNewTile = newTile;
        action.objectTileCoord = newTile;
    } else {
        int idx = (pageIndex >= 0) ? pageIndex : m_services.currentPage();
        action.objectPageIndex = idx;
        action.objectOldPageIndex = (oldPageIndex >= 0) ? oldPageIndex : idx;
        action.objectNewPageIndex = (newPageIndex >= 0) ? newPageIndex : idx;
    }
    m_services.undoSink().push(action);
}

void ObjectSelectController::pushObjectResizeUndo(InsertedObject* obj,
                                            const QPointF& oldPos,
                                            const QSizeF& oldSize,
                                            qreal oldRotation,
                                            bool oldAspectLock,
                                            const TextBoxState* oldTextBoxState)
{
    if (!obj) return;

    UndoAction action;
    action.type = UndoAction::ObjectResize;
    action.objectId = obj->id;
    if (auto* image = dynamic_cast<ImageObject*>(obj)) {
        action.objectData = image->toJsonWithoutRecoveryData();
    } else {
        action.objectData = obj->toJson();
    }
    action.objectOldPosition = oldPos;
    action.objectNewPosition = obj->position;
    action.objectOldSize = oldSize;
    action.objectNewSize = obj->size;
    action.objectOldRotation = oldRotation;
    action.objectNewRotation = obj->rotation;
    action.objectOldAspectLock = oldAspectLock;
    if (oldTextBoxState) {
        if (auto* textBox = dynamic_cast<TextBoxObject*>(obj)) {
            action.objectHasTextBoxState = true;
            action.objectOldTextBoxState = *oldTextBoxState;
            action.objectNewTextBoxState = textBox->captureState();
        }
    }
    if (obj->type() == "image") {
        if (auto* img = dynamic_cast<ImageObject*>(obj))
            action.objectNewAspectLock = img->maintainAspectRatio;
    } else {
        action.objectNewAspectLock = oldAspectLock;
    }
    if (document() && document()->isEdgeless()) {
        action.objectOldTile = m_dragObjectTileCoord;
        if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id)) {
            action.objectTileCoord = located.tile;
            action.objectNewTile = located.tile;
        }
    } else {
        action.objectPageIndex = m_resizeObjectPageIndex >= 0
            ? m_resizeObjectPageIndex : m_services.currentPage();
    }
    m_services.undoSink().push(action);
}

void ObjectSelectController::pushObjectAffinityUndo(InsertedObject* obj, int oldAffinity)
{
    if (!obj) return;

    UndoAction action;
    action.type = UndoAction::ObjectAffinityChange;
    action.objectId = obj->id;
    action.objectOldAffinity = oldAffinity;
    action.objectNewAffinity = obj->getLayerAffinity();
    if (document() && document()->isEdgeless()) {
        if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id)) {
            action.objectTileCoord = located.tile;
        }
    } else {
        action.objectPageIndex = m_host.pageIndexForObject(obj);
    }
    m_services.undoSink().push(action);
}

// ============================================================================
// Frame
// ============================================================================

bool ObjectSelectController::contributeSnapshotFrame(SnapshotFrame& snapshot, OverlayList& overlays)
{
    // Background without the selected objects, plus the objects where they are now.
    if (!(m_isDraggingObjects || m_isResizingObject)
        || m_objectDragBackgroundSnapshot.isNull()
        || m_skipSelectedObjectRendering) {
        return false;
    }
    const qreal dpr = m_objectDragSnapshotDpr;
    snapshot.pixmap = &m_objectDragBackgroundSnapshot;
    snapshot.target = QRectF(QPointF(0, 0),
                             QSizeF(m_objectDragBackgroundSnapshot.width() / dpr,
                                    m_objectDragBackgroundSnapshot.height() / dpr));
    addSelectedObjectsOverlays(overlays);
    return true;
}

void ObjectSelectController::contributeSceneExclusions(CanvasScene& scene) const
{
    // Selected objects are left out while a drag background is captured (O4.1),
    // and while addSelectedObjectsOverlays() draws them over the canvas
    if (!m_skipSelectedObjectRendering && !selectionIsLifted()) {
        return;
    }
    scene.excludeSelectedObjects = true;
    for (InsertedObject* obj : m_selectedObjects) {
        if (obj) {
            scene.excludedObjectIds.insert(obj->id);
        }
        scene.excludedObjects.insert(obj);
    }
}

bool ObjectSelectController::selectionIsLifted() const
{
    // With a snapshot contributeSnapshotFrame() has them. Before they moved, they
    // stay under what is drawn on them: a tap must not flash an image over its
    // annotations.
    if (!m_objectDragBackgroundSnapshot.isNull() || m_selectedObjects.isEmpty()
        || m_host.inlineEditActive()) {
        return false;
    }
    if (m_isResizingObject) {
        const InsertedObject* obj = m_selectedObjects.first();
        return obj && (obj->position != m_resizeOriginalPosition
                       || obj->size != m_resizeOriginalSize
                       || obj->rotation != m_resizeOriginalRotation);
    }
    return m_isDraggingObjects
        && std::any_of(m_selectedObjects.cbegin(), m_selectedObjects.cend(),
                       [this](const InsertedObject* obj) {
                           return obj && m_objectOriginalPositions.value(obj->id, obj->position)
                                             != obj->position;
                       });
}

void ObjectSelectController::applyWaitingResize()
{
    if (m_waitingResize && m_isResizingObject) {
        updateObjectResize(*m_waitingResize);
        m_resizeStepShown = false;
        m_services.requestRepaint();
    }
    m_waitingResize.reset();
}

// Phase O4.1: Object drag/resize performance. Same pattern as
// LassoController::captureSelectionBackground(): the canvas without the
// selected objects, so drag frames blit it and draw only the objects.
void ObjectSelectController::captureObjectDragBackground()
{
    // Phase O4.1.3: Start throttle timer for drag updates
    m_dragUpdateTimer.start();
    
    // The floating bars need no hiding here: m_services.grabViewport() captures the
    // canvas without its child widgets, so a bar that follows the object during
    // the drag cannot leave a frozen copy at the drag origin.

    // Temporarily disable selected object rendering
    m_skipSelectedObjectRendering = true;
    
    // Capture the viewport (this triggers a paint without selected objects)
    m_objectDragBackgroundSnapshot = m_services.grabViewport();
    m_objectDragSnapshotDpr = m_objectDragBackgroundSnapshot.devicePixelRatio();
    
    // Re-enable selected object rendering
    m_skipSelectedObjectRendering = false;
    
    // Phase O4.1.2: Pre-render selected objects to cache at current zoom
    // This is the key optimization - no image scaling needed during drag!
    cacheSelectedObjectsForDrag();
}

// Phase O4.1.2: Pre-render the selected object at the current zoom.
// BF-Rotation: rendered at IDENTITY rotation (like the lasso selection cache);
// the rotation is applied when drawn, via quadToQuad in addSelectedObjectsOverlays().
void ObjectSelectController::cacheSelectedObjectsForDrag()
{
    
    if (m_selectedObjects.isEmpty() || !document()) {
        m_dragObjectRenderedCache = QPixmap();
        return;
    }
    
    // For now, only cache single object selection (most common case)
    if (m_selectedObjects.size() != 1) {
        m_dragObjectRenderedCache = QPixmap();
        return;
    }
    
    InsertedObject* obj = m_selectedObjects.first();
    if (!obj || !obj->visible) {
        m_dragObjectRenderedCache = QPixmap();
        return;
    }
    
    // Find and cache which page/tile contains this object
    m_dragObjectPageIndex = -1;
    m_dragObjectTileCoord = {0, 0};
    
    if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj, m_services.currentPage())) {
        if (document()->isEdgeless()) {
            m_dragObjectTileCoord = located.tile;
        } else {
            m_dragObjectPageIndex = located.pageIndex;
        }
    }
    
    if (m_objectDragBackgroundSnapshot.isNull()) {
        m_dragObjectRenderedCache = QPixmap();  // only goes with a snapshot
        return;
    }

    // The object alone, unrotated, at the current zoom (BF-Rotation: the
    // drag overlay applies the rotation)
    m_dragObjectRenderedCache =
        OverlayCaches::renderObjectAtIdentity(obj, camera().zoom(), m_services.viewportDpr());
}

QRectF ObjectSelectController::objectBoundsInViewport(InsertedObject* obj) const
{
    if (!obj || !document()) {
        return QRectF();
    }
    
    // Get object's document-space position
    QPointF docPos;
    
    // PERF FIX: During drag/resize, use cached tile/page index instead of searching
    // This is called multiple times per frame during drag, so caching is critical
    bool useCachedLocation = (m_isDraggingObjects || m_isResizingObject) &&
                             m_selectedObjects.size() == 1 &&
                             m_selectedObjects.first() == obj;
    
    if (document()->isEdgeless()) {
        if (useCachedLocation) {
            // Fast path: use cached tile coordinate
            QPointF tileOrigin(m_dragObjectTileCoord.first * Document::EDGELESS_TILE_SIZE,
                               m_dragObjectTileCoord.second * Document::EDGELESS_TILE_SIZE);
            docPos = tileOrigin + obj->position;
        } else {
            // Slow path: search all tiles (only when not dragging)
            if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id)) {
                QPointF tileOrigin(located.tile.first * Document::EDGELESS_TILE_SIZE,
                                   located.tile.second * Document::EDGELESS_TILE_SIZE);
                docPos = tileOrigin + obj->position;
            }
        }
    } else {
        if (useCachedLocation && m_dragObjectPageIndex >= 0) {
            // Fast path: use cached page index
            docPos = camera().pagePosition(m_dragObjectPageIndex) + obj->position;
        } else {
            // Slow path: search pages
            // PERF FIX: Only search loaded pages to avoid triggering lazy loading
            if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj->id, m_services.currentPage())) {
                docPos = camera().pagePosition(located.pageIndex) + obj->position;
            }
        }
    }
    
    // Convert document position to viewport coordinates
    QPointF vpTopLeft = camera().documentToViewport(docPos);
    QSizeF vpSize(obj->size.width() * camera().zoom(), obj->size.height() * camera().zoom());
    
    return QRectF(vpTopLeft, vpSize);
}

InsertedObject* ObjectSelectController::selectedUnderFinger(QPointF viewportPos) const
{
    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj || LinkObject::isAnnotation(obj)) {
            continue;  // stays where it is
        }
        const QRectF box = objectBoundsInViewport(obj);
        const QPointF pos = QTransform().translate(box.center().x(), box.center().y()).rotate(-obj->rotation)
                                .translate(-box.center().x(), -box.center().y()).map(viewportPos);
        constexpr qreal slack = SelectionHandles::kFingerSlack;
        if (!box.isEmpty() && box.adjusted(-slack, -slack, slack, slack).contains(pos)) {
            return obj;
        }
    }
    return nullptr;
}

bool ObjectSelectController::fingerGrabs(QPointF viewportPos) const
{
    return objectHandleAtPoint(viewportPos, true) != HandleHit::None || selectedUnderFinger(viewportPos);
}

void ObjectSelectController::abandon()
{
    if (gestureInFlight()) {
        cancelObjectPointerGesture();
    }
}

ObjectSelectController::HandleHit ObjectSelectController::objectHandleAtPoint(const QPointF& viewportPos, bool finger) const
{
    // Only works with single selection
    if (m_selectedObjects.size() != 1) {
        return HandleHit::None;
    }
    
    InsertedObject* obj = m_selectedObjects.first();
    if (!obj) {
        return HandleHit::None;
    }
    if (m_host.inlineEditActive()
        && obj->id == m_host.inlineEditObjectId()) {
        return HandleHit::None;
    }
    
    // Annotations expose no handles. updateObjectResize() has always rejected
    // them, and a highlight's bounds are its text rects: resizing or rotating
    // them would detach the mark from the text it annotates.
    if (!obj->hasHandles()) {
        return HandleHit::None;
    }

    // Get unrotated object bounds in viewport coordinates
    QRectF objRect = objectBoundsInViewport(obj);
    if (objRect.isEmpty()) {
        return HandleHit::None;
    }

    // The handles as they are before turning, and the point turned back
    const QPointF center = objRect.center();
    const QPointF pos = QTransform().translate(center.x(), center.y()).rotate(-obj->rotation)
                            .translate(-center.x(), -center.y()).map(viewportPos);
    const QPointF handles[8] = {
        objRect.topLeft(),                              // 0: TopLeft
        QPointF(center.x(), objRect.top()),             // 1: Top
        objRect.topRight(),                             // 2: TopRight
        QPointF(objRect.left(), center.y()),            // 3: Left
        QPointF(objRect.right(), center.y()),           // 4: Right
        objRect.bottomLeft(),                           // 5: BottomLeft
        QPointF(center.x(), objRect.bottom()),          // 6: Bottom
        objRect.bottomRight()                           // 7: BottomRight
    };
    const auto grabs = [&](const QPointF& handle) { return SelectionHandles::grabs(pos, handle, objRect, finger); };

    // Check rotation handle first (has priority)
    if (grabs(handles[1] - QPointF(0, SelectionHandles::kRotateOffset))) {
        return HandleHit::Rotate;
    }

    // User text boxes derive height from content, so only expose width
    // handles. OCR text remains geometry-driven and keeps all handles.
    if (obj->type() == QLatin1String("textbox")) {
        if (grabs(handles[3]))
            return HandleHit::Left;
        if (grabs(handles[4]))
            return HandleHit::Right;
        return HandleHit::None;
    }
    
    // Check the 8 resize handles
    static const HandleHit handleTypes[8] = {
        HandleHit::TopLeft, HandleHit::Top, HandleHit::TopRight,
        HandleHit::Left, HandleHit::Right,
        HandleHit::BottomLeft, HandleHit::Bottom, HandleHit::BottomRight
    };
    
    for (int i = 0; i < 8; ++i) {
        if (grabs(handles[i])) {
            return handleTypes[i];
        }
    }
    
    return HandleHit::None;
}

void ObjectSelectController::addObjectSelectionOverlays(OverlayList& out)
{
    if (!document()) return;

    // Object bounds as a viewport polygon, rotated in viewport space (the same
    // approach objectHandleAtPoint hit-tests with)
    auto objectToViewportPolygon = [&](InsertedObject* obj) -> QPolygonF {
        if (!obj) return QPolygonF();
        const QRectF vpRect = objectBoundsInViewport(obj);
        if (vpRect.isEmpty()) return QPolygonF();
        const QPointF vpCenter = vpRect.center();
        QPolygonF vpCorners;
        vpCorners << rotatePoint(vpRect.topLeft(), vpCenter, obj->rotation)
                  << rotatePoint(vpRect.topRight(), vpCenter, obj->rotation)
                  << rotatePoint(vpRect.bottomRight(), vpCenter, obj->rotation)
                  << rotatePoint(vpRect.bottomLeft(), vpCenter, obj->rotation);
        return vpCorners;
    };

    // ===== Hover highlight =====
    if (m_hoveredObject && !m_selectedObjects.contains(m_hoveredObject)) {
        const QPolygonF hoverPoly = objectToViewportPolygon(m_hoveredObject);
        if (!hoverPoly.isEmpty()) {
            // Light blue semi-transparent highlight
            out << Overlay::polygon(hoverPoly, QPen(QColor(0, 120, 215), 2),
                                    QColor(0, 120, 215, 30));
        }
    }

    // ===== Rubber band for text box creation (2C) =====
    if (m_isCreatingTextBox) {
        const QRectF rubberBand = proposedTextBoxCreationRectInViewport();
        QPen rbPenWhite(Qt::white, 1, Qt::DashLine);
        rbPenWhite.setCosmetic(true);
        QPen rbPenBlack(Qt::black, 1, Qt::DashLine);
        rbPenBlack.setCosmetic(true);
        rbPenBlack.setDashOffset(4);
        out << Overlay::rect(rubberBand, rbPenWhite, QColor(0, 120, 215, 30));
        out << Overlay::rect(rubberBand, rbPenBlack, QColor(0, 120, 215, 30));
    }

    // ===== Geometry feedback message =====
    if (!m_objectGeometryFeedbackText.isEmpty()) {
        // The painter's own font
        QFont feedbackFont = m_services.canvasHost().canvasFont();
        feedbackFont.setBold(true);
        const QFontMetricsF metrics(feedbackFont);
        const QSizeF textSize(
            metrics.horizontalAdvance(m_objectGeometryFeedbackText) + 20.0,
            metrics.height() + 12.0);
        QPointF topLeft(
            m_objectGeometryFeedbackAnchor.left(),
            m_objectGeometryFeedbackAnchor.bottom() + 8.0);
        topLeft.setX(qBound<qreal>(
            6.0, topLeft.x(), qMax<qreal>(6.0, m_services.viewportRect().width() - textSize.width() - 6.0)));
        topLeft.setY(qBound<qreal>(
            6.0, topLeft.y(), qMax<qreal>(6.0, m_services.viewportRect().height() - textSize.height() - 6.0)));
        const QRectF messageRect(topLeft, textSize);

        OverlayItem box;
        box.kind = OverlayItem::Kind::RoundedRect;
        box.rect = messageRect;
        box.radiusX = 5.0;
        box.radiusY = 5.0;
        box.pen = QPen(QColor(180, 40, 40), 1.0);
        box.brush = QColor(120, 20, 20, 220);
        out << box;

        OverlayItem text;
        text.kind = OverlayItem::Kind::Text;
        text.rect = messageRect.adjusted(10.0, 6.0, -10.0, -6.0);
        text.textFlags = Qt::AlignCenter;
        text.text = m_objectGeometryFeedbackText;
        text.font = feedbackFont;
        text.pen = QPen(Qt::white);
        out << text;
    }

    // ===== Selection boxes =====
    if (m_selectedObjects.isEmpty()) {
        return;
    }

    // Static dash pattern, white under black for any background
    QPen blackPen(Qt::black, 1, Qt::DashLine);
    blackPen.setDashOffset(0);
    QPen whitePen(Qt::white, 1, Qt::DashLine);
    whitePen.setDashOffset(4);

    for (InsertedObject* obj : m_selectedObjects) {
        if (!obj) continue;
        const bool edited = m_host.inlineEditActive()
            && obj->id == m_host.inlineEditObjectId();
        if (edited && !m_selectsFirst)
            continue;

        const QPolygonF vpPoly = objectToViewportPolygon(obj);
        if (vpPoly.isEmpty()) continue;
        if (edited) {
            out << Overlay::polygon(vpPoly, QPen(QColor(29, 111, 208, 150), 1), Qt::NoBrush);
            continue;
        }

        out << Overlay::polygon(vpPoly, whitePen, Qt::NoBrush);
        out << Overlay::polygon(vpPoly, blackPen, Qt::NoBrush);
    }

    // ===== Handles for a single selection =====
    if (m_selectedObjects.size() != 1) {
        return;
    }
    InsertedObject* obj = m_selectedObjects.first();
    // Annotations are neither resizable nor rotatable (see objectHandleAtPoint),
    // so handles would advertise gestures that do nothing; the dashed outline
    // still marks the selection.
    if (!obj || !obj->hasHandles()) {
        return;
    }
    if (m_host.inlineEditActive() && obj->id == m_host.inlineEditObjectId()) {
        return;
    }

    // Axis-aligned viewport bounds, consistent with objectHandleAtPoint
    const QRectF vpRect = objectBoundsInViewport(obj);
    if (vpRect.isEmpty()) {
        return;
    }
    const QPointF vpCenter = vpRect.center();

    // 8 scale handles + 1 rotation, rotated in viewport space
    QVector<QPointF> handles;
    handles << rotatePoint(vpRect.topLeft(), vpCenter, obj->rotation);                             // 0: TopLeft
    handles << rotatePoint(QPointF(vpRect.center().x(), vpRect.top()), vpCenter, obj->rotation);   // 1: Top
    handles << rotatePoint(vpRect.topRight(), vpCenter, obj->rotation);                            // 2: TopRight
    handles << rotatePoint(QPointF(vpRect.left(), vpRect.center().y()), vpCenter, obj->rotation);  // 3: Left
    handles << rotatePoint(QPointF(vpRect.right(), vpRect.center().y()), vpCenter, obj->rotation); // 4: Right
    handles << rotatePoint(vpRect.bottomLeft(), vpCenter, obj->rotation);                          // 5: BottomLeft
    handles << rotatePoint(QPointF(vpRect.center().x(), vpRect.bottom()), vpCenter, obj->rotation);// 6: Bottom
    handles << rotatePoint(vpRect.bottomRight(), vpCenter, obj->rotation);                         // 7: BottomRight

    // Rotation handle: offset from top center in the rotated direction
    const QPointF topCenter = handles[1];
    const qreal rad = qDegreesToRadians(obj->rotation);
    const QPointF rotateOffset(SelectionHandles::kRotateOffset * qSin(rad),
                               -SelectionHandles::kRotateOffset * qCos(rad));
    const QPointF rotatePos = topCenter + rotateOffset;

    // Scale handles: squares rotated with the object. User text boxes only
    // expose the left/right width handles.
    const QPen handlePen(Qt::black, 1);
    const qreal visualSize = m_selectsFirst ? SelectionHandles::kFingerVisualSize : SelectionHandles::kVisualSize;
    const qreal halfSize = visualSize / 2.0;
    const bool userTextBox = obj->type() == QLatin1String("textbox");
    for (int i = 0; i < 8; ++i) {
        if (userTextBox && i != 3 && i != 4)
            continue;
        OverlayItem handle = Overlay::rect(
            QRectF(-halfSize, -halfSize, visualSize, visualSize),
            handlePen, Qt::white);
        handle.transform.translate(handles[i].x(), handles[i].y());
        handle.transform.rotate(obj->rotation);
        out << handle;
    }

    // Rotation handle (circle) with its connecting line
    out << Overlay::line(QLineF(topCenter, rotatePos), handlePen);
    out << Overlay::ellipse(rotatePos, halfSize, halfSize, handlePen, Qt::white);
}

void ObjectSelectController::addSelectedObjectsOverlays(OverlayList& out)
{
    if (!m_dragObjectRenderedCache.isNull() && m_selectedObjects.size() == 1) {
        // O4.1.2: the pre-rendered object, mapped onto its current (rotated)
        // outline with quadToQuad, like the lasso selection cache
        InsertedObject* obj = m_selectedObjects.first();
        if (obj) {
            // Cached page/tile location: no searching during the drag
            QPointF docOrigin;
            if (document()->isEdgeless()) {
                docOrigin = QPointF(m_dragObjectTileCoord.first * Document::EDGELESS_TILE_SIZE,
                                    m_dragObjectTileCoord.second * Document::EDGELESS_TILE_SIZE);
            } else {
                docOrigin = camera().pagePosition(m_dragObjectPageIndex);
            }

            const QPointF docPos = docOrigin + obj->position;
            const QSizeF currentSize = obj->size;  // may have changed during resize
            const QPointF docCenter = docPos + QPointF(currentSize.width() / 2.0,
                                                       currentSize.height() / 2.0);
            const qreal rotation = obj->rotation;
            QPolygonF docCorners;
            docCorners << rotatePoint(docPos, docCenter, rotation)
                       << rotatePoint(docPos + QPointF(currentSize.width(), 0), docCenter, rotation)
                       << rotatePoint(docPos + QPointF(currentSize.width(), currentSize.height()), docCenter, rotation)
                       << rotatePoint(docPos + QPointF(0, currentSize.height()), docCenter, rotation);
            QPolygonF vpCorners;
            for (const QPointF& pt : docCorners) {
                vpCorners << camera().documentToViewport(pt);
            }

            // The cache holds the object at its original size at this zoom
            const qreal cacheDpr = m_dragObjectRenderedCache.devicePixelRatio();
            const QSizeF cacheLogicalSize(m_dragObjectRenderedCache.width() / cacheDpr,
                                          m_dragObjectRenderedCache.height() / cacheDpr);
            QPolygonF sourceRect;
            sourceRect << QPointF(0, 0)
                       << QPointF(cacheLogicalSize.width(), 0)
                       << QPointF(cacheLogicalSize.width(), cacheLogicalSize.height())
                       << QPointF(0, cacheLogicalSize.height());

            QTransform blitTransform;
            if (QTransform::quadToQuad(sourceRect, vpCorners, blitTransform)) {
                OverlayItem blit = Overlay::pixmapAt(&m_dragObjectRenderedCache, QPointF(0, 0),
                                                     false, true);
                blit.transform = blitTransform;
                out << blit;
            } else {
                // Simple draw at the viewport position (shouldn't normally happen)
                out << Overlay::pixmapAt(&m_dragObjectRenderedCache,
                                         camera().documentToViewport(docPos).toPoint(), false, false);
            }
        }
    } else {
        // Multi-selection or no cache: the objects themselves
        if (m_selectedObjects.isEmpty()) return;

        // In the order they have on a page, not the one they were selected in
        QList<InsertedObject*> objects = m_selectedObjects;
        objects.removeAll(nullptr);
        std::stable_sort(objects.begin(), objects.end(),
                         [](const InsertedObject* a, const InsertedObject* b) {
                             return std::pair(a->getLayerAffinity(), a->zOrder)
                                 < std::pair(b->getLayerAffinity(), b->zOrder);
                         });
        for (InsertedObject* obj : std::as_const(objects)) {
            if (!obj->visible) continue;

            // BF.4: the page/tile ORIGIN only; render() applies obj->position
            // (the locator never loads a page or tile)
            QPointF origin;
            if (const ObjectLocator::Location located = m_services.objectLocator().locate(obj, m_services.currentPage())) {
                origin = document()->isEdgeless()
                    ? QPointF(located.tile.first * Document::EDGELESS_TILE_SIZE,
                              located.tile.second * Document::EDGELESS_TILE_SIZE)
                    : camera().pagePosition(located.pageIndex);
            }

            const QPointF viewportOrigin = camera().documentToViewport(origin);
            OverlayItem item;
            item.kind = OverlayItem::Kind::Object;
            item.object = obj;
            item.antialias = true;
            item.smoothPixmaps = true;
            item.transform.translate(viewportOrigin.x(), viewportOrigin.y());
            item.transform.scale(camera().zoom(), camera().zoom());
            out << item;
        }
    }

    // Also the selection handles
    addObjectSelectionOverlays(out);
}
