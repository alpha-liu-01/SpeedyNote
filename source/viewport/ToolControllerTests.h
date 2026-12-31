#pragma once

// ============================================================================
// ToolControllerTests - routing and behaviour of the tool controllers (R1 4)
// ============================================================================
// Run with: speedynote --test-tool-controllers (debug-output builds)
//
// The viewport suite drives each tool's behaviour; the golden frames check
// what they draw. These cover what the controller split introduced: which
// controller a pointer sequence, a command or an overlay goes to, and the
// state the Pen, Pan and Eraser controllers now own.
// ============================================================================

#include "TestCanvas.h"
#include "CpuCanvas.h"
#include "tools/EraserController.h"
#include "tools/LassoController.h"
#include "tools/ObjectSelectController.h"
#include "tools/TextBoxController.h"
#include "tools/LinkController.h"
#include "tools/HighlighterController.h"
#include "tools/PanController.h"
#include "tools/PenController.h"
#include "CanvasMap.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../layers/VectorLayer.h"
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"
#include "../objects/TextBoxObject.h"
#include "../objects/UnknownObject.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QTemporaryDir>

#include <functional>
#include <memory>

class ToolControllerTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<bool()> fn; };
        const Test tests[] = {
            {"a stroke finishes even if the tool changes mid-stroke", testSequenceOwnership},
            {"the eraser end erases through a pen sequence", testEraserLatch},
            {"commands go to the current tool's controller", testCommandRouting},
            {"escape: gesture, then link pairing, then selection", testEscapeOrder},
            {"overlay slots keep the frame's order", testOverlaySlotOrder},
            {"pan: drag, cursor, tool switch ends the drag", testPanController},
            {"straight line: preview, stroke, cancel", testStraightLine},
            {"settings live in the controllers", testSettings},
            {"lasso: move by dragging, applied on tool switch, undoable", testLassoMoveAndApply},
            {"lasso: copy, paste in another view, cut", testLassoClipboard},
            {"lasso: recolour, and undo/redo keep the selection in step", testLassoRecolor},
            {"lasso: off-page claim and tap, escape mid-path", testLassoOffPageAndEscape},
            {"lasso: strokes to another layer and back", testLassoToLayer},
            {"lasso: what was pasted is selected", testLassoPasteAndSelect},
            {"lasso: takes objects where there are no strokes", testLassoTakesObjects},
            {"objects: pasted in the middle, arranged as they were", testObjectsPastedInMiddle},
            {"text boxes: selected before another one is added", testTextBoxSelectedFirst},
            {"objects: drag drawn as the snapshot frame, undoable", testObjectDrag},
            {"objects: the shared selection draws under other tools", testObjectSelectionShared},
            {"objects: tool switch drops the selection, except into Adjust", testObjectDeactivate},
            {"objects: copy, paste and delete through the commands", testObjectCommands},
            {"objects: mode signals carry the new mode", testObjectModeSignals},
            {"objects: one only a newer version knows, with its files", testUnknownObject},
            {"objects: page refreshes wait for the selection to drop", testObjectDeferredPages},
            {"objects: a removed object leaves selection and hover", testObjectRelease},
            {"objects: removing pages again drops the selection", testObjectPageRedo},
            {"lasso: strokes in tiles that were unloaded since", testLassoUnloadedTiles},
            {"lasso: undo keeps the order of the strokes", testLassoUndoOrder},
            {"text boxes: the box being edited is left out of its page", testTextBoxSuppressed},
            {"text boxes: editor signals stop when the controller goes", testTextBoxDisconnect},
            {"text boxes: deleting the edited box ends the edit, no commit", testTextBoxGoingAway},
            {"links: a fresh controller has the viewport's dark mode", testLinkDarkMode},
            {"links: pairing two slots announces the slot change", testLinkPairing},
            {"links: deleting the origin drops a half-made link", testLinkGoingAway},
            {"links: warnings reach userWarning", testLinkWarning},
            {"highlighter: every tool has its own controller", testHighlighterMapped},
            {"highlighter: settings signals carry the new value", testHighlighterSettings},
            {"highlighter: escape and tool switch drop the text selection", testHighlighterSelectionSignals},
            {"highlighter: a finalized selection reaches textSelected", testHighlighterTextSelected},
            {"tool policy: right button, hover and menu go to the tool", testToolRouting},
            {"tool policy: straight line from the Eraser is a full tool switch", testStraightLineFromEraser},
            {"tool policy: leaving the Highlighter commits Adjust", testLeaveHighlighterCommitsAdjust},
            {"lasso: undo while something moved is still in the hand", testLassoUndoWhileMoved},
            {"lasso: what was moved gets into the notebook when asked to", testLassoSettled},
            {"lasso: not everything of a canvas seen from far away", testSelectAllFarAway},
            {"a shape that is being pulled goes with its tool", testShapeAndToolSwitch},
            {"pages change while the pen is down", testPagesChangeWhileWriting},
            {"text boxes: an emptied one goes, and no other", testEmptiedTextBox},
            {"links: only those that can do no harm are opened", testLinksThatDoHarm},
            {"far away: paper and layers of tiles that aren't in memory", testFarAwayFromFiles},
        };
        int passed = 0;
        int failed = 0;
        for (const Test& t : tests) {
            s_failures = 0;
            const bool ok = t.fn() && s_failures == 0;
            qDebug().noquote() << (ok ? "  PASS" : "  FAIL") << t.name;
            ok ? ++passed : ++failed;
        }
        qDebug().noquote() << QStringLiteral("=== Results: %1 passed, %2 failed ===")
                                  .arg(passed).arg(failed);
        return failed == 0;
    }

private:
    static inline int s_failures = 0;

    static bool check(bool condition, const QString& what)
    {
        if (!condition) {
            ++s_failures;
            if (s_failures <= 10) {
                qWarning().noquote() << "    check failed:" << what;
            }
        }
        return condition;
    }

    struct Fixture {
        std::unique_ptr<Document> doc;
        TestCanvas::Owned view;

        explicit Fixture(int pages = 2)
        {
            doc = Document::createNew(QStringLiteral("ControllerTest"));
            while (doc->pageCount() < pages) {
                doc->addPage();
            }
            view = TestCanvas::createOwned();
            TestCanvas::of(view)->resize(800, 600);
            view->setDocument(doc.get());
            TestCanvas::of(view)->grab();
            view->setZoomLevel(1.0);
            view->setPanOffset(QPointF(-20, -20));
        }
        ~Fixture()
        {
            view.reset();
            doc.reset();
        }

        VectorLayer* layer(int page = 0) { return doc->page(page)->activeLayer(); }

        PointerEvent event(PointerEvent::Type type, QPointF pageLocal, bool eraser = false,
                           int page = 0) const
        {
            PointerEvent pe;
            pe.type = type;
            pe.source = PointerEvent::Stylus;
            pe.viewportPos = view->pageToViewport(page, pageLocal);
            pe.pageHit = view->viewportToPage(pe.viewportPos);
            pe.button = Qt::LeftButton;
            pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
            pe.pressure = 1.0;
            pe.isEraser = eraser;
            return pe;
        }

        void stroke(QPointF from, QPointF to, int steps = 8)
        {
            view->handlePointerEvent(event(PointerEvent::Press, from));
            for (int i = 1; i <= steps; ++i) {
                view->handlePointerEvent(event(PointerEvent::Move, from + (to - from) * (i / qreal(steps))));
            }
            view->handlePointerEvent(event(PointerEvent::Release, to));
        }
    };

    static VectorStroke line(QPointF from, QPointF to)
    {
        VectorStroke s;
        s.color = Qt::black;
        s.baseThickness = 4.0;
        for (int i = 0; i <= 20; ++i) {
            StrokePoint pt;
            pt.pos = from + (to - from) * (i / 20.0);
            pt.pressure = 1.0;
            s.points.append(pt);
        }
        s.updateBoundingBox();
        return s;
    }

    /// Draw a lasso around the page rect @p r (a closed path, 6 samples per side).
    static void lassoAround(Fixture& f, const QRectF& r)
    {
        const QPointF corners[] = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft(),
                                   r.topLeft()};
        f.view->handlePointerEvent(f.event(PointerEvent::Press, corners[0]));
        for (int c = 1; c < 5; ++c) {
            for (int s = 1; s <= 6; ++s) {
                f.view->handlePointerEvent(f.event(
                    PointerEvent::Move, corners[c - 1] + (corners[c] - corners[c - 1]) * (s / 6.0)));
            }
        }
        f.view->handlePointerEvent(f.event(PointerEvent::Release, corners[4]));
    }

    // ----- Routing -----

    static bool testSequenceOwnership()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        const int before = f.layer()->strokeCount();
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(100, 100)));
        for (int i = 1; i <= 5; ++i) {
            f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(100 + 30 * i, 120)));
        }
        check(f.view->m_penTool->isDrawing(), "the pen is drawing");
        // A shortcut switches the tool while the pen is down
        f.view->setCurrentTool(ToolType::Lasso);
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(250, 120)));
        check(!f.view->m_penTool->isDrawing(), "the release finished the stroke");
        check(f.layer()->strokeCount() == before + 1, "the stroke was kept");
        check(!f.view->m_lassoTool->m_isDrawingLasso, "the lasso never started");
        check(!f.view->m_input.pointerActive(), "the sequence ended");
        return true;
    }

    static bool testEraserLatch()
    {
        Fixture f;
        f.layer()->addStroke(line(QPointF(300, 50), QPointF(300, 400)));
        const int before = f.layer()->strokeCount();
        const int undoBefore = f.view->undoStack().size();
        f.view->setCurrentTool(ToolType::Pen);
        // The tip presses; the driver reports the eraser from the first move on
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(200, 200)));
        for (int i = 1; i <= 10; ++i) {
            f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(200 + 20 * i, 200), true));
        }
        check(f.layer()->strokeCount() == before - 1,
              QStringLiteral("the crossed stroke was erased (%1 -> %2)")
                  .arg(before).arg(f.layer()->strokeCount()));
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(400, 200), true));
        check(!f.view->m_input.pointerActive() && !f.view->m_input.hardwareEraserActive(),
              "the release ended the sequence and the latch");
        check(f.view->undoStack().size() >= undoBefore + 1, "the erase is undoable");
        return true;
    }

    static bool testCommandRouting()
    {
        Fixture f;
        f.layer()->addStroke(line(QPointF(100, 100), QPointF(300, 120)));

        // Pen: copy does nothing (no clipboard content appears)
        LassoController::s_clipboard.clear();
        f.view->setCurrentTool(ToolType::Pen);
        f.view->handleCopyAction();
        check(!f.view->hasStrokesInClipboard(), "copy under the Pen is a no-op");

        // Lasso: select the stroke, copy fills the clipboard
        f.view->setCurrentTool(ToolType::Lasso);
        const QPointF corners[] = {{80, 80}, {320, 80}, {320, 140}, {80, 140}, {80, 80}};
        f.view->handlePointerEvent(f.event(PointerEvent::Press, corners[0]));
        for (int c = 1; c < 5; ++c) {
            for (int s = 1; s <= 6; ++s) {
                f.view->handlePointerEvent(f.event(
                    PointerEvent::Move, corners[c - 1] + (corners[c] - corners[c - 1]) * (s / 6.0)));
            }
        }
        f.view->handlePointerEvent(f.event(PointerEvent::Release, corners[4]));
        check(f.view->m_lassoTool->m_lassoSelection.isValid(), "the lasso selected the stroke");
        f.view->handleCopyAction();
        check(f.view->hasStrokesInClipboard(), "copy under the Lasso fills the clipboard");
        f.view->handleDeleteAction();
        check(!f.view->m_lassoTool->m_lassoSelection.isValid() && f.layer()->strokeCount() == 0,
              "delete under the Lasso removes the selection");

        // The off-page claim follows the tool too: Pen claims nothing
        f.view->setCurrentTool(ToolType::Pen);
        check(!f.view->toolClaimsOffPagePress(f.event(PointerEvent::Press, QPointF(-200, -200))),
              "the Pen claims no off-page press");
        LassoController::s_clipboard.clear();
        return true;
    }

    static bool testEscapeOrder()
    {
        Fixture f;
        f.layer()->addStroke(line(QPointF(100, 100), QPointF(300, 120)));
        f.view->setCurrentTool(ToolType::Lasso);
        const QPointF corners[] = {{80, 80}, {320, 80}, {320, 140}, {80, 140}, {80, 80}};
        f.view->handlePointerEvent(f.event(PointerEvent::Press, corners[0]));
        for (int c = 1; c < 5; ++c) {
            f.view->handlePointerEvent(f.event(PointerEvent::Move, corners[c]));
        }
        f.view->handlePointerEvent(f.event(PointerEvent::Release, corners[4]));
        f.view->m_links->m_positionPairing.active = true;

        check(f.view->handleEscapeKey(), "first escape is handled");
        check(!f.view->m_lassoTool->m_lassoSelection.isValid() && f.view->m_links->m_positionPairing.active,
              "the lasso selection goes before the pairing");
        check(f.view->handleEscapeKey() && !f.view->m_links->m_positionPairing.active,
              "the second escape ends the pairing");
        check(!f.view->handleEscapeKey(), "nothing left to cancel");

        // ObjectSelect: a selection is dropped only after the pairing
        auto image = std::make_unique<ImageObject>();
        image->position = QPointF(400, 300);
        image->size = QSizeF(80, 60);
        InsertedObject* obj = image.get();
        f.doc->page(0)->addObject(std::move(image));
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->selectObject(obj, false);
        f.view->m_links->m_positionPairing.active = true;
        check(f.view->handleEscapeKey() && !f.view->m_links->m_positionPairing.active
                  && f.view->hasSelectedObjects(),
              "the pairing goes before the object selection");
        check(f.view->handleEscapeKey() && !f.view->hasSelectedObjects(),
              "then the selection");
        return true;
    }

    static bool testOverlaySlotOrder()
    {
        const CpuCanvas cpu;  // the paths and the selection come as pixmaps, told apart here
        Fixture f;
        f.layer()->addStroke(line(QPointF(100, 100), QPointF(300, 120)));
        f.view->setCurrentTool(ToolType::Lasso);
        const QPointF corners[] = {{80, 80}, {320, 80}, {320, 140}, {80, 140}, {80, 80}};
        f.view->handlePointerEvent(f.event(PointerEvent::Press, corners[0]));
        for (int c = 1; c < 5; ++c) {
            f.view->handlePointerEvent(f.event(PointerEvent::Move, corners[c]));
        }
        f.view->handlePointerEvent(f.event(PointerEvent::Release, corners[4]));
        TestCanvas::of(f.view)->grab();  // builds the selection cache

        // The pen's eraser end hovers in lasso-eraser mode, drawing its path,
        // over the Lasso tool's selection
        EraserController& eraser = *f.view->m_eraserTool;
        eraser.m_mode = DocumentViewport::EraserMode::Normal;
        f.view->m_input.m_hardwareEraserActive = true;
        f.view->m_pointerInViewport = true;
        f.view->m_input.setLastPointerPos(QPointF(500, 400));
        eraser.m_isDrawingLasso = true;
        eraser.m_lassoPageIndex = 0;
        eraser.m_lassoPath << QPointF(400, 300) << QPointF(500, 320) << QPointF(450, 380);
        // Within a slot the controllers keep a fixed order (pen, lasso,
        // objects, legacy, eraser): a straight line preview, were one in progress,
        // comes first, then the Lasso tool's own path
        LassoController& lasso = *f.view->m_lassoTool;
        lasso.m_isDrawingLasso = true;
        lasso.m_lassoPath << QPointF(350, 300) << QPointF(420, 310) << QPointF(380, 360);
        // An object selected too: its box comes after the lasso selection
        auto image = std::make_unique<ImageObject>();
        image->position = QPointF(500, 100);
        image->size = QSizeF(80, 60);
        InsertedObject* obj = image.get();
        f.doc->page(0)->addObject(std::move(image));
        f.view->m_objectTool->m_selectedObjects.append(obj);
        PenController& pen = *f.view->m_penTool;
        pen.m_isDrawingStraightLine = true;
        pen.m_straightLinePageIndex = 0;
        pen.m_straightLineStart = QPointF(100, 500);
        pen.m_straightLinePreviewEnd = QPointF(300, 520);

        CanvasScene scene;
        ViewportPerfMonitor::FrameSampler sampler(f.view->m_perf, f.view->rect(), f.view->size(), 1.0);
        f.view->buildScene(scene, f.view->rect(), sampler);
        const OverlayList& items = scene.viewportOverlays;
        int eraserPath = -1, selectionBlit = -1, cursor = -1, straightLine = -1, lassoPath = -1;
        for (int i = 0; i < items.size(); ++i) {
            const OverlayItem& it = items.at(i);
            if (it.kind == OverlayItem::Kind::Line && straightLine < 0)
                straightLine = i;
            if (it.kind == OverlayItem::Kind::Pixmap && it.pixmap == &eraser.m_lassoPathCache.pixmap())
                eraserPath = i;
            if (it.kind == OverlayItem::Kind::Pixmap && it.pixmap == &lasso.m_lassoPathCache.pixmap())
                lassoPath = i;
            if (it.kind == OverlayItem::Kind::Pixmap && it.pixmap == &f.view->m_lassoTool->m_selectionStrokeCache)
                selectionBlit = i;
            if (it.kind == OverlayItem::Kind::Ellipse && it.centre == QPointF(500, 400))
                cursor = i;
        }
        check(eraserPath >= 0 && selectionBlit >= 0 && cursor >= 0,
              QStringLiteral("all three present (%1, %2, %3)").arg(eraserPath).arg(selectionBlit).arg(cursor));
        check(eraserPath < selectionBlit, "the eraser lasso path is below the selection");
        check(straightLine >= 0 && straightLine < eraserPath,
              "within a slot, the pen's overlay comes before the eraser's");
        check(cursor == items.size() - 1, "the eraser cursor is on top");
        check(straightLine < lassoPath && lassoPath < eraserPath,
              QStringLiteral("the lasso path is between the pen's and the eraser's (%1, %2, %3)")
                  .arg(straightLine).arg(lassoPath).arg(eraserPath));
        // The lasso selection's items, then the object selection's
        OverlayList lassoItems, objectItems;
        lasso.contributeOverlays(lassoItems, ToolController::OverlaySlot::Selection);
        f.view->m_objectTool->contributeOverlays(objectItems, ToolController::OverlaySlot::Selection);
        const int firstObject = selectionBlit + int(lassoItems.size());
        check(!objectItems.isEmpty() && firstObject < items.size()
                  && items.at(firstObject).kind == objectItems.first().kind
                  && items.at(firstObject).polygon == objectItems.first().polygon
                  && items.at(firstObject).rect == objectItems.first().rect,
              "the object selection follows the lasso selection");

        f.view->m_objectTool->m_selectedObjects.clear();
        lasso.m_isDrawingLasso = false;
        lasso.m_lassoPath.clear();
        eraser.m_isDrawingLasso = false;
        pen.m_isDrawingStraightLine = false;
        f.view->m_input.m_hardwareEraserActive = false;
        return true;
    }

    // ----- Controllers -----

    static bool testPanController()
    {
        Fixture f(4);
        TestCanvas::of(f.view)->show();  // view gestures only start on a visible viewport
        f.view->setCurrentTool(ToolType::Pan);
        check(TestCanvas::of(f.view)->cursor().shape() == Qt::OpenHandCursor, "open hand when idle");
        const QPointF start = f.view->panOffset();
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(300, 300)));
        check(f.view->m_panTool->isDragging() && TestCanvas::of(f.view)->cursor().shape() == Qt::ClosedHandCursor,
              "closed hand while dragging");
        f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(300, 240)));
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(300, 240)));
        check(!f.view->m_panTool->isDragging() && TestCanvas::of(f.view)->cursor().shape() == Qt::OpenHandCursor,
              "the release ends the drag");
        check(qAbs(f.view->panOffset().y() - (start.y() + 60)) < 0.5,
              QStringLiteral("dragging up 60 px pans down 60: %1 -> %2")
                  .arg(start.y()).arg(f.view->panOffset().y()));

        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(300, 300)));
        f.view->setCurrentTool(ToolType::Pen);
        check(!f.view->m_panTool->isDragging() && !f.view->isGestureActive(),
              "switching tools ends the drag and its gesture");
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(300, 300)));
        check(!f.view->m_input.pointerActive(), "the late release still ends the sequence");
        return true;
    }

    static bool testStraightLine()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        f.view->setStraightLineMode(true);
        const int before = f.layer()->strokeCount();
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(100, 300)));
        f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(250, 320)));
        PenController& pen = *f.view->m_penTool;
        check(pen.isDrawingStraightLine() && pen.m_straightLinePreviewEnd == QPointF(250, 320),
              "the preview follows the pointer");
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(400, 300)));
        check(f.layer()->strokeCount() == before + 1 && !pen.isDrawingStraightLine(),
              "the release creates the line");
        const VectorStroke& made = f.layer()->strokes().last();
        check(made.points.size() == 2 && made.points.first().pos == QPointF(100, 300)
                  && made.points.last().pos == QPointF(400, 300),
              "a two-point stroke from press to release");

        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(100, 400)));
        f.view->setStraightLineMode(false);
        check(!pen.isDrawingStraightLine(), "turning the mode off cancels the line");
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(300, 400)));
        check(f.layer()->strokeCount() == before + 1, "a cancelled line adds nothing");

        f.view->setStraightLineMode(true);
        f.view->setCurrentTool(ToolType::Eraser);
        check(!f.view->straightLineMode(), "switching to the Eraser turns the mode off");
        return true;
    }

    static bool testSettings()
    {
        Fixture f;
        f.view->setPenThickness(500.0);
        f.view->setMarkerThickness(0.1);
        f.view->setPenColor(QColor(10, 20, 30));
        check(f.view->penThickness() == 100.0 && f.view->markerThickness() == 1.0
                  && f.view->penColor() == QColor(10, 20, 30),
              "pen settings clamp and round-trip through the controller");
        f.view->setEraserSize(1000.0);
        check(f.view->eraserSize() == DocumentViewport::ERASER_MAX_SIZE_DOC_UNITS,
              "eraser size clamps");

        // Changing the eraser mode mid-lasso drops the lasso
        f.view->setCurrentTool(ToolType::Eraser);
        f.view->setEraserMode(DocumentViewport::EraserMode::Lasso);
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(100, 100)));
        check(f.view->m_eraserTool->isDrawingLasso(), "the eraser lasso started");
        f.view->setEraserMode(DocumentViewport::EraserMode::Normal);
        check(!f.view->m_eraserTool->isDrawingLasso() && !f.view->m_input.pointerActive(),
              "a mode change drops the lasso and the sequence");
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(100, 100)));
        return true;
    }

    // ----- Lasso -----

    static bool testLassoMoveAndApply()
    {
        Fixture f;
        f.layer()->addStroke(line(QPointF(100, 100), QPointF(300, 120)));
        QVector<bool> selectionSignals;
        QObject::connect(f.view.get(), &DocumentViewport::lassoSelectionChanged,
                         [&](bool has) { selectionSignals.append(has); });
        f.view->setCurrentTool(ToolType::Lasso);
        lassoAround(f, QRectF(80, 80, 240, 60));
        LassoController& lasso = *f.view->m_lassoTool;
        check(lasso.hasSelection() && selectionSignals == QVector<bool>{true},
              "the selection exists and was announced");

        // Drag the inside of the box by (50, 80)
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(200, 110)));
        check(lasso.m_isTransformingSelection && lasso.m_transformHandle == LassoController::HandleHit::Inside,
              "a press inside the box starts a move");
        const bool snapshots = f.view->activeRenderer().supportsSnapshots();
        check(lasso.m_selectionBackgroundSnapshot.isNull() != snapshots,
              "the background was captured, if this canvas needs it");
        f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(250, 190)));
        {
            CanvasScene scene;
            ViewportPerfMonitor::FrameSampler sampler(f.view->m_perf, f.view->rect(), f.view->size(), 1.0);
            f.view->buildScene(scene, f.view->rect(), sampler);
            check(scene.snapshot.pixmap
                      == (snapshots ? &lasso.m_selectionBackgroundSnapshot : nullptr),
                  "frames during the drag are the snapshot, or none");
        }
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(250, 190)));
        check(!lasso.m_isTransformingSelection && !f.view->m_input.pointerActive(),
              "the release ends the drag and the sequence");
        check(qAbs(lasso.selection().offset.x() - 50) < 0.01 && qAbs(lasso.selection().offset.y() - 80) < 0.01,
              "the move is pending in the selection");
        check(f.layer()->strokes().first().points.first().pos == QPointF(100, 100),
              "the layer is untouched until the selection is released");

        const int undoBefore = f.view->undoStack().size();
        f.view->setCurrentTool(ToolType::Pen);
        check(!lasso.hasSelection() && selectionSignals == (QVector<bool>{true, false}),
              "leaving the tool releases the selection");
        check(f.layer()->strokeCount() == 1
                  && f.layer()->strokes().first().points.first().pos == QPointF(150, 180),
              "leaving the tool writes the move");
        check(f.view->undoStack().size() == undoBefore + 1, "as one undo entry");
        f.view->undo();
        check(f.layer()->strokeCount() == 1
                  && f.layer()->strokes().first().points.first().pos == QPointF(100, 100),
              "undo puts the stroke back");
        return true;
    }

    static bool testLassoUndoWhileMoved()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        f.stroke(QPointF(100, 100), QPointF(300, 120));
        check(f.layer()->strokeCount() == 1 && f.view->canUndo(), "written");
        const QPointF was = f.layer()->strokes().first().points.first().pos;
        f.view->setCurrentTool(ToolType::Lasso);
        lassoAround(f, QRectF(80, 80, 240, 60));
        f.stroke(QPointF(200, 110), QPointF(250, 190));
        LassoController& lasso = *f.view->m_lassoTool;
        check(lasso.hasSelection() && lasso.selection().hasTransform(), "moved, and still in the hand");
        f.view->undo();
        check(f.layer()->strokeCount() == 1 && (f.layer()->strokes().first().points.first().pos - was).manhattanLength() < 0.01, "undo takes back the move");
        f.view->undo();
        check(f.layer()->strokeCount() == 0 && !lasso.hasSelection(), "and then the stroke, with its frame");
        f.view->setCurrentTool(ToolType::Pen);
        check(f.layer()->strokeCount() == 0, "which doesn't come back by itself");
        f.view->redo();
        f.view->redo();
        check(f.layer()->strokeCount() == 1, "only with Redo");
        return true;
    }

    static bool testLassoSettled()
    {
        Fixture f;
        f.layer()->addStroke(line(QPointF(100, 100), QPointF(300, 120)));
        f.view->setCurrentTool(ToolType::Lasso);
        lassoAround(f, QRectF(80, 80, 240, 60));
        f.stroke(QPointF(200, 110), QPointF(250, 190));
        f.view->settleEdits();
        check(f.layer()->strokeCount() == 1 && f.layer()->strokes().first().points.first().pos == QPointF(150, 180), "as before the app is ended");
        return true;
    }

    static bool testSelectAllFarAway()
    {
        const auto doc = Document::createNew(QStringLiteral("Far"), Document::Mode::Edgeless);
        for (const int x : {0, 9}) {
            doc->getOrCreateTile(x, 0)->activeLayer()->addStroke(line(QPointF(100, 100), QPointF(300, 120)));
        }
        TestCanvas widget;
        DocumentViewport& view = widget.viewport();
        widget.resize(800, 600);
        view.setDocument(doc.get());
        view.setCurrentTool(ToolType::Lasso);
        view.setZoomLevel(0.05);
        check(view.isMap(), "far away");
        view.handleSelectAllAction();
        check(!view.m_lassoTool->hasSelection(), "nothing is selected");
        return true;
    }

    static bool testShapeAndToolSwitch()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        f.view->setStraightLineMode(true);
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(100, 300)));
        f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(250, 320)));
        f.view->setCurrentTool(ToolType::Lasso);
        check(!f.view->m_penTool->isDrawingStraightLine(), "no longer pulled");
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(400, 300)));
        check(f.layer()->strokeCount() == 0 && !f.view->m_input.pointerActive(), "and nothing is drawn");
        return true;
    }

    static bool testPagesChangeWhileWriting()
    {
        for (const bool shape : {false, true}) {
            Fixture f(3);
            f.view->setCurrentTool(ToolType::Pen);
            f.view->setStraightLineMode(shape);
            const QString page = f.doc->pageUuidAt(0);
            f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(100, 100)));
            f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(150, 110)));
            f.view->session()->insertPage(0);
            const int now = f.doc->pageIndexByUuid(page);
            check(now == 1, "another page before it");
            for (int x = 200; x <= 300; x += 20) {
                f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(x, 120), false, now));
            }
            f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(300, 120), false, now));
            check(f.layer(0)->strokeCount() == 0 && f.layer(now)->strokeCount() == 1, "the ink stays on its page");
            f.view->undo();
            check(f.layer(now)->strokeCount() == 0, "also for Undo");
        }
        Fixture f(3);
        f.view->setCurrentTool(ToolType::Pen);
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(100, 100)));
        f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(150, 110)));
        f.view->session()->deletePages({0});
        f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(200, 110)));
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(200, 110)));
        check(f.doc->pageCount() == 2 && f.layer(0)->strokeCount() == 0 && !f.view->m_input.pointerActive(), "with the page, the stroke goes, too");
        return true;
    }

    /// Coloured paper, a hidden layer and layers in another order than in the files
    static bool testFarAwayFromFiles()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("Far.snb"));
        {
            const auto doc = Document::createNew(QStringLiteral("Far"), Document::Mode::Edgeless);
            doc->defaultBackgroundColor = QColor(255, 240, 180);
            doc->addEdgelessLayer(QStringLiteral("Red"));
            for (int x = 0; x < 12; ++x) {
                Page* tile = doc->getOrCreateTile(x, 0);
                VectorStroke black = line(QPointF(200, 512), QPointF(800, 512)), red = black;
                black.baseThickness = red.baseThickness = 400;
                red.color = Qt::red;
                tile->layer(0)->addStroke(black);
                tile->layer(1)->addStroke(red);
                doc->markTileDirty({x, 0});
            }
            check(doc->saveBundle(path), "saved");
        }
        const auto look = [&](Document& doc, const QPointF& at) {
            TestCanvas widget;
            DocumentViewport& view = widget.viewport();
            widget.resize(800, 600);
            view.setDocument(&doc);
            view.setZoomLevel(0.05);
            view.setPanOffset(QPointF(-1000, -5000));
            QImage image;
            for (QElapsedTimer t = [] { QElapsedTimer e; e.start(); return e; }(); t.elapsed() < 3000;) {
                image = widget.grab().toImage();
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                if (view.m_map && view.m_map->m_running == 0 && view.m_map->m_wanted.isEmpty()) {
                    break;
                }
            }
            image = widget.grab().toImage();
            check(view.isMap() && doc.tileCount() < 12, "from the files");
            return image.pixelColor((view.documentToViewport(at) * image.devicePixelRatio()).toPoint());
        };
        const QPointF ink(10 * 1024 + 500, 512), paper(10 * 1024 + 500, 100);
        auto doc = Document::loadBundle(path);
        check(look(*doc, ink).red() > 200 && look(*doc, ink).green() < 60, "the upper layer covers the other");
        const QColor sheet = look(*doc, paper);
        check(sheet.blue() < 220 && sheet.red() > 240, QStringLiteral("the paper has its colour (%1)").arg(sheet.name()));
        doc->moveEdgelessLayer(1, 0);
        check(look(*doc, ink).red() < 60, "after the layers have changed places");
        doc->moveEdgelessLayer(0, 1);
        doc->setEdgelessLayerVisible(1, false);
        check(look(*doc, ink).red() < 60, "one is hidden");
        return true;
    }

    static bool testLassoClipboard()
    {
        LassoController::s_clipboard.clear();
        Fixture a;
        Fixture b;
        a.layer()->addStroke(line(QPointF(100, 100), QPointF(300, 120)));
        QVector<bool> clipboardSignals;
        QObject::connect(a.view.get(), &DocumentViewport::strokeClipboardChanged,
                         [&](bool has) { clipboardSignals.append(has); });
        a.view->setCurrentTool(ToolType::Lasso);
        lassoAround(a, QRectF(80, 80, 240, 60));
        a.view->copyLassoSelection();
        check(clipboardSignals == QVector<bool>{true} && b.view->hasStrokesInClipboard(),
              "copy fills the clipboard every view shares");

        b.view->setCurrentTool(ToolType::Lasso);
        b.view->handlePasteAction();
        const int page = b.view->currentPageIndex();
        VectorLayer* target = b.layer(page);
        check(target->strokeCount() == 1, "paste adds the stroke in the other view");
        if (target->strokeCount() == 1) {
            const VectorStroke& pasted = target->strokes().first();
            const QPointF expected = b.view->viewportToDocument(QPointF(400, 300))
                                     - b.view->pagePosition(page);
            check(QLineF(pasted.boundingBox.center(), expected).length() < 1.0,
                  "centred in the view");
            check(pasted.id != a.layer()->strokes().first().id, "with a new id");
        }

        a.view->cutLassoSelection();
        check(a.layer()->strokeCount() == 0 && !a.view->hasLassoSelection(),
              "cut removes the selection");
        LassoController::s_clipboard.clear();
        return true;
    }

    static bool testLassoRecolor()
    {
        Fixture f;
        f.layer()->addStroke(line(QPointF(100, 100), QPointF(300, 120)));
        f.view->setCurrentTool(ToolType::Lasso);
        lassoAround(f, QRectF(80, 80, 240, 60));
        LassoController& lasso = *f.view->m_lassoTool;
        TestCanvas::of(f.view)->grab();
        // The GPU canvas draws the strokes themselves
        check(lasso.m_selectionCacheDirty == f.view->overlaysAsGeometry(),
              "the selection cache is built, if this canvas uses it");

        const QColor red(255, 0, 0);
        f.view->recolorLassoSelection(red);
        check(f.layer()->strokes().first().color == red
                  && lasso.selection().selectedStrokes.first().color == red,
              "recolour changes the layer and the selection");
        check(lasso.hasSelection() && lasso.m_selectionCacheDirty, "the selection stays, repainted");

        TestCanvas::of(f.view)->grab();
        f.view->undo();
        check(f.layer()->strokes().first().color == Qt::black
                  && lasso.selection().selectedStrokes.first().color == Qt::black,
              "undo restores the colour in the selection too");
        check(lasso.m_selectionCacheDirty, "undo repaints the selection");
        f.view->redo();
        check(lasso.selection().selectedStrokes.first().color == red, "redo recolours the selection");
        return true;
    }

    static bool testLassoOffPageAndEscape()
    {
        Fixture f;
        f.layer()->addStroke(line(QPointF(100, 100), QPointF(300, 120)));
        f.view->setCurrentTool(ToolType::Lasso);
        lassoAround(f, QRectF(80, 80, 240, 60));
        LassoController& lasso = *f.view->m_lassoTool;
        const QRectF box = lasso.selection().boundingBox;

        PointerEvent onHandle = f.event(PointerEvent::Press, box.topLeft());
        check(f.view->toolClaimsOffPagePress(onHandle), "a handle claims the press");
        PointerEvent away = f.event(PointerEvent::Press, QPointF(-300, -300));
        check(!f.view->toolClaimsOffPagePress(away), "empty space does not");

        f.view->handleOffPagePanTap(Qt::NoModifier, {});
        check(!lasso.hasSelection() && f.layer()->strokeCount() == 1, "a tap drops the selection");

        // Escape abandons a path being drawn; the late release still ends the sequence
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(80, 80)));
        f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(200, 90)));
        check(lasso.gestureInFlight() && f.view->toolGestureInFlight(), "the path is in flight");
        check(f.view->handleEscapeKey() && !lasso.m_isDrawingLasso, "escape drops the path");
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(200, 90)));
        check(!f.view->m_input.pointerActive() && !lasso.hasSelection(),
              "the release ends the sequence and selects nothing");
        return true;
    }

    static bool testLassoToLayer()
    {
        for (const bool edgeless : {false, true}) {
            Fixture f;
            if (edgeless) {
                f.view->setDocument(nullptr);
                f.doc = Document::createNew(QStringLiteral("Canvas"), Document::Mode::Edgeless);
                f.doc->getOrCreateTile(0, 0);
                f.view->setDocument(f.doc.get());
                f.view->setZoomLevel(1.0);
                f.view->setPanOffset(QPointF(-20, -20));
                f.doc->addEdgelessLayer(QStringLiteral("Upper"));
            } else {
                f.doc->page(0)->addLayer(QStringLiteral("Upper"));
                f.doc->page(0)->activeLayerIndex = 0;
            }
            f.view->setEdgelessActiveLayerIndex(0);
            const auto on = [&](int layer) {
                const Page* page = edgeless ? f.doc->getTile(0, 0) : f.doc->page(0);
                return page && layer < page->layerCount() ? page->layer(layer)->strokeCount() : 0;
            };
            (edgeless ? f.doc->getTile(0, 0) : f.doc->page(0))->layer(0)->addStroke(line({100, 100}, {300, 120}));
            f.view->setCurrentTool(ToolType::Lasso);
            f.view->m_lassoTool->selectAll();
            check(f.view->hasLassoSelection(), "selected");
            f.view->moveSelectionToLayer(1);
            check(on(0) == 0 && on(1) == 1 && !f.view->hasLassoSelection(),
                  QStringLiteral("it is on the upper one: %1, %2").arg(on(0)).arg(on(1)));
            f.view->undo();
            check(on(0) == 1 && on(1) == 0, "undone in one step");
            f.view->redo();
            check(on(0) == 0 && on(1) == 1, "and again");
        }
        return true;
    }

    static bool testLassoPasteAndSelect()
    {
        LassoController::s_clipboard.clear();
        Fixture f;
        f.layer()->addStroke(line({100, 100}, {300, 120}));
        f.view->setCurrentTool(ToolType::Lasso);
        lassoAround(f, QRectF(80, 80, 240, 60));
        f.view->copyLassoSelection();
        f.view->pasteStrokes();
        const auto& selected = f.view->m_lassoTool->selection();
        check(f.layer()->strokeCount() == 2 && selected.selectedStrokes.size() == 1
              && selected.selectedStrokes.first().id == f.layer()->strokes().last().id, "the pasted one is selected");
        f.view->handleDeleteAction();
        check(f.layer()->strokeCount() == 1 && f.layer()->strokes().first().boundingBox.contains(QPointF(200, 110)),
              "so it can be deleted, and the first one stays");
        LassoController::s_clipboard.clear();
        return true;
    }

    static bool testLassoTakesObjects()
    {
        Fixture f;
        InsertedObject* first = addImage(f, {100, 100});
        InsertedObject* second = addImage(f, {220, 100});
        f.doc->page(0)->addLayer(QStringLiteral("Upper"));
        f.doc->page(0)->activeLayerIndex = 0;
        InsertedObject* upper = addImage(f, {340, 100});
        upper->layerAffinity = 0;
        f.view->setCurrentTool(ToolType::Lasso);
        lassoAround(f, QRectF(80, 80, 400, 120));
        check(f.view->selectedObjects().isEmpty(), "not in the old UI");
        f.view->setSelectsAnything(true);
        lassoAround(f, QRectF(80, 80, 400, 120));
        check(f.view->selectedObjects().size() == 2 && f.view->selectedObjects().contains(first)
              && f.view->selectedObjects().contains(second), "both on this layer");
        f.view->putDownSelection();
        check(f.view->selectedObjects().isEmpty(), "put down");
        f.stroke({140, 130}, {140, 130}, 0);
        check(f.view->selectedObjects() == QList<InsertedObject*>{first}, "a tap takes one");
        f.layer()->addStroke(line({110, 180}, {200, 185}));
        f.view->putDownSelection();
        lassoAround(f, QRectF(80, 80, 400, 120));
        check(f.view->hasLassoSelection() && f.view->selectedObjects().isEmpty(), "strokes come first");
        return true;
    }

    // ----- Objects -----

    static InsertedObject* addImage(Fixture& f, QPointF pos, int page = 0)
    {
        auto image = std::make_unique<ImageObject>();
        image->position = pos;
        image->size = QSizeF(80, 60);
        InsertedObject* obj = image.get();
        f.doc->page(page)->addObject(std::move(image));
        return obj;
    }

    static int objectOverlayCount(Fixture& f)
    {
        OverlayList items;
        f.view->m_objectTool->contributeOverlays(items, ToolController::OverlaySlot::Selection);
        return int(items.size());
    }

    static bool testObjectDrag()
    {
        Fixture f;
        InsertedObject* obj = addImage(f, QPointF(200, 150));
        f.view->setCurrentTool(ToolType::ObjectSelect);
        ObjectSelectController& objects = *f.view->m_objectTool;
        const int undoBefore = f.view->undoStack().size();

        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(240, 180)));
        check(objects.selectedObjects() == QList<InsertedObject*>{obj} && objects.m_isDraggingObjects,
              "a press on the object selects it and starts a drag");
        objects.m_dragUpdateTimer.invalidate();  // no 16 ms throttle in the test
        f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(290, 210)));
        {
            CanvasScene scene;
            ViewportPerfMonitor::FrameSampler sampler(f.view->m_perf, f.view->rect(), f.view->size(), 1.0);
            f.view->buildScene(scene, f.view->rect(), sampler);
            check(scene.snapshot.pixmap
                      == (f.view->activeRenderer().supportsSnapshots()
                              ? &objects.m_objectDragBackgroundSnapshot : nullptr),
                  "frames during the drag are the snapshot, or none");
        }
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(290, 210)));
        check(!objects.gestureInFlight() && !f.view->m_input.pointerActive(),
              "the release ends the drag and the sequence");
        check(QLineF(obj->position, QPointF(250, 180)).length() < 0.5,
              QStringLiteral("moved by (50, 30): (%1, %2)").arg(obj->position.x()).arg(obj->position.y()));
        check(f.view->undoStack().size() == undoBefore + 1, "one undo entry");
        f.view->undo();
        check(QLineF(obj->position, QPointF(200, 150)).length() < 0.5, "undo moves it back");
        return true;
    }

    static bool testObjectSelectionShared()
    {
        Fixture f;
        InsertedObject* obj = addImage(f, QPointF(200, 150));
        f.view->setCurrentTool(ToolType::Highlighter);
        check(objectOverlayCount(f) == 0, "nothing selected, nothing drawn under the Highlighter");
        f.view->selectObject(obj);
        check(objectOverlayCount(f) > 0, "a selection made under the Highlighter is drawn");
        check(f.view->controllerFor(ToolType::Highlighter) != f.view->m_objectTool.get()
                  && f.view->hasSelectedObjects(),
              "the selection lives in the object controller, not the tool");
        return true;
    }

    static bool testObjectDeactivate()
    {
        Fixture f;
        InsertedObject* obj = addImage(f, QPointF(200, 150));
        int selectionSignals = 0;
        QObject::connect(f.view.get(), &DocumentViewport::objectSelectionChanged,
                         [&]() { ++selectionSignals; });
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->selectObject(obj);
        const int afterSelect = selectionSignals;
        f.view->setCurrentTool(ToolType::Pen);
        check(!f.view->hasSelectedObjects() && selectionSignals == afterSelect + 1,
              "leaving ObjectSelect drops the selection, with a signal");

        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->selectObject(obj);
        f.view->m_highlighter->m_enteringAdjustMode = true;
        f.view->setCurrentTool(ToolType::Highlighter);
        f.view->m_highlighter->m_enteringAdjustMode = false;
        check(f.view->hasSelectedObjects(), "entering Adjust keeps it");
        return true;
    }

    static bool testObjectCommands()
    {
        Fixture f;
        ObjectSelectController::s_objectClipboard.clear();
        InsertedObject* obj = addImage(f, QPointF(200, 150));
        bool clipboardSignal = false;
        QObject::connect(f.view.get(), &DocumentViewport::objectClipboardChanged,
                         [&](bool has) { clipboardSignal = has; });
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->selectObject(obj);
        f.view->handleCopyAction();
        check(f.view->hasObjectsInClipboard() && clipboardSignal, "copy fills the object clipboard");
        // (handlePasteAction() first consults the system clipboard, which the
        // offscreen platform does not provide; paste from the object clipboard)
        f.view->m_objectTool->pasteObjects();
        check(f.doc->page(0)->objectCount() == 2, "paste adds a copy");
        f.view->handleDeleteAction();
        check(f.doc->page(0)->objectCount() == 1, "delete removes the selected copy");
        check(f.view->handleEscapeKey() && !f.view->hasObjectsInClipboard(),
              "escape with nothing selected clears the object clipboard");
        ObjectSelectController::s_objectClipboard.clear();
        return true;
    }

    static bool testObjectsPastedInMiddle()
    {
        ObjectSelectController::s_objectClipboard.clear();
        Fixture f;
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->selectObject(addImage(f, {40, 40}));
        f.view->selectObject(addImage(f, {160, 100}), true);
        f.view->handleCopyAction();
        const auto pasted = [&] {
            QRectF all;
            for (const InsertedObject* object : f.view->selectedObjects()) all |= object->boundingRect();
            return all;
        };
        f.view->pasteObjects();
        const QPointF middle = f.view->viewportToDocument({400, 300}) - f.view->pagePosition(0);
        const QList<InsertedObject*> two = f.view->selectedObjects();
        if (!check(two.size() == 2 && f.doc->page(0)->objectCount() == 4, "both, and they are selected")) return false;
        check((pasted().center() - middle).manhattanLength() < 2, "in the middle of the view");
        const QPointF apart = two[1]->position - two[0]->position;
        check(qAbs(qAbs(apart.x()) - 120) < 0.5 && qAbs(qAbs(apart.y()) - 60) < 0.5, "as far from each other as they were");
        f.view->pasteObjects();
        check((pasted().center() - middle - QPointF(20, 20)).manhattanLength() < 2, "the next ones not right on top of them");
        ObjectSelectController::s_objectClipboard.clear();
        return true;
    }

    static bool testTextBoxSelectedFirst()
    {
        Fixture f;
        auto text = std::make_unique<TextBoxObject>();
        text->text = QStringLiteral("Mine");
        text->position = QPointF(100, 100);
        text->size = QSizeF(200, 80);
        InsertedObject* box = text.get();
        f.doc->page(0)->addObject(std::move(text));
        f.view->setSelectsAnything(true);
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->setObjectInsertMode(DocumentViewport::ObjectInsertMode::Text);
        f.view->setObjectActionMode(DocumentViewport::ObjectActionMode::Create);
        f.stroke({150, 130}, {150, 130}, 0);
        check(f.doc->page(0)->objectCount() == 1 && f.view->selectedObjects().contains(box), "the one that is there");
        f.stroke({150, 300}, {350, 380});
        check(f.doc->page(0)->objectCount() == 2, "another one beside it");
        return true;
    }

    static bool testUnknownObject()
    {
        QTemporaryDir dir;
        const auto fileIn = [&](const char* bundle, const char* file) {
            return dir.filePath(QStringLiteral("%1/assets/%2").arg(QLatin1String(bundle), QLatin1String(file)));
        };
        const auto write = [](const QString& path, const QByteArray& data) {
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile file(path);
            check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "a file is written");
        };
        const auto read = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        Fixture f;
        check(f.doc->saveBundle(dir.filePath("a.snb")), "saved");
        write(fileIn("a.snb", "sounds/s.ogg"), "sound");
        write(fileIn("a.snb", "files/empty"), QByteArray());
        const QJsonObject json{
            {"type", "sound"}, {"id", "u"}, {"x", 200}, {"y", 150}, {"width", 100}, {"height", 60},
            {"zOrder", 0}, {"locked", false}, {"visible", true}, {"rotation", 0}, {"layerAffinity", -1},
            {"assets", QJsonArray{"assets/sounds/s.ogg", "assets/files/empty"}},
            {"marks", QJsonArray{1, QJsonObject{{"t", 2.5}}}}};
        f.doc->page(0)->addObject(InsertedObject::fromJson(json));
        InsertedObject* obj = f.doc->page(0)->objectById(QStringLiteral("u"));
        check(obj && obj->toJson() == json, "it is written as it was read");
        f.view->setCurrentTool(ToolType::ObjectSelect);
        ObjectSelectController& objects = *f.view->m_objectTool;

        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(240, 180)));
        objects.m_dragUpdateTimer.invalidate();
        f.view->handlePointerEvent(f.event(PointerEvent::Move, QPointF(290, 210)));
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(290, 210)));
        check(objects.selectedObjects() == QList<InsertedObject*>{obj}
                  && QLineF(obj->position, QPointF(250, 180)).length() < 0.5, "it can be dragged");
        for (const QPointF& corner : {QPointF(250, 180), QPointF(350, 240), QPointF(300, 180)}) {
            check(objects.objectHandleAtPoint(f.view->pageToViewport(0, corner))
                      == ObjectSelectController::HandleHit::None, "but not resized");
        }
        f.view->undo();
        check(obj->toJson() == json, "undo moves it back");

        f.view->selectObject(obj);
        f.view->handleCopyAction();
        objects.pasteObjects();
        check(f.doc->page(0)->objectCount() == 2, "it can be copied");
        f.view->undo();
        f.view->selectObject(f.doc->page(0)->objectById(QStringLiteral("u")));
        f.view->handleDeleteAction();
        check(f.doc->page(0)->objectCount() == 0, "and deleted");
        f.view->undo();
        obj = f.doc->page(0)->objectById(QStringLiteral("u"));
        check(obj && obj->toJson() == json, "undo brings all of it back");

        // Elsewhere, when the first notebook is gone
        check(QDir(dir.filePath("a.snb/assets")).removeRecursively(), "gone");
        const auto arrived = [&](const Fixture& g) {
            const auto& there = g.doc->page(0)->objects;
            return there.size() == 1 && there.front()->toJson().value("marks") == json.value("marks")
                && there.front()->size == QSizeF(100, 60);
        };
        {
            Fixture saved(1);
            check(saved.doc->saveBundle(dir.filePath("b.snb")), "saved");
            saved.view->m_objectTool->pasteObjects();
            check(arrived(saved) && read(fileIn("b.snb", "sounds/s.ogg")) == "sound",
                  "pasted into another notebook, with its file");
        }
        {
            Fixture unsaved(1);
            unsaved.doc->page(0)->size = QSizeF(90, 90);  // smaller than the object
            unsaved.view->m_objectTool->pasteObjects();
            check(arrived(unsaved), "into one without a folder, in its size");
            check(unsaved.doc->saveBundle(dir.filePath("c.snb"))
                      && read(fileIn("c.snb", "sounds/s.ogg")) == "sound", "the file comes when it is saved");
        }
        {
            Fixture incomplete(1);
            check(incomplete.doc->saveBundle(dir.filePath("d.snb")), "saved");
            for (auto& file : ObjectSelectController::s_objectClipboardFiles) {
                file.data.reset();  // as if it had been too large
            }
            incomplete.view->m_objectTool->pasteObjects();
            check(incomplete.doc->page(0)->objectCount() == 0, "not without its files");
        }
        ObjectSelectController::s_objectClipboard.clear();
        ObjectSelectController::s_objectClipboardFiles.clear();
        return true;
    }

    static bool testObjectModeSignals()
    {
        Fixture f;
        QVector<int> insertModes, actionModes;
        QObject::connect(f.view.get(), &DocumentViewport::objectInsertModeChanged,
                         [&](DocumentViewport::ObjectInsertMode m) { insertModes.append(int(m)); });
        QObject::connect(f.view.get(), &DocumentViewport::objectActionModeChanged,
                         [&](DocumentViewport::ObjectActionMode m) { actionModes.append(int(m)); });
        f.view->setObjectInsertMode(DocumentViewport::ObjectInsertMode::Link);
        f.view->setObjectActionMode(DocumentViewport::ObjectActionMode::Create);
        check(insertModes == QVector<int>{int(DocumentViewport::ObjectInsertMode::Link)}
                  && f.view->objectInsertMode() == DocumentViewport::ObjectInsertMode::Link,
              "insert mode signal carries Link");
        check(actionModes == QVector<int>{int(DocumentViewport::ObjectActionMode::Create)}
                  && f.view->objectActionMode() == DocumentViewport::ObjectActionMode::Create,
              "action mode signal carries Create");
        return true;
    }

    static bool testObjectDeferredPages()
    {
        Fixture f(3);
        InsertedObject* obj = addImage(f, QPointF(200, 150));
        QVector<int> modified;
        QObject::connect(f.view.get(), &DocumentViewport::pageModified,
                         [&](int page) { modified.append(page); });
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->selectObject(obj);
        f.view->m_objectTool->markThumbnailDirty(2);
        check(modified.isEmpty(), "held while selected");
        f.view->m_objectTool->deselectAllObjects();
        check(modified == QVector<int>{2}, "sent when the selection drops");
        return true;
    }

    static bool testObjectRelease()
    {
        Fixture f;
        InsertedObject* obj = addImage(f, QPointF(200, 150));
        ObjectSelectController& objects = *f.view->m_objectTool;
        f.view->selectObject(obj);
        objects.m_hoveredObject = obj;
        check(objects.releaseObject(obj) && !objects.hasSelectedObjects()
                  && objects.hoveredObject() == nullptr,
              "released from selection and hover");
        check(!objects.releaseObject(obj), "a second release changes nothing");
        return true;
    }

    static bool testObjectPageRedo()
    {
        Fixture f(3);
        addImage(f, QPointF(200, 150), 1);
        ObjectSelectController& objects = *f.view->m_objectTool;
        check(f.view->deletePagesWithUndo({1}), "a page is deleted");
        f.view->undo();
        InsertedObject* restored = f.doc->page(1)->objects.front().get();
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->selectObject(restored);
        objects.m_hoveredObject = restored;
        f.view->redo();
        check(f.doc->pageCount() == 2 && !objects.hasSelectedObjects()
                  && objects.hoveredObject() == nullptr,
              "deleting it again leaves no pointer to its objects");
        TestCanvas::of(f.view)->grab();
        return true;
    }

    static bool testLassoUnloadedTiles()
    {
        QTemporaryDir dir;
        const auto count = [](Document& doc, const QColor& colour = QColor()) {
            int strokes = 0;
            for (int x = 0; x < 5; ++x) {
                if (const Page* tile = doc.getTile(x, 0)) {
                    for (const VectorStroke& s : tile->layer(0)->strokes()) {
                        strokes += !colour.isValid() || s.color == colour ? 1 : 0;
                    }
                }
            }
            return strokes;
        };
        enum { Move, Recolour, Delete };
        for (const int what : {Move, Recolour, Delete}) {
            auto doc = Document::createNew(QStringLiteral("Lasso"), Document::Mode::Edgeless);
            for (const int x : {0, 3}) {
                VectorStroke stroke = line(QPointF(100, 100), QPointF(300, 120));
                stroke.id = QString::number(x + 1);
                doc->getOrCreateTile(x, 0)->activeLayer()->addStroke(stroke);
                doc->markTileDirty({x, 0});
            }
            check(doc->saveBundle(dir.filePath(QStringLiteral("%1.snb").arg(what))), "saved");
            TestCanvas viewWidget;
            DocumentViewport& view = viewWidget.viewport();
            TestCanvas::of(view).resize(800, 600);
            view.setDocument(doc.get());
            LassoController& lasso = *view.m_lassoTool;
            const QRectF around(50, 50, 4000, 200);
            lasso.m_lassoPath = QPolygonF({around.topLeft(), around.topRight(),
                                           around.bottomRight(), around.bottomLeft()});
            lasso.finalizeLassoSelection();
            check(lasso.selection().selectedStrokes.size() == 2, "both strokes are selected");
            doc->evictTile({3, 0});
            if (what == Move) {
                lasso.m_lassoSelection.offset = QPointF(40, 300);
                lasso.applySelectionTransform();
                check(count(*doc) == 2, "moving them leaves no copy behind");
            } else if (what == Recolour) {
                lasso.recolorSelection(QColor(255, 0, 0));
                check(count(*doc, QColor(255, 0, 0)) == 2, "both are recoloured");
            } else {
                lasso.deleteSelection();
                check(count(*doc) == 0, "both are deleted");
            }
            if (what != Recolour) {
                view.undo();
                check(count(*doc) == 2, "and undo brings both back");
            }
            view.setDocument(nullptr);
        }
        return true;
    }

    static bool testLassoUndoOrder()
    {
        enum { Delete, Move, Erase };
        for (const int what : {Delete, Move, Erase}) {
            Fixture f;
            const QStringList ids{QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")};
            for (const QString& id : ids) {
                VectorStroke stroke = line(QPointF(100, 100), QPointF(300, 120));
                stroke.id = id;
                f.layer()->addStroke(stroke);
            }
            const QPolygonF around({QPointF(50, 50), QPointF(400, 50), QPointF(400, 200), QPointF(50, 200)});
            if (what == Erase) {
                EraserController& eraser = *f.view->m_eraserTool;
                eraser.setMode(DocumentViewport::EraserMode::Lasso);
                eraser.m_lassoPageIndex = 0;
                eraser.m_lassoPath = around;
                eraser.finalizeLasso();
            } else {
                LassoController& lasso = *f.view->m_lassoTool;
                lasso.m_lassoSelection.sourcePageIndex = 0;
                lasso.m_lassoPath = around;
                lasso.finalizeLassoSelection();
                if (what == Delete) {
                    lasso.deleteSelection();
                } else {
                    lasso.m_lassoSelection.offset = QPointF(40, 40);
                    lasso.applySelectionTransform();
                }
            }
            f.view->undo();
            QStringList after;
            for (const VectorStroke& stroke : f.layer()->strokes()) {
                after << stroke.id;
            }
            check(after == ids, QStringLiteral("%1: %2").arg(what).arg(after.join(QLatin1Char(' '))));
        }
        return true;
    }

    // ----- Text boxes -----

    static TextBoxObject* addTextBox(Fixture& f, QPointF pos, int page = 0)
    {
        auto box = std::make_unique<TextBoxObject>();
        box->textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
        box->fontSize = TextBoxObject::DEFAULT_BASE_FONT_SIZE;
        box->text = QStringLiteral("hello");
        box->position = pos;
        box->reflowToWidth(160.0);
        TextBoxObject* raw = box.get();
        f.doc->page(page)->addObject(std::move(box));
        return raw;
    }

    static bool testTextBoxSuppressed()
    {
        Fixture f(2);
        TextBoxObject* box = addTextBox(f, QPointF(100, 100));
        TestCanvas::of(f.view)->show();
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->startInlineTextEdit(box, false);
        TextBoxController& boxes = *f.view->m_textBoxes;
        check(boxes.inlineEditActive(), "editing");
        check(boxes.editedObjectOnPage(f.doc.get(), 0) == box->id
                  && boxes.editedObjectOnPage(f.doc.get(), 1).isEmpty(),
              "edited on page 0 only");
        CanvasScene scene;
        ViewportPerfMonitor::FrameSampler sampler(f.view->m_perf, f.view->rect(), f.view->size(), 1.0);
        f.view->buildScene(scene, f.view->rect(), sampler);
        bool suppressed = false;
        for (const SceneContainer& sc : scene.containers) {
            if (sc.container.pageIndex == 0) {
                suppressed = (sc.suppressedTextObjectId == box->id);
            }
        }
        check(suppressed, "page 0 leaves the edited box to the editor");
        f.view->m_textBoxes->cancelInlineTextEdit();
        check(!boxes.inlineEditActive(), "cancelled");
        return true;
    }

    static bool testTextBoxDisconnect()
    {
        Fixture f;
        TextBoxObject* box = addTextBox(f, QPointF(100, 100));
        TestCanvas::of(f.view)->show();
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->startInlineTextEdit(box, false);
        TestWords& words = TestCanvas::of(f.view)->words();
        words.type(QStringLiteral("heard"));
        f.view->keepInlineTextEdit();
        check(box->text == QLatin1String("heard"), "the editor is connected");
        f.view->m_textBoxes->m_inlineEditSession.clear();  // nothing to commit on teardown
        f.view->m_textBoxes.reset();
        words.type(QStringLiteral("not any more"));
        words.done();
        check(box->text == QLatin1String("heard"), "but not after the controller has gone");
        f.view->m_textBoxes = std::make_unique<TextBoxController>(
            f.view->services(), f.view->objectHost(), *f.view->m_objectTool);
        return true;
    }

    static bool testTextBoxGoingAway()
    {
        Fixture f;
        TextBoxObject* box = addTextBox(f, QPointF(100, 100));
        TestCanvas::of(f.view)->show();
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->startInlineTextEdit(box, false);
        const int undoBefore = f.view->undoStack().size();
        box->text = QStringLiteral("changed, never committed");
        f.view->m_textBoxes->objectGoingAway(box->id);
        check(!f.view->m_textBoxes->inlineEditActive(), "the edit ended");
        check(f.view->undoStack().size() == undoBefore, "and pushed no undo entry");
        return true;
    }

    static bool testEmptiedTextBox()
    {
        Fixture f;
        TextBoxObject* one = addTextBox(f, QPointF(100, 100));
        TextBoxObject* two = addTextBox(f, QPointF(100, 300));
        const QString kept = two->id;
        TestCanvas::of(f.view)->show();
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->selectObject(one);
        f.view->selectObject(two, true);
        check(f.view->selectedObjects().size() == 2, "both are selected");
        f.view->startInlineTextEdit(one, false);
        TestCanvas::of(f.view)->words().type(QString());
        f.view->commitInlineTextEdit();
        check(f.doc->page(0)->objectCount() == 1 && f.doc->page(0)->objects.front()->id == kept, "the other one stays");
        f.view->undo();
        check(f.doc->page(0)->objectCount() == 2, "and undo brings back the first");
        return true;
    }

    // ----- Links -----

    static bool testLinksThatDoHarm()
    {
        Fixture f;
        QStringList warnings;
        QObject::connect(f.view.get(), &DocumentViewport::userWarning, [&](const QString& message) { warnings.append(message); });
        LinkObject* link = addLink(f, QPointF(100, 100));
        int asked = 0;
        for (const char* bad : {"file:///etc/passwd", "ms-settings:about", "C:\\a.exe", "javascript:x"}) {
            link->linkSlots[0].type = LinkSlot::Type::Url;
            link->linkSlots[0].url = QString::fromLatin1(bad);
            f.view->m_objectTool->deselectAllObjects();
            f.view->selectObject(link);
            f.view->activateLinkSlot(0);
            ++asked;
            check(warnings.size() == asked, QStringLiteral("not opened: ") + QLatin1String(bad));
        }
        return true;
    }

    static LinkObject* addLink(Fixture& f, QPointF pos, int page = 0)
    {
        auto link = std::make_unique<LinkObject>();
        link->position = pos;
        link->size = QSizeF(LinkObject::ICON_SIZE, LinkObject::ICON_SIZE);
        link->description = QStringLiteral("link on page %1").arg(page);
        LinkObject* raw = link.get();
        f.doc->page(page)->addObject(std::move(link));
        return raw;
    }

    static bool testLinkDarkMode()
    {
        Fixture f;
        check(f.view->m_links->m_isDarkMode == f.view->m_isDarkMode,
              "the controller starts with the viewport's theme");
        f.view->setDarkMode(!f.view->m_isDarkMode);
        check(f.view->m_links->m_isDarkMode == f.view->m_isDarkMode, "and follows it");
        return true;
    }

    static bool testLinkPairing()
    {
        Fixture f(2);
        LinkObject* origin = addLink(f, QPointF(100, 100), 0);
        LinkObject* target = addLink(f, QPointF(200, 200), 1);
        int slotSignals = 0;
        QObject::connect(f.view.get(), &DocumentViewport::linkSlotsChanged,
                         [&]() { ++slotSignals; });
        LinkController& links = *f.view->m_links;
        links.beginPositionLinkPairing(origin, 0);
        check(f.view->isPairingPositionLink()
                  && f.view->pairingOriginDescription() == origin->description,
              "pairing armed from the origin");
        links.completePositionLinkPairing(target, 0);
        check(!f.view->isPairingPositionLink(), "completing ends the pairing");
        check(origin->linkSlots[0].type == LinkSlot::Type::Position
                  && target->linkSlots[0].type == LinkSlot::Type::Position
                  && origin->linkSlots[0].targetObjectId == target->id
                  && target->linkSlots[0].targetObjectId == origin->id,
              "both slots point at each other");
        check(slotSignals >= 1, "linkSlotsChanged announced it");
        return true;
    }

    static bool testLinkGoingAway()
    {
        Fixture f;
        LinkObject* origin = addLink(f, QPointF(100, 100));
        f.view->m_links->beginPositionLinkPairing(origin, 0);
        check(f.view->isPairingPositionLink(), "pairing armed");
        f.view->m_links->objectGoingAway(QStringLiteral("some-other-object"));
        check(f.view->isPairingPositionLink(), "another object going away changes nothing");
        f.view->m_links->objectGoingAway(origin->id);
        check(!f.view->isPairingPositionLink(), "the origin going away drops it");
        return true;
    }

    static bool testLinkWarning()
    {
        Fixture f;
        LinkObject stray;  // not in the document: nowhere to come back to
        QStringList warnings;
        QObject::connect(f.view.get(), &DocumentViewport::userWarning,
                         [&](const QString& message) { warnings.append(message); });
        f.view->m_links->beginPositionLinkPairing(&stray, 0);
        check(warnings.size() == 1 && !f.view->isPairingPositionLink(),
              "the refusal is reported and nothing is armed");
        return true;
    }

    // ----- Highlighter -----

    /// A selection valid enough for the signals (no text boxes behind it).
    static void fakeTextSelection(HighlighterController& h, const QString& text = QStringLiteral("abc"))
    {
        h.m_textSelection.pageIndex = 0;
        h.m_textSelection.startBoxIndex = 0;
        h.m_textSelection.endBoxIndex = 0;
        h.m_textSelection.selectedText = text;
    }

    static bool testHighlighterMapped()
    {
        Fixture f;
        const ToolType tools[] = {ToolType::Pen, ToolType::Marker, ToolType::Eraser, ToolType::Highlighter,
                                  ToolType::Lasso, ToolType::ObjectSelect, ToolType::Pan};
        QSet<ToolController*> seen;
        for (ToolType t : tools) {
            ToolController* c = f.view->controllerFor(t);
            check(c != nullptr, "every tool maps to a controller");
            seen.insert(c);
        }
        check(seen.size() == 6, "six controllers (pen and marker share one)");
        check(f.view->controllerFor(ToolType::Highlighter) == f.view->m_highlighter.get(),
              "the Highlighter's is HighlighterController");
        return true;
    }

    static bool testHighlighterSettings()
    {
        Fixture f;
        QVector<int> modes, styles;
        QVector<bool> releases;
        QObject::connect(f.view.get(), &DocumentViewport::highlighterModeChanged,
                         [&](DocumentViewport::HighlighterMode m) { modes.append(int(m)); });
        QObject::connect(f.view.get(), &DocumentViewport::autoHighlightStyleChanged,
                         [&](DocumentViewport::HighlightStyle st) { styles.append(int(st)); });
        QObject::connect(f.view.get(), &DocumentViewport::highlightOnReleaseChanged,
                         [&](bool on) { releases.append(on); });
        f.view->setHighlighterMode(DocumentViewport::HighlighterMode::Ocr);
        f.view->setAutoHighlightStyle(DocumentViewport::HighlightStyle::Underline);
        f.view->setHighlightOnRelease(false);
        f.view->setHighlighterColor(QColor(1, 2, 3, 128));
        check(modes == QVector<int>{int(DocumentViewport::HighlighterMode::Ocr)}
                  && f.view->highlighterMode() == DocumentViewport::HighlighterMode::Ocr,
              "mode signal carries Ocr");
        check(styles == QVector<int>{int(DocumentViewport::HighlightStyle::Underline)}
                  && f.view->autoHighlightStyle() == DocumentViewport::HighlightStyle::Underline,
              "style signal carries Underline");
        check(releases == QVector<bool>{false} && !f.view->highlightOnRelease(),
              "highlight-on-release signal carries false");
        check(f.view->highlighterColor() == QColor(1, 2, 3, 128), "colour round-trips");
        return true;
    }

    static bool testHighlighterSelectionSignals()
    {
        Fixture f;
        QVector<bool> changes;
        QObject::connect(f.view.get(), &DocumentViewport::textSelectionChanged,
                         [&](bool has) { changes.append(has); });
        f.view->setCurrentTool(ToolType::Highlighter);
        HighlighterController& h = *f.view->m_highlighter;
        fakeTextSelection(h);
        check(f.view->hasTextSelection(), "a selection exists");
        check(f.view->handleEscapeKey() && !f.view->hasTextSelection()
                  && changes == QVector<bool>{false},
              "escape drops it and announces false");
        fakeTextSelection(h);
        f.view->setCurrentTool(ToolType::Pen);
        check(!f.view->hasTextSelection() && changes == (QVector<bool>{false, false}),
              "leaving the tool drops it and announces false");
        return true;
    }

    static bool testHighlighterTextSelected()
    {
        Fixture f;
        QStringList texts;
        QVector<bool> changes;
        QObject::connect(f.view.get(), &DocumentViewport::textSelected,
                         [&](const QString& t) { texts.append(t); });
        QObject::connect(f.view.get(), &DocumentViewport::textSelectionChanged,
                         [&](bool has) { changes.append(has); });
        HighlighterController& h = *f.view->m_highlighter;
        fakeTextSelection(h, QStringLiteral("hello world"));
        h.finalizeTextSelection();
        check(texts == QStringList{QStringLiteral("hello world")}, "textSelected carries the text");
        check(changes == QVector<bool>{true}, "textSelectionChanged announces true");
        return true;
    }

    // ----- Tool policy in the viewport (Task 6.5) -----

    static bool testToolRouting()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::ObjectSelect);
        check(f.view->toolTakesAlternateButton(Qt::RightButton)
                  && f.view->toolTracksAlternateDrag(Qt::RightButton),
              "ObjectSelect takes the right button");
        f.view->m_objectTool->m_objectGestureButton = Qt::RightButton;
        check(f.view->toolOwnsMouseGesture(), "and owns the mouse while its gesture holds it");
        f.view->m_objectTool->m_objectGestureButton = Qt::NoButton;
        f.view->setCurrentTool(ToolType::Pen);
        check(!f.view->toolTakesAlternateButton(Qt::RightButton)
                  && !f.view->toolTracksAlternateDrag(Qt::RightButton)
                  && !f.view->toolOwnsMouseGesture(),
              "the Pen does not");

        // A context menu under the Highlighter with a copyable selection is
        // the Highlighter's; under the Pen nothing claims it
        f.view->setCurrentTool(ToolType::Highlighter);
        check(!f.view->m_highlighter->contextMenu(QPoint(10, 10), QPoint(10, 10)),
              "no selection, no annotation: the Highlighter leaves the menu alone");
        f.view->setCurrentTool(ToolType::Pen);
        check(!f.view->controllerFor(ToolType::Pen)->contextMenu(QPoint(10, 10), QPoint(10, 10)),
              "the Pen leaves the menu alone");

        // Hover reaches the tool: the Highlighter in PDF mode refuses a page
        // with no PDF behind it
        f.view->setCurrentTool(ToolType::Highlighter);
        TestCanvas::of(f.view)->setCursor(Qt::ArrowCursor);
        f.view->onMouseHover(f.view->pageToViewport(0, QPointF(200, 200)));
        check(TestCanvas::of(f.view)->cursor().shape() == Qt::ForbiddenCursor,
              "hovering a plain page under the Highlighter shows it cannot select");
        return true;
    }

    static bool testStraightLineFromEraser()
    {
        Fixture f;
        QVector<int> tools;
        QObject::connect(f.view.get(), &DocumentViewport::toolChanged,
                         [&](ToolType t) { tools.append(int(t)); });
        f.view->setCurrentTool(ToolType::Eraser);
        f.view->setEraserMode(DocumentViewport::EraserMode::Lasso);
        f.view->handlePointerEvent(f.event(PointerEvent::Press, QPointF(100, 100)));
        check(f.view->m_eraserTool->isDrawingLasso(), "an eraser lasso is in progress");
        f.view->setStraightLineMode(true);
        check(f.view->currentTool() == ToolType::Pen && f.view->straightLineMode(),
              "switched to the Pen with straight lines on");
        check(!f.view->m_eraserTool->isDrawingLasso(), "the eraser let go of its lasso");
        check(tools.size() == 2 && tools.last() == int(ToolType::Pen), "toolChanged(Pen) once");
        f.view->handlePointerEvent(f.event(PointerEvent::Release, QPointF(100, 100)));
        return true;
    }

    static bool testLeaveHighlighterCommitsAdjust()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Highlighter);
        HighlighterController& h = *f.view->m_highlighter;
        h.m_adjustSession.active = true;  // no target: the commit just ends it
        f.view->setCurrentTool(ToolType::Pen);
        check(!h.adjustActive(), "leaving the Highlighter ended the Adjust session");
        return true;
    }
};
