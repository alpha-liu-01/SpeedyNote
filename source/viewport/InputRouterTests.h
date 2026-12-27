#pragma once

// ============================================================================
// InputRouterTests - event-level tests for InputRouter (R1 Phase 2)
// ============================================================================
// Run with: speedynote --test-input-router (debug-output builds)
//
// The viewport suite drives tools through handlePointerEvent(). These tests
// cover what sits in front of that seam: real Qt events through the router,
// for the routing the viewport suite never sees (wheel, keys, middle button,
// synthesised mouse, touch filtering, native pinch, the eraser latch).
// ============================================================================

#include "CanvasWidget.h"
#include "InputRouter.h"
#include "InputSystem.h"
#include "../app/Settings.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "tools/PenController.h"

#include <QApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QScreen>
#include <QTabletEvent>
#include <QTest>
#include <QTouchEvent>
#include <QWheelEvent>

#include <cmath>
#include <functional>
#include <memory>

class InputRouterTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<bool()> fn; };
        const Test tests[] = {
            {"plain wheel scrolls immediately", testPlainWheel},
            {"ctrl+wheel zooms, ctrl release ends it", testCtrlWheelZoom},
            {"shift+wheel pans sideways, shift release ends it", testShiftWheelPan},
            {"backtick+wheel pans, release and focus loss end it", testBacktickWheelPan},
            {"middle button pans regardless of tool", testMiddleButtonPan},
            {"synthesised mouse never reaches the tool", testSynthesizedMouseRejected},
            {"mouse is ignored while the stylus is down", testStylusOwnsSequence},
            {"the click Windows makes of a pen tap is no dot", testClickOfPenTap},
            {"hardware eraser latch and effective tool", testEraserLatch},
            {"stylus hover tracks the eraser cursor only", testTabletHover},
            {"the cursor is hidden while the pen is down", testPenCursor},
            {"no gestures while the pen is near, if the user wants that", testPenNearby},
            {"touch: touchpad, cooldown, child latch", testTouchFiltering},
            {"native pinch: delta and ratio forms", testNativePinch},
            {"a flicked page coasts to a stop", testFlick},
            {"whatever comes while it coasts gets the view", testFlickInterrupted},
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

    static bool near(qreal a, qreal b, qreal tolerance = 1e-6)
    {
        return std::abs(a - b) <= tolerance * qMax<qreal>(1.0, qMax(std::abs(a), std::abs(b)));
    }
    static QString str(QPointF p) { return QStringLiteral("(%1, %2)").arg(p.x()).arg(p.y()); }

    /// A shown 800x600 viewport on a five-page paged document at zoom 1, pan 0.
    struct Fixture {
        std::unique_ptr<Document> doc;
        CanvasWidget::Owned view;

        Fixture()
        {
            doc = Document::createNew(QStringLiteral("RouterTest"));
            while (doc->pageCount() < 5) {
                doc->addPage();
            }
            view = CanvasWidget::createOwned();
            CanvasWidget::of(view)->resize(800, 600);
            view->setDocument(doc.get());
            CanvasWidget::of(view)->show();
            view->setZoomLevel(1.0);
            view->setPanOffset(QPointF(0, 0));
        }
        ~Fixture()
        {
            // The viewport refers to the document; let it go first.
            view.reset();
            doc.reset();
        }

        InputRouter& router() { return view->m_input; }
        QPointF pageCentre(int page = 0) const
        {
            return view->documentToViewport(view->pageRect(page).center());
        }
    };

    static void wheel(DocumentViewport& view, QPoint angleDelta,
                      Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                      QPoint pixelDelta = QPoint())
    {
        const QPointF pos(400, 300);
        QWheelEvent ev(pos, CanvasWidget::of(view).mapToGlobal(pos.toPoint()), pixelDelta, angleDelta,
                       Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
        QApplication::sendEvent(CanvasWidget::of(&view), &ev);
    }

    static bool key(DocumentViewport& view, QEvent::Type type, int keyCode,
                    Qt::KeyboardModifiers modifiers = Qt::NoModifier, bool autoRepeat = false)
    {
        QKeyEvent ev(type, keyCode, modifiers, QString(), autoRepeat);
        return type == QEvent::KeyPress ? view.m_input.keyPress(&ev)
                                        : view.m_input.keyRelease(&ev);
    }

    static void mouse(DocumentViewport& view, QEvent::Type type, QPointF pos,
                      Qt::MouseButton button, Qt::MouseButtons buttons)
    {
        QMouseEvent ev(type, pos, CanvasWidget::of(view).mapToGlobal(pos.toPoint()), button, buttons,
                       Qt::NoModifier);
        QApplication::sendEvent(CanvasWidget::of(&view), &ev);
    }

    // ----- Wheel -----

    static bool testPlainWheel()
    {
        Fixture f;
        const QPointF before = f.view->panOffset();
        wheel(*f.view, QPoint(0, -120));  // one notch down
        const qreal step = DocumentViewport::wheelScrollSpeed();
        check(!f.view->isGestureActive(), "a plain wheel must scroll immediately, not defer");
        check(near(f.view->panOffset().y(), before.y() + step),
              QStringLiteral("one notch scrolls %1 units: %2 -> %3")
                  .arg(step).arg(before.y()).arg(f.view->panOffset().y()));

        // Touchpad pixel deltas are viewport pixels, so they scale with zoom.
        f.view->setZoomLevel(2.0);
        const QPointF p2 = f.view->panOffset();
        wheel(*f.view, QPoint(), Qt::NoModifier, QPoint(0, -30));
        check(near(f.view->panOffset().y(), p2.y() + 15.0),
              QStringLiteral("30 px at zoom 2 is 15 units: %1 -> %2")
                  .arg(p2.y()).arg(f.view->panOffset().y()));

        // No document: the router leaves the event for the parent.
        CanvasWidget emptyWidget;
        DocumentViewport& empty = emptyWidget.viewport();
        const QPointF pos(10, 10);
        QWheelEvent ev(pos, pos, QPoint(), QPoint(0, -120), Qt::NoButton,
                       Qt::NoModifier, Qt::NoScrollPhase, false);
        ev.accept();
        empty.m_input.wheel(&ev);
        check(!ev.isAccepted(), "a wheel without a document must be ignored");
        return true;
    }

    static bool testCtrlWheelZoom()
    {
        Fixture f;
        wheel(*f.view, QPoint(0, 120), Qt::ControlModifier);
        check(f.view->isZoomGestureActive(), "ctrl+wheel must start a deferred zoom");
        check(near(f.view->zoomLevel(), 1.0), "the zoom is deferred until the gesture ends");

        check(!key(*f.view, QEvent::KeyRelease, Qt::Key_Shift),
              "shift release must not end a zoom gesture");
        check(f.view->isZoomGestureActive(), "the zoom gesture survives a shift release");

        check(key(*f.view, QEvent::KeyRelease, Qt::Key_Control), "ctrl release is consumed");
        check(!f.view->isGestureActive(), "ctrl release ends the zoom gesture");
        check(near(f.view->zoomLevel(), 1.1),
              QStringLiteral("one notch zooms 10%: %1").arg(f.view->zoomLevel()));
        return true;
    }

    static bool testShiftWheelPan()
    {
        Fixture f;
        wheel(*f.view, QPoint(0, -120), Qt::ShiftModifier);
        check(f.view->isPanGestureActive(), "shift+wheel must start a deferred pan");
        // The axes are swapped: a vertical notch becomes horizontal travel.
        const qreal step = DocumentViewport::wheelScrollSpeed();
        check(near(f.view->m_gesture.view.targetPan.x() - f.view->m_gesture.view.startPan.x(), step)
                  && near(f.view->m_gesture.view.targetPan.y(), f.view->m_gesture.view.startPan.y()),
              QStringLiteral("vertical notch must pan horizontally, target %1")
                  .arg(str(f.view->m_gesture.view.targetPan)));
        check(key(*f.view, QEvent::KeyRelease, Qt::Key_Shift), "shift release is consumed");
        check(!f.view->isGestureActive(), "shift release ends the pan gesture");
        return true;
    }

    static bool testBacktickWheelPan()
    {
        Fixture f;
        check(key(*f.view, QEvent::KeyPress, Qt::Key_QuoteLeft), "backtick press is consumed");
        check(key(*f.view, QEvent::KeyPress, Qt::Key_QuoteLeft, Qt::NoModifier, true),
              "auto-repeat backtick is consumed too");
        check(!key(*f.view, QEvent::KeyPress, Qt::Key_A), "other keys pass through");

        const QPointF before = f.view->panOffset();
        wheel(*f.view, QPoint(0, -120));
        check(f.view->isPanGestureActive(), "backtick+wheel must start a deferred pan");

        // Auto-repeat releases must not end it; the real release does.
        check(key(*f.view, QEvent::KeyRelease, Qt::Key_QuoteLeft, Qt::NoModifier, true) == false,
              "an auto-repeat release is not the real release");
        check(f.view->isPanGestureActive(), "the pan survives auto-repeat releases");
        check(key(*f.view, QEvent::KeyRelease, Qt::Key_QuoteLeft), "backtick release is consumed");
        check(!f.view->isGestureActive(), "backtick release ends the pan");
        check(near(f.view->panOffset().y(), before.y() + DocumentViewport::wheelScrollSpeed()),
              QStringLiteral("the pan applied one notch vertically: %1 -> %2")
                  .arg(before.y()).arg(f.view->panOffset().y()));

        // After the release the wheel scrolls immediately again.
        wheel(*f.view, QPoint(0, -120));
        check(!f.view->isGestureActive(), "without backtick the wheel scrolls immediately");

        // Focus loss: the key release can no longer arrive.
        key(*f.view, QEvent::KeyPress, Qt::Key_QuoteLeft);
        wheel(*f.view, QPoint(0, -120));
        check(f.view->isPanGestureActive(), "backtick pan started again");
        QFocusEvent focusOut(QEvent::FocusOut);
        f.view->hostEvent(&focusOut);
        check(!f.view->isGestureActive(), "focus loss ends the pan");
        check(!f.router().m_backtickHeld, "focus loss forgets the held backtick");
        return true;
    }

    // ----- Mouse -----

    static bool testMiddleButtonPan()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        const QPointF start(400, 300);
        const QPointF before = f.view->panOffset();
        mouse(*f.view, QEvent::MouseButtonPress, start, Qt::MiddleButton, Qt::MiddleButton);
        check(f.view->isPanGestureActive(), "middle press starts a pan");
        check(!f.router().pointerActive(), "middle press does not start a tool sequence");
        mouse(*f.view, QEvent::MouseMove, start + QPointF(0, -50), Qt::NoButton, Qt::MiddleButton);
        mouse(*f.view, QEvent::MouseButtonRelease, start + QPointF(0, -50),
              Qt::MiddleButton, Qt::NoButton);
        check(!f.view->isGestureActive(), "middle release ends the pan");
        check(near(f.view->panOffset().y(), before.y() + 50.0),
              QStringLiteral("dragging up 50 px pans down 50 units: %1 -> %2")
                  .arg(before.y()).arg(f.view->panOffset().y()));
        check(!f.view->m_penTool->m_isDrawing, "the pen never drew");
        return true;
    }

    static bool testSynthesizedMouseRejected()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        const QPointF pos = f.pageCentre();
        const QPointF global = CanvasWidget::of(f.view)->mapToGlobal(pos.toPoint());
        for (Qt::MouseEventSource source : {Qt::MouseEventSynthesizedBySystem,
                                            Qt::MouseEventSynthesizedByQt}) {
            QMouseEvent press(QEvent::MouseButtonPress, pos, pos, global, Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier, source);
            press.accept();
            f.router().mousePress(&press);
            check(!press.isAccepted(), "a synthesised press must be left unhandled");
            check(!f.router().pointerActive() && !f.view->m_penTool->m_isDrawing,
                  "a synthesised press must not start a stroke");

            QMouseEvent move(QEvent::MouseMove, pos, pos, global, Qt::NoButton,
                             Qt::LeftButton, Qt::NoModifier, source);
            move.accept();
            f.router().mouseMove(&move);
            check(!move.isAccepted(), "a synthesised move must be left unhandled");
        }
        // A real press on the same spot does draw.
        mouse(*f.view, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
        check(f.router().pointerActive() && f.router().activeSource() == PointerEvent::Mouse,
              "a real press starts a mouse sequence");
        mouse(*f.view, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
        check(!f.router().pointerActive(), "the release ends it");
#endif
        return true;
    }

    static bool testStylusOwnsSequence()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        PointerEvent pen;
        pen.type = PointerEvent::Press;
        pen.source = PointerEvent::Stylus;
        pen.viewportPos = f.pageCentre();
        pen.pageHit = f.view->viewportToPage(pen.viewportPos);
        pen.buttons = Qt::LeftButton;
        f.view->handlePointerEvent(pen);
        check(f.router().pointerActive() && f.router().activeSource() == PointerEvent::Stylus,
              "the stylus press starts a stylus sequence");

        // The mouse events a platform derives from the pen must not restart it.
        mouse(*f.view, QEvent::MouseButtonPress, pen.viewportPos + QPointF(30, 0),
              Qt::LeftButton, Qt::LeftButton);
        check(f.router().activeSource() == PointerEvent::Stylus,
              "a mouse press during a stylus stroke is swallowed");
        mouse(*f.view, QEvent::MouseButtonRelease, pen.viewportPos, Qt::LeftButton, Qt::NoButton);
        check(f.router().pointerActive(), "a mouse release does not end the stylus stroke");

        pen.type = PointerEvent::Release;
        pen.buttons = Qt::NoButton;
        f.view->handlePointerEvent(pen);
        check(!f.router().pointerActive()
                  && f.router().activeSource() == PointerEvent::Unknown,
              "the stylus release ends the sequence");
        return true;
    }

    static bool testClickOfPenTap()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        const QPointF at = f.pageCentre();
        const auto strokes = [&]() { return f.doc->page(0)->activeLayer()->strokeCount(); };
        const auto click = [&](const QPointF& pos) {
            mouse(*f.view, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
            mouse(*f.view, QEvent::MouseMove, pos + QPointF(1, 0), Qt::NoButton, Qt::LeftButton);
            mouse(*f.view, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
        };
        const auto write = [&]() {
            tablet(*f.view, QEvent::TabletPress, at);
            tablet(*f.view, QEvent::TabletMove, at + QPointF(30, 5));
            tablet(*f.view, QEvent::TabletRelease, at + QPointF(30, 5));
        };
        write();
        check(strokes() == 1, "a short stroke");
        click(at + QPointF(1, 1));
        check(strokes() == 1 && !f.router().pointerActive(), "a click where it began: no dot");
        click(at + QPointF(30, 6));
        check(strokes() == 1, "a click where it ended: no dot");
        click(at + QPointF(0, 60));
        check(strokes() == 2, "a click elsewhere draws");
        write();
        QTest::qWait(800);
        click(at);
        check(strokes() == 4, QStringLiteral("a click later draws (%1)").arg(strokes()));
#endif
        return true;
    }

    // ----- Eraser -----

    static bool testEraserLatch()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        InputRouter& r = f.router();
        check(r.effectiveTool() == ToolType::Pen, "no sequence: the selected tool");

        PointerEvent pe;
        pe.type = PointerEvent::Press;
        pe.source = PointerEvent::Stylus;
        pe.viewportPos = f.pageCentre();
        pe.pageHit = f.view->viewportToPage(pe.viewportPos);
        pe.isEraser = true;
        f.view->handlePointerEvent(pe);
        check(r.effectiveTool() == ToolType::Eraser, "the eraser end erases with the pen selected");
        check(!f.view->m_penTool->m_isDrawing, "the eraser end must not start a stroke");
        pe.type = PointerEvent::Release;
        f.view->handlePointerEvent(pe);
        check(!r.hardwareEraserActive() && r.effectiveTool() == ToolType::Pen,
              "the release clears the latch");

        // Drivers that report the eraser only from the first move on.
        pe.type = PointerEvent::Press;
        pe.isEraser = false;
        f.view->handlePointerEvent(pe);
        check(r.effectiveTool() == ToolType::Pen, "a tip press draws");
        pe.type = PointerEvent::Move;
        pe.isEraser = true;
        pe.viewportPos += QPointF(5, 5);
        pe.pageHit = f.view->viewportToPage(pe.viewportPos);
        f.view->handlePointerEvent(pe);
        check(r.effectiveTool() == ToolType::Eraser, "an eraser move latches the eraser");
        pe.isEraser = false;
        pe.viewportPos += QPointF(5, 5);
        pe.pageHit = f.view->viewportToPage(pe.viewportPos);
        f.view->handlePointerEvent(pe);
        check(r.effectiveTool() == ToolType::Eraser, "the latch holds for the rest of the stroke");
        pe.type = PointerEvent::Release;
        f.view->handlePointerEvent(pe);
        check(r.effectiveTool() == ToolType::Pen, "and ends with it");
        return true;
    }

    static bool testTabletHover()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        Fixture f;
        const QPointingDevice* pen = QPointingDevice::primaryPointingDevice();
        auto hover = [&](QPointF pos) {
            QTabletEvent ev(QEvent::TabletMove, pen, pos, CanvasWidget::of(f.view)->mapToGlobal(pos.toPoint()),
                            0.0, 0, 0, 0.0, 0.0, 0, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
            QApplication::sendEvent(CanvasWidget::of(f.view.get()), &ev);
        };

        f.view->setCurrentTool(ToolType::Pen);
        f.router().setLastPointerPos(QPointF(1, 1));
        hover(QPointF(200, 200));
        check(f.router().lastPointerPos() == QPointF(1, 1),
              "pen hover does not move the eraser cursor");
        check(!f.router().pointerActive(), "hover starts no sequence");

        f.view->setCurrentTool(ToolType::Eraser);
        hover(QPointF(210, 220));
        check(f.router().lastPointerPos() == QPointF(210, 220),
              QStringLiteral("eraser hover tracks the cursor: %1")
                  .arg(str(f.router().lastPointerPos())));
        check(!f.router().pointerActive(), "hover starts no sequence");

        // Android says itself that the pen is turned around.
        f.view->setCurrentTool(ToolType::Pen);
        InputSystem::Answers answers;
        answers.penIsEraser = true;
        InputSystem::answerWith(&answers);
        hover(QPointF(230, 240));
        InputSystem::answerWith(nullptr);
        check(f.router().lastPointerPos() == QPointF(230, 240), "the eraser end shows its cursor with the pen tool");
#endif
        return true;
    }

    static bool testPenNearby()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        Fixture f;
        f.view->setTouchGestureMode(TouchGestureMode::Full);
        InputSystem::Answers answers;
        answers.nowNs = InputSystem::nowNs() + 1000000000;  // whatever the window waits for is over
        InputSystem::answerWith(&answers);
        const auto pen = [](QEvent::Type type) {
            QEvent event(type);
            QApplication::sendEvent(qApp, &event);
        };
        // A finger drags the page up by 100 px. How far does it go?
        const auto drag = [&] {
            const qreal before = f.view->panOffset().y();
            for (int i = 0; i <= 11; ++i) {
                TouchFrame frame;
                frame.kind = i == 0 ? TouchFrame::Begin : i == 11 ? TouchFrame::End : TouchFrame::Update;
                answers.nowNs += i == 11 ? 1000000000 : 100000000;  // it waits, or the page coasts on
                frame.stamp = answers.nowNs / 1000000;
                frame.points.append({1, i == 0    ? TouchFrame::Pressed
                                        : i == 11 ? TouchFrame::Released
                                                  : TouchFrame::Updated,
                                     QPointF(400, 400 - 10 * qMin(i, 10)), 1.0});
                f.router().touch(frame);
            }
            return f.view->panOffset().y() - before;
        };

        const bool was = Settings::get(Option::palmRejection);
        Settings::set(Option::palmRejection, false);
        pen(QEvent::TabletEnterProximity);
        const qreal free = drag();
        check(near(free, 100, 1e-3), QStringLiteral("without the setting the pen changes nothing: %1").arg(free));
        Settings::set(Option::palmRejection, true);
        check(near(drag(), 0), "with it the page stays");
        pen(QEvent::TabletLeaveProximity);
        answers.nowNs += qint64(Settings::get(Option::palmRejectionDelayMs) / 2) * 1000000;
        check(near(drag(), 0), "also shortly after the pen has gone");
        answers.nowNs += qint64(Settings::get(Option::palmRejectionDelayMs)) * 1000000;
        check(near(drag(), 100, 1e-3), "and then it moves again");
        Settings::set(Option::palmRejection, was);
        InputSystem::answerWith(nullptr);
#endif
        return true;
    }

    static bool testPenCursor()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        auto hidden = [] {
            const QCursor* c = QGuiApplication::overrideCursor();
            return c && c->shape() == Qt::BlankCursor;
        };
        auto hover = [](DocumentViewport& view, QPointF pos) {
            QTabletEvent ev(QEvent::TabletMove, QPointingDevice::primaryPointingDevice(), pos,
                            CanvasWidget::of(view).mapToGlobal(pos.toPoint()), 0.0, 0, 0, 0.0, 0.0, 0,
                            Qt::NoModifier, Qt::NoButton, Qt::NoButton);
            QApplication::sendEvent(CanvasWidget::of(&view), &ev);
        };
        check(!QGuiApplication::overrideCursor(), "no override to begin with");
        {
            Fixture f;
            f.view->setCurrentTool(ToolType::Pen);
            const QPointF at = f.pageCentre();

            f.router().m_hidesPenCursor = false;
            tablet(*f.view, QEvent::TabletPress, at);
            check(!hidden(), "elsewhere than on Wayland the cursor is left alone");
            tablet(*f.view, QEvent::TabletRelease, at);

            f.router().m_hidesPenCursor = true;
            hover(*f.view, at);
            check(!hidden(), "a hovering pen keeps its cursor");
            tablet(*f.view, QEvent::TabletPress, at);
            check(hidden(), "the press hides it");
            tablet(*f.view, QEvent::TabletMove, at + QPointF(20, 5));
            check(hidden(), "it stays hidden during the stroke");
            tablet(*f.view, QEvent::TabletRelease, at + QPointF(20, 5));
            check(!QGuiApplication::overrideCursor(), "the release brings it back");

            // Every way a release can get lost
            tablet(*f.view, QEvent::TabletPress, at);
            tablet(*f.view, QEvent::TabletPress, at);
            hover(*f.view, at);
            check(!QGuiApplication::overrideCursor(), "a hover after a lost release brings it back");
            tablet(*f.view, QEvent::TabletPress, at);
            f.router().focusLost();
            check(!QGuiApplication::overrideCursor(), "so does losing the focus");
            tablet(*f.view, QEvent::TabletPress, at);
            f.router().viewportHidden();
            check(!QGuiApplication::overrideCursor(), "so does a tab switch");
            tablet(*f.view, QEvent::TabletPress, at);
            check(hidden(), "hidden once more");
        }
        check(!QGuiApplication::overrideCursor(), "and so does closing the document");
#endif
        return true;
    }

    // ----- Touch and native gestures -----

    static bool testTouchFiltering()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        Fixture f;
        InputRouter& r = f.router();
        QPointingDevice screen(QStringLiteral("router-test touchscreen"), 9001,
                               QInputDevice::DeviceType::TouchScreen,
                               QPointingDevice::PointerType::Finger,
                               QInputDevice::Capability::Position, 10, 0);
        QPointingDevice pad(QStringLiteral("router-test touchpad"), 9002,
                            QInputDevice::DeviceType::TouchPad,
                            QPointingDevice::PointerType::Finger,
                            QInputDevice::Capability::Position, 10, 0);
        auto touch = [&](QEvent::Type type, const QPointingDevice* dev, QPointF pos) {
            QEventPoint::State state = type == QEvent::TouchBegin ? QEventPoint::Pressed
                                     : type == QEvent::TouchEnd   ? QEventPoint::Released
                                                                  : QEventPoint::Updated;
            QEventPoint point(1, state, pos, CanvasWidget::of(f.view)->mapToGlobal(pos.toPoint()));
            QTouchEvent ev(type, dev, Qt::NoModifier, {point});
            return r.gestureEvent(&ev);
        };

        // Touchpads go to the OS gesture path (wheel and native pinch).
        check(!touch(QEvent::TouchBegin, &pad, QPointF(400, 300)),
              "touchpad touch must be left to Qt");

        // Cooldown: swallowed outright.
        r.startTouchCooldown();
        check(touch(QEvent::TouchBegin, &screen, QPointF(400, 300)),
              "touch during the cooldown is consumed");
        r.m_touchCooldownActive = false;  // the 300 ms have passed

        // A sequence that begins on a child stays with the child to its end.
        // Delivered through the window-system path (QTest): QEventPoint's
        // local position is only filled in there, not by sendEvent().
        QWidget child(CanvasWidget::of(f.view));
        child.setGeometry(20, 20, 60, 40);
        child.show();
        // Registered with the window system; the caller deletes it (Qt docs).
        std::unique_ptr<QPointingDevice> fingerDevice(QTest::createTouchDevice());
        QPointingDevice* finger = fingerDevice.get();
        auto deliver = [&](QEvent::Type type, QPointF pos) {
            const QPoint p = pos.toPoint();
            if (type == QEvent::TouchBegin) {
                QTest::touchEvent(CanvasWidget::of(f.view), finger).press(0, p, CanvasWidget::of(f.view));
            } else if (type == QEvent::TouchEnd) {
                QTest::touchEvent(CanvasWidget::of(f.view), finger).release(0, p, CanvasWidget::of(f.view));
            } else {
                QTest::touchEvent(CanvasWidget::of(f.view), finger).move(0, p, CanvasWidget::of(f.view));
            }
        };
        deliver(QEvent::TouchBegin, QPointF(40, 40));
        check(r.m_touchSequenceOnChild, "a touch beginning on a child latches to the child");
        // Left unaccepted, so Qt synthesises mouse for the child and delivers
        // the rest of the sequence nowhere here. Should any of it arrive, it
        // stays with the child, off the child or not:
        check(!touch(QEvent::TouchUpdate, &screen, QPointF(400, 300))
                  && r.m_touchSequenceOnChild,
              "updates of a child sequence stay with the child");
        check(!touch(QEvent::TouchEnd, &screen, QPointF(400, 300))
                  && !r.m_touchSequenceOnChild,
              "the end of a child sequence clears the latch");
        deliver(QEvent::TouchEnd, QPointF(40, 40));

        // The next sequence is routed afresh.
        r.m_touchSequenceOnChild = true;  // as if the end had been lost
        deliver(QEvent::TouchBegin, QPointF(400, 300));
        check(!r.m_touchSequenceOnChild, "a touch on the canvas does not latch");
        deliver(QEvent::TouchEnd, QPointF(400, 300));

        // Hidden mid-sequence: the end never arrives.
        deliver(QEvent::TouchBegin, QPointF(40, 40));
        check(r.m_touchSequenceOnChild, "latched again");
        CanvasWidget::of(f.view)->hide();
        check(!r.m_touchSequenceOnChild, "hiding the viewport clears the latch");
#endif
        return true;
    }

    static bool testNativePinch()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
        Fixture f;
        const QPointingDevice* dev = QPointingDevice::primaryPointingDevice();
        auto gesture = [&](Qt::NativeGestureType type, qreal value) {
            const QPointF pos(400, 300);
            QNativeGestureEvent ev(type, dev, 2, pos, pos, CanvasWidget::of(f.view)->mapToGlobal(pos.toPoint()),
                                   value, QPointF());
            return f.router().gestureEvent(&ev);
        };

        // Cocoa reports a delta (0.1 = +10%).
        check(gesture(Qt::ZoomNativeGesture, 0.1), "pinch is consumed");
        check(f.view->isZoomGestureActive(), "pinch starts a deferred zoom");
        check(gesture(Qt::EndNativeGesture, 0.0), "the gesture end is consumed");
        check(!f.view->isGestureActive(), "the gesture end ends the zoom");
        check(near(f.view->zoomLevel(), 1.1),
              QStringLiteral("delta 0.1 zooms by 1.1: %1").arg(f.view->zoomLevel()));

        // HarmonyOS reports the ratio (1.1 = +10%); read as a delta it would
        // more than double the zoom.
        f.view->setZoomLevel(1.0);
        gesture(Qt::ZoomNativeGesture, 1.1);
        gesture(Qt::EndNativeGesture, 0.0);
        check(near(f.view->zoomLevel(), 1.1),
              QStringLiteral("ratio 1.1 zooms by 1.1: %1").arg(f.view->zoomLevel()));

        check(!gesture(Qt::RotateNativeGesture, 5.0), "other native gestures are left to Qt");
#endif
        return true;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    /// A finger on a touchscreen, in real time.
    struct Finger {
        DocumentViewport& view;
        std::unique_ptr<QPointingDevice> device{QTest::createTouchDevice()};

        explicit Finger(Fixture& f) : view(*f.view)
        {
            view.setTouchGestureMode(TouchGestureMode::Full);
            // A new document is fitted to the view once the window has its size
            QTest::qWaitForWindowExposed(CanvasWidget::of(&view));
            QTest::qWait(150);
            f.router().m_touchCooldownActive = false;
            view.setZoomLevel(1.0);
            view.setPanOffset(QPointF());
        }
        void down(QPoint p) { QTest::touchEvent(CanvasWidget::of(&view), device.get()).press(0, p, CanvasWidget::of(&view)); at = p; }
        void move(QPoint p) { QTest::touchEvent(CanvasWidget::of(&view), device.get()).move(0, p, CanvasWidget::of(&view)); at = p; }
        void up() { QTest::touchEvent(CanvasWidget::of(&view), device.get()).release(0, at, CanvasWidget::of(&view)); }
        /// Up by 160 pixels in some 80 ms.
        void flick()
        {
            down(QPoint(400, 450));
            for (int i = 1; i <= 10; ++i) {
                QTest::qWait(8);
                move(QPoint(400, 450 - 16 * i));
            }
            up();
        }
        QPoint at;
    };
    static void tablet(DocumentViewport& view, QEvent::Type type, QPointF pos)
    {
        const bool down = type != QEvent::TabletRelease;
        QTabletEvent ev(type, QPointingDevice::primaryPointingDevice(), pos,
                        CanvasWidget::of(view).mapToGlobal(pos.toPoint()), down ? 0.7 : 0.0, 0, 0, 0.0, 0.0, 0,
                        Qt::NoModifier, type == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton,
                        down ? Qt::LeftButton : Qt::NoButton);
        QApplication::sendEvent(CanvasWidget::of(&view), &ev);
    }
    static QPointF shownPan(const DocumentViewport& view)
    {
        return view.isGestureActive() ? view.m_gesture.view.targetPan : view.panOffset();
    }
#endif

    static bool testFlick()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        Fixture f;
        Finger finger(f);
        const qreal start = f.view->panOffset().y();
        finger.flick();
        const qreal lifted = shownPan(*f.view).y();
        // It may have coasted for a moment already
        check(lifted > start + 159.9 && lifted < start + 220.0,
              QStringLiteral("the page follows the finger: %1 to %2").arg(start).arg(lifted));
        check(f.view->isGestureActive(), "and goes on");

        QElapsedTimer t;
        t.start();
        qreal last = lifted;
        int moves = 0;
        struct Paints final : QObject {
            int count = 0;
            bool eventFilter(QObject*, QEvent* e) override
            {
                count += e->type() == QEvent::Paint ? 1 : 0;
                return false;
            }
        } paints;
        f.view->installEventFilter(&paints);
        while (f.view->isGestureActive() && t.elapsed() < 3000) {
            QTest::qWait(1);
            const qreal y = shownPan(*f.view).y();
            check(y >= last, "never back");
            moves += y > last ? 1 : 0;
            last = y;
        }
        // At 2 px/ms: 184 * (2 - 0.05) = 359 in 708 ms. How long the waits really
        // took is not in the test's hands.
        const qreal way = f.view->panOffset().y() - lifted;
        check(way > 120.0 && way < 450.0, QStringLiteral("coasted by %1").arg(way));
        check(t.elapsed() > 350 && t.elapsed() < 1200,
              QStringLiteral("for %1 ms").arg(t.elapsed()));
        check(moves > 10, QStringLiteral("in %1 steps").arg(moves));
        // Qt doesn't hold a widget back that asks for a repaint in each one
        const qreal refreshes = t.elapsed() * CanvasWidget::of(f.view)->screen()->refreshRate() / 1000.0;
        check(paints.count < 1.1 * refreshes + 4,
              QStringLiteral("%1 paints in %2 refreshes").arg(paints.count).arg(refreshes));
        const QPointF rest = f.view->panOffset();
        QTest::qWait(100);
        check(!f.view->isGestureActive() && f.view->panOffset() == rest, "and stays there");

        // Held still before it lifts
        finger.down(QPoint(400, 450));
        for (int i = 1; i <= 5; ++i) {
            QTest::qWait(8);
            finger.move(QPoint(400, 450 - 16 * i));
        }
        QTest::qWait(150);
        finger.up();
        check(!f.view->isGestureActive(), "a finger that rested does not flick");
        check(near(f.view->panOffset().y(), rest.y() + 80.0),
              QStringLiteral("the page stays below it: %1 to %2")
                  .arg(rest.y()).arg(f.view->panOffset().y()));
#endif
        return true;
    }

    static bool testFlickInterrupted()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const auto coasting = [](Fixture& f, Finger& finger) {
            finger.flick();
            QTest::qWait(60);
            check(f.view->isGestureActive(), "it coasts");
        };
        {
            // The pen writes where it touches the page, and the page holds still
            Fixture f;
            Finger finger(f);
            f.view->setCurrentTool(ToolType::Pen);
            coasting(f, finger);
            const QPointF pan = shownPan(*f.view);
            const QPointF pen(300, 300);
            tablet(*f.view, QEvent::TabletPress, pen);
            check(!f.view->isGestureActive(), "the pen stops the page");
            for (int i = 1; i <= 5; ++i) {
                tablet(*f.view, QEvent::TabletMove, pen + QPointF(4 * i, 0));
                QTest::qWait(10);
            }
            tablet(*f.view, QEvent::TabletRelease, pen + QPointF(20, 0));
            QTest::qWait(50);
            check(QLineF(f.view->panOffset(), pan).length() < 60.0,
                  QStringLiteral("where it was: %1, not %2").arg(str(f.view->panOffset()), str(pan)));
            int strokes = 0;
            for (int i = 0; i < f.doc->pageCount(); ++i) {
                for (const VectorStroke& s : f.doc->page(i)->activeLayer()->strokes()) {
                    ++strokes;
                    const QPointF at = f.view->documentToViewport(f.view->pagePosition(i)
                                                                  + s.points.first().pos);
                    check(QLineF(at, pen).length() < 1.0,
                          QStringLiteral("the stroke is at %1, the pen was at %2").arg(str(at), str(pen)));
                }
            }
            check(strokes == 1, QStringLiteral("%1 strokes").arg(strokes));
        }
        const auto goesTo = [&](const QString& what, const std::function<void(Fixture&)>& go) {
            // Without a flick before it, and with one
            Fixture still;
            Finger finger(still);
            go(still);
            const QPointF there = still.view->panOffset();
            still.view->setZoomLevel(1.0);
            still.view->setPanOffset(QPointF());
            coasting(still, finger);
            go(still);
            QTest::qWait(60);
            check(!still.view->isGestureActive(), what + QStringLiteral(" stops the page"));
            check(near(still.view->panOffset().y(), there.y()),
                  QStringLiteral("%1 goes to %2, not %3")
                      .arg(what, str(there), str(still.view->panOffset())));
        };
        goesTo(QStringLiteral("a page jump"), [](Fixture& f) { f.view->scrollToPage(3); });
        goesTo(QStringLiteral("the scroll bar"),
               [](Fixture& f) { f.view->setVerticalScrollFraction(0.7); });
        goesTo(QStringLiteral("a link"), [](Fixture& f) {
            f.view->scrollToPositionOnPage(2, QPointF(-1, 0.5));
        });
        {
            Fixture f;
            Finger finger(f);
            coasting(f, finger);
            const qreal pan = shownPan(*f.view).y();
            wheel(*f.view, QPoint(0, 120));  // back by s_wheelScrollSpeed
            QTest::qWait(60);
            check(!f.view->isGestureActive() && f.view->panOffset().y() < pan + 60.0,
                  "the wheel stops it");
        }
        {
            // Another document in the same view
            Fixture f;
            Finger finger(f);
            coasting(f, finger);
            std::unique_ptr<Document> other = Document::createNew(QStringLiteral("Other"));
            while (other->pageCount() < 5) {
                other->addPage();
            }
            f.view->setDocument(other.get());
            QTest::qWait(60);
            check(!f.view->isGestureActive(), "another document stops it");
            const QPointF pan = f.view->panOffset();
            f.view->setDocument(f.doc.get());
            f.view->setDocument(other.get());  // now with nothing going on
            QTest::qWait(60);
            check(f.view->panOffset() == pan,
                  QStringLiteral("and opens where it should: %1, not %2")
                      .arg(str(f.view->panOffset()), str(pan)));
            f.view->setDocument(f.doc.get());
        }
        {
            // A second touch holds the page
            Fixture f;
            Finger finger(f);
            coasting(f, finger);
            finger.down(QPoint(400, 300));
            const QPointF pan = shownPan(*f.view);
            QTest::qWait(60);
            check(shownPan(*f.view) == pan, "a finger holds it");
            finger.up();
            check(!f.view->isGestureActive(), "and lets it rest");
        }
#endif
        return true;
    }
};
