#pragma once

// ============================================================================
// PageLayoutTests - layouts, turning pages and fitting in the viewport (F3)
// ============================================================================
// Run with: speedynote --test-page-layouts (debug-output builds)
//
// The math of the layouts is in ViewportCameraTests. These tests are about what
// the user does with them: a finger, a wheel, the pen, keys, another window size.
// ============================================================================

#include "CanvasWidget.h"
#include "CpuCanvas.h"
#include "InputSystem.h"
#include "PageTurner.h"
#include "../app/Settings.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"

#include <QApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QTabletEvent>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>

#include <functional>
#include <memory>

class PageLayoutTests {
    using Flow = PageLayout::Flow;
    using Across = PageLayout::Across;

public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<bool()> fn; };
        const Test tests[] = {
            {"names of layouts", testNames},
            {"dragging: the page, its edge, the next one", testDrag},
            {"letting go: far enough or fast enough", testRelease},
            {"a wheel turns pages step by step", testWheelSteps},
            {"a touchpad turns one page for each movement", testTouchpad},
            {"a finger turns the page", testFingerTurns},
            {"the last page gives way and comes back", testFingerAtTheEnd},
            {"zoomed in: to the edge first", testFingerZoomedIn},
            {"the pen never turns pages", testPenNeverTurns},
            {"wheel on the canvas", testWheelOnCanvas},
            {"two fingers on a touchpad", testPadOnCanvas},
            {"a touchpad without phases", testPlainPad},
            {"turning by key, in every layout", testTurnPage},
            {"the neighbours are loaded before they are turned to", testNeighboursLoaded},
            {"fitting stays until the user zooms", testFitStays},
            {"fitting: hidden meanwhile, and pages of other sizes", testFitLater},
            {"gestures that end in another way", testGesturesCut},
            {"two pages if they fit", testWhatFits},
            {"another layout: the same page", testSamePage},
            {"remembered for each notebook and device", testRemembered},
            {"right to left is in the notebook", testRightToLeft},
            {"an object dragged onto the next page", testObjectToNextPage},
            {"where a dropped page goes", testDropIndex},
            {"the button for a new page", testAddPageButton},
            {"it moves with the pages", testAddPageButtonMoves},
        };
        // What the user of this computer has chosen is put back
        const QString chosen = Settings::get(Option::pageLayout);
        int passed = 0;
        int failed = 0;
        for (const Test& t : tests) {
            s_failures = 0;
            Settings::set(Option::pageLayout, QStringLiteral("down"));
            const bool ok = t.fn() && s_failures == 0;
            qDebug().noquote() << (ok ? "  PASS" : "  FAIL") << t.name;
            ok ? ++passed : ++failed;
        }
        Settings::set(Option::pageLayout, chosen);
        qDebug().noquote() << QStringLiteral("=== Results: %1 passed, %2 failed ===").arg(passed).arg(failed);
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

    static std::unique_ptr<Document> notebook(int pages, QSizeF size = {600, 800})
    {
        auto doc = Document::createNew(QStringLiteral("LayoutTest"));
        while (doc->pageCount() < pages) {
            doc->addPage();
        }
        for (int i = 0; i < pages; ++i) {
            doc->setPageSize(i, size);
        }
        return doc;
    }

    /// A shown view of 800 x 600 on pages of 600 x 800. In a window of its own it
    /// would get the size the window system likes.
    struct Fixture {
        std::unique_ptr<QWidget> window = std::make_unique<QWidget>();
        std::unique_ptr<Document> doc;
        CanvasWidget::Owned view;

        explicit Fixture(PageLayout layout = {}, bool rightToLeft = false, int pages = 6)
            : Fixture(notebook(pages), layout, rightToLeft) {}
        Fixture(std::unique_ptr<Document> document, PageLayout layout, bool rightToLeft)
            : doc(std::move(document))
        {
            doc->rightToLeft = rightToLeft;
            window->resize(1000, 700);
            view.reset(CanvasWidget::create(window.get()));
            CanvasWidget::of(view)->resize(800, 600);
            view->setPageLayout(layout);
            doc->pageLayout = layout;
            view->setDocument(doc.get());
            window->show();
            view->setTouchGestureMode(TouchGestureMode::Full);
            (void)QTest::qWaitForWindowExposed(window.get());
            QTest::qWait(30);  // the zoom and page it begins with
            view->m_input.m_touchCooldownActive = false;
        }
        ~Fixture()
        {
            view.reset();
            doc.reset();
        }
        void atRest() const
        {
            QElapsedTimer t;
            t.start();
            while (view->isGestureActive() && t.elapsed() < 3000) {
                QTest::qWait(5);
            }
        }
        int page() const { return view->currentPageIndex(); }
        ViewportCamera& camera() { return view->m_camera; }
        /// The page lies where it belongs.
        bool centred() const
        {
            const QRectF pages = view->m_camera.groupRect(view->m_camera.groupOf(page()));
            return near(view->visibleRect().center().x(), pages.center().x());
        }
        QPointF shownPan() const
        {
            return view->isGestureActive() ? view->m_gesture.view.targetPan : view->panOffset();
        }
    };

    struct Finger {
        QWidget* widget;
        std::unique_ptr<QPointingDevice> device{QTest::createTouchDevice()};
        QPoint at;

        explicit Finger(Fixture& f) : widget(CanvasWidget::of(f.view)) {}
        void down(QPoint p) { QTest::touchEvent(widget, device.get()).press(0, p, widget); at = p; }
        void move(QPoint p) { QTest::touchEvent(widget, device.get()).move(0, p, widget); at = p; }
        void up() { QTest::touchEvent(widget, device.get()).release(0, at, widget); }
        void drag(QPoint from, QPoint way, int steps = 10)
        {
            down(from);
            for (int i = 1; i <= steps; ++i) {
                QTest::qWait(4);
                move(from + way * i / steps);
            }
        }
        /// Rests before it lifts, so that only the way counts.
        void swipe(QPoint from, QPoint way)
        {
            drag(from, way);
            QTest::qWait(150);
            up();
        }
        void flick(QPoint from, QPoint way)
        {
            drag(from, way);
            up();
        }
    };

    static void wheel(DocumentViewport& view, QPoint angle, QPoint pixels = {},
                      Qt::ScrollPhase phase = Qt::NoScrollPhase)
    {
        const QPointF pos(400, 300);
        QWheelEvent ev(pos, CanvasWidget::of(view).mapToGlobal(pos.toPoint()), pixels, angle, Qt::NoButton,
                       Qt::NoModifier, phase, false);
        QApplication::sendEvent(CanvasWidget::of(&view), &ev);
    }

    static constexpr PageLayout single() { return {Flow::Single, Across::One, false}; }
    static constexpr PageLayout row() { return {Flow::Sideways, Across::One, false}; }

    // ----- Names -----

    static bool testNames()
    {
        for (Flow flow : {Flow::Down, Flow::Sideways, Flow::Single}) {
            for (Across across : {Across::One, Across::Two, Across::WhatFits}) {
                for (bool cover : {false, true}) {
                    const PageLayout l{flow, across, cover};
                    check(PageLayout::fromString(l.toString()) == l, l.toString());
                }
            }
        }
        check(PageLayout::fromString(QStringLiteral("spiral two")) == PageLayout::twoColumns(), "unknown words");
        check(PageLayout::fromString(QString()) == PageLayout::column(), "nothing");
        for (PageFit fit : {PageFit::None, PageFit::Width, PageFit::Page}) {
            check(pageFitFrom(pageFitName(fit)) == fit, "fit");
        }
        return true;
    }

    // ----- PageTurner alone -----

    struct Turning {
        std::unique_ptr<Document> doc;
        ViewportCamera camera;
        PageTurner turner{camera};

        explicit Turning(qreal zoom, int group = 1, bool rightToLeft = false) : doc(notebook(4))
        {
            doc->rightToLeft = rightToLeft;
            camera.setDocument(doc.get());
            camera.setViewportSize({800, 600});
            camera.setPageLayout(single());
            camera.setZoom(zoom);
            camera.setGroup(group);
            camera.setPan(camera.pageRect(group).topLeft());
            camera.clampPan();
        }
    };

    static bool testDrag()
    {
        {
            Turning t(0.5);  // it fits: 300 x 400
            const QPointF rest = t.camera.pan();
            t.turner.beginDrag();
            check(t.turner.drag({100, 0}) == rest, "not without leave: a mouse or the pen");
            t.turner.beginDrag();
            t.turner.letTurn();
            const QPointF pan = t.turner.drag({100, 0});
            check(near(pan.x(), rest.x() + 100) && t.turner.groupBeside(pan) == 2, "the next one comes along");
            const QPointF back = t.turner.drag({-250, 0});
            check(near(back.x(), rest.x() - 150) && t.turner.groupBeside(back) == 0, "or the one before");
            const QPointF far = t.turner.drag({-99999, 0});
            check(near(far.x(), t.camera.restingPan(0, far).x()), "no further than that");
        }
        {
            Turning t(0.5);
            t.turner.beginDrag();
            t.turner.letTurn();
            t.turner.drag({0, 40});
            check(t.turner.groupBeside(t.turner.drag({300, 0})) == -1, "up and down first: it stays");
        }
        {
            Turning t(0.5, 3);
            const QPointF rest = t.camera.pan();
            t.turner.beginDrag();
            t.turner.letTurn();
            const QPointF pan = t.turner.drag({200, 0});
            check(pan.x() > rest.x() && pan.x() < rest.x() + 100, "behind the last one it gives way");
            check(t.turner.release(pan, {5, 0}) == 3, "and stays");
        }
        {
            Turning t(0.5, 1, true);
            t.turner.beginDrag();
            t.turner.letTurn();
            check(t.turner.groupBeside(t.turner.drag({-100, 0})) == 2, "from right to left the next one is left");
        }
        {
            Turning t(3.0);  // 1800 pixels wide
            const QRectF rests = t.camera.restingPans(1);
            t.camera.setPan({rests.center().x(), 0});
            t.turner.beginDrag();
            t.turner.letTurn();
            const QPointF pan = t.turner.drag({9999, 0});
            check(near(pan.x(), rests.right()) && t.turner.groupBeside(pan) == -1, "to its edge");
            t.camera.setPan(pan);
            t.turner.beginDrag();
            t.turner.letTurn();
            check(t.turner.groupBeside(t.turner.drag({50, 0})) == 2, "from its edge to the next one");
        }
        return true;
    }

    static bool testRelease()
    {
        Turning t(0.5);
        const QPointF rest = t.camera.pan();
        const qreal view = t.camera.visibleRect().width();
        const auto release = [&](qreal way, qreal pixelsPerMs) {
            return t.turner.release(rest + QPointF(way * view, 0), QPointF(pixelsPerMs / t.camera.zoom(), 0));
        };
        check(release(0.1, 0) == 1, "not far: back");
        check(release(0.4, 0) == 2 && release(-0.4, 0) == 0, "far: on");
        check(release(0.1, 1) == 2 && release(-0.1, -1) == 0, "fast: on");
        check(release(0.6, -1) == 1, "thrown back");
        return true;
    }

    static bool testWheelSteps()
    {
        Turning t(0.5);
        qint64 ms = 1000;
        const auto step = [&](qreal steps, int wait = 20) {
            ms += wait;
            PageTurner::Wheel w;
            w.delta = QPointF(0, steps * 100);
            w.steps = steps;
            w.ms = ms;
            return t.turner.wheel(w).turn;
        };
        check(step(1) == 1 && step(1) == 1 && step(-1) == -1, "a page for each step");
        int turns = 0;
        for (int i = 0; i < 16; ++i) {
            turns += step(0.125);
        }
        check(turns == 2, QStringLiteral("a finer wheel: %1").arg(turns));

        // Higher than the view: to its end first
        t.camera.setZoom(1.5);
        t.camera.setPan(t.camera.restingPans(1).topLeft());
        int scrolled = 0;
        for (;; ++scrolled) {
            ms += 20;
            const PageTurner::Move move = t.turner.wheel({QPointF(0, 80), 1.0, false, false, ms});
            if (move.turn != 0 || scrolled > 50) {
                check(move.turn == 1, "then on");
                break;
            }
            t.camera.setPan(move.pan);
        }
        check(scrolled > 3 && scrolled < 50, QStringLiteral("scrolled in %1 steps").arg(scrolled));
        check(near(t.camera.pan().y(), t.camera.restingPans(1).bottom()), "to its end");
        return true;
    }

    static bool testTouchpad()
    {
        for (bool rightToLeft : {false, true}) {
            Turning t(0.5, 1, rightToLeft);
            qint64 ms = 1000;
            int turns = 0;
            const auto movement = [&](qreal pixels, int events, int coasting) {
                turns = 0;
                ms += 300;
                for (int i = 0; i < events + coasting; ++i) {
                    ms += 10;
                    PageTurner::Wheel w;
                    w.delta = QPointF(pixels / t.camera.zoom(), 0);
                    w.begins = i == 0;
                    w.coasts = i >= events;
                    w.ms = ms;
                    turns += t.turner.wheel(w).turn;
                }
                return turns;
            };
            const int on = rightToLeft ? -1 : 1;
            check(movement(10, 30, 40) == on, QStringLiteral("one page: %1").arg(turns));
            check(movement(-10, 30, 40) == -on, "and back");
            check(movement(1, 10, 50) == 0, "a touch is none");
        }
        return true;
    }

    // ----- In the viewport -----

    static bool testFingerTurns()
    {
        for (bool rightToLeft : {false, true}) {
            for (TouchGestureMode mode : {TouchGestureMode::Full, TouchGestureMode::YAxisOnly}) {
                Fixture f(single(), rightToLeft);
                f.view->setTouchGestureMode(mode);
                Finger finger(f);
                const int left = rightToLeft ? -1 : 1;  // moving the finger to the left
                f.view->scrollToPage(2);
                check(f.view->visiblePages() == QVector<int>{2} && f.centred(), "one page");

                finger.drag({600, 300}, {-300, 0});
                check(f.view->visiblePages().size() == 1, "the camera stays until the end");
                check(f.view->m_gesture.besideGroup == 2 + left || f.view->m_gesture.cachedFrame.isNull(),
                      "the picture of the next page");
                QTest::qWait(150);
                finger.up();
                check(f.view->isGestureActive(), "it slides");
                f.atRest();
                check(f.page() == 2 + left && f.centred(), QStringLiteral("one on: %1").arg(f.page()));

                finger.flick({300, 300}, {150, 0});
                f.atRest();
                check(f.page() == 2 && f.centred(), QStringLiteral("back by a flick: %1").arg(f.page()));

                finger.swipe({300, 300}, {60, 0});
                f.atRest();
                check(f.page() == 2 && f.centred(), "a little: it slides back");

                finger.swipe({300, 100}, {10, 300});
                f.atRest();
                check(f.page() == 2 && f.centred(), "down: no other page");

                // Faster than the pages slide: none is left out, none is stuck
                for (int i = 0; i < 2; ++i) {
                    finger.flick({500, 300}, {-150, 0});
                }
                f.atRest();
                check(f.page() == 2 + 2 * left && f.centred(), QStringLiteral("two quick ones: %1").arg(f.page()));
            }
        }
        return true;
    }

    static bool testFingerAtTheEnd()
    {
        Fixture f(single());
        Finger finger(f);
        f.view->scrollToPage(5);
        const QPointF rest = f.view->panOffset();
        finger.drag({590, 300}, {-560, 0});
        check(f.shownPan().x() > rest.x(), "it gives way");
        QTest::qWait(150);
        finger.up();
        f.atRest();
        check(f.page() == 5 && f.view->panOffset() == rest, "and comes back");
        check(f.doc->pageCount() == 6, "no new page");
        return true;
    }

    static bool testFingerZoomedIn()
    {
        Fixture f(single());
        Finger finger(f);
        f.view->scrollToPage(1);
        f.view->setZoomLevel(2.0);
        f.view->setPanOffset(f.view->pageRect(1).topLeft());
        check(f.view->visibleRect().width() < 600, "a part of the page");
        finger.flick({590, 300}, {-560, 0});
        f.atRest();
        const qreal edge = f.view->pageRect(1).right();
        check(f.page() == 1 && near(f.view->visibleRect().right(), edge), "to its edge, however fast");
        finger.flick({590, 300}, {-300, 0});
        f.atRest();
        check(f.page() == 2, QStringLiteral("then on: %1").arg(f.page()));
        check(near(f.view->zoomLevel(), 2.0), "the zoom stays");
        check(near(f.view->visibleRect().left(), f.view->pageRect(2).left()), "at the beginning of the next");
        return true;
    }

    static bool testPenNeverTurns()
    {
        Fixture f(single());
        f.view->scrollToPage(2);
        for (ToolType tool : {ToolType::Pen, ToolType::Pan}) {
            f.view->setCurrentTool(tool);
            const auto pen = [&](QEvent::Type type, QPointF pos) {
                const bool down = type != QEvent::TabletRelease;
                QTabletEvent ev(type, QPointingDevice::primaryPointingDevice(), pos,
                                CanvasWidget::of(f.view)->mapToGlobal(pos.toPoint()), down ? 0.7 : 0.0, 0, 0, 0.0,
                                0.0, 0, Qt::NoModifier, type == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton,
                                down ? Qt::LeftButton : Qt::NoButton);
                QApplication::sendEvent(CanvasWidget::of(f.view), &ev);
            };
            pen(QEvent::TabletPress, {600, 300});
            for (int i = 1; i <= 20; ++i) {
                pen(QEvent::TabletMove, {600.0 - 25 * i, 300});
                QTest::qWait(1);
            }
            pen(QEvent::TabletRelease, {100, 300});
            f.atRest();
            check(f.page() == 2 && f.centred(), QStringLiteral("tool %1: page %2").arg(int(tool)).arg(f.page()));
        }
        check(f.doc->page(2)->activeLayer()->strokeCount() == 1, "it writes");
        return true;
    }

    static bool testWheelOnCanvas()
    {
        {
            Fixture f(single());
            wheel(*f.view, {0, -120});
            f.atRest();
            check(f.page() == 1, "one step, one page");
            wheel(*f.view, {0, -120});
            wheel(*f.view, {0, -120});
            f.atRest();
            check(f.page() == 3, QStringLiteral("two quick steps: %1").arg(f.page()));
            wheel(*f.view, {0, 120});
            f.atRest();
            check(f.page() == 2 && f.centred(), "back");
        }
        for (bool rightToLeft : {false, true}) {
            Fixture f(row(), rightToLeft);
            const qreal before = f.view->panOffset().x();
            wheel(*f.view, {0, -120});
            f.atRest();
            const qreal way = f.view->panOffset().x() - before;
            check(rightToLeft ? way < -1 : way > 1, QStringLiteral("a row: the wheel goes along it: %1").arg(way));
        }
        {
            Fixture f;
            const QPointF before = f.view->panOffset();
            wheel(*f.view, {0, -120});
            f.atRest();
            check(f.view->panOffset().y() > before.y() && near(f.view->panOffset().x(), before.x()), "down as ever");
        }
        return true;
    }

    /// Two fingers on a touchpad that tells when they are put down and lifted.
    /// @p way in pixels of the page, so to the left is on.
    struct Pad {
        DocumentViewport& view;
        /// How Qt on macOS tells of what the system adds, which depends on whether it
        /// has come already when the fingers lift: the lifting is left out, or the
        /// rest begins like another movement.
        enum class Rest { Plain, NoLifting, BeginsAgain } rest = Rest::Plain;
        void down() { wheel(view, {}, {}, Qt::ScrollBegin); }
        void move(QPoint way, int steps = 10, Qt::ScrollPhase phase = Qt::ScrollUpdate)
        {
            for (int i = 0; i < steps; ++i) {
                QTest::qWait(4);
                wheel(view, way * 2, way, phase);
            }
        }
        /// @p coasts: events that macOS adds.
        void up(QPoint way = {}, int coasts = 0)
        {
            if (coasts == 0 || rest != Rest::NoLifting) {
                wheel(view, {}, {}, Qt::ScrollEnd);
            }
            if (coasts > 0 && rest != Rest::Plain) {
                wheel(view, way * 2, way, rest == Rest::NoLifting ? Qt::ScrollUpdate : Qt::ScrollBegin);
            }
            for (int i = 0; i < coasts; ++i) {
                wheel(view, way * 2, way, Qt::ScrollMomentum);
                wheel(view, {way.x() < 0 ? -1 : 1, 0}, {}, Qt::ScrollMomentum);  // less than a pixel
            }
            if (coasts > 0) {
                wheel(view, {}, {}, Qt::ScrollEnd);
            }
        }
    };

    static bool testPadOnCanvas()
    {
        using Rest = Pad::Rest;
        for (bool rightToLeft : {false, true}) {
            for (Rest rest : {Rest::Plain, Rest::NoLifting, Rest::BeginsAgain}) {
                Fixture f(single(), rightToLeft);
                f.view->setTouchGestureMode(rightToLeft ? TouchGestureMode::YAxisOnly : TouchGestureMode::Full);
                f.view->scrollToPage(2);
                const int on = rightToLeft ? -1 : 1;
                Pad pad{*f.view, rest};

                // Slowly: only the way counts
                const QPointF still = f.view->panOffset();
                pad.down();
                pad.move({-10, 0});
                check(near((f.shownPan().x() - still.x()) * f.view->zoomLevel(), 100, 0.02),
                      QStringLiteral("the page follows: %1").arg(f.shownPan().x() - still.x()));
                QTest::qWait(150);
                pad.up();
                check(f.view->isGestureActive(), "it slides back");
                f.atRest();
                check(f.page() == 2 && f.view->panOffset() == still, "a little: the same page");

                pad.down();
                pad.move({-10, 0}, 30);
                QTest::qWait(150);
                check(f.page() == 2, "still held");
                pad.up({-30, 0}, 20);
                check(f.view->isGestureActive(), "what macOS adds doesn't cut the slide short");
                f.atRest();
                check(f.page() == 2 + on && f.centred(), QStringLiteral("one on: %1").arg(f.page()));
                pad.move({-10, 0}, 20, Qt::ScrollMomentum);
                f.atRest();
                check(f.page() == 2 + on, "and no further");

                // The fingers rest on it for a moment, then swipe on: that is a new one
                pad.down();
                pad.move({-20, 0});
                pad.up({-40, 0}, 30);
                pad.down();
                pad.move({20, 0});
                pad.up({40, 0}, 30);
                f.atRest();
                check(f.page() == 2 + on, QStringLiteral("one on, one back: %1").arg(f.page()));

                pad.down();
                pad.move({12, 0});
                pad.up({30, 0}, 20);
                f.atRest();
                check(f.page() == 2 && f.centred(), QStringLiteral("back by a flick: %1").arg(f.page()));

                pad.down();
                pad.move({-10, 0}, 3);
                pad.up();
                f.atRest();
                check(f.page() == 2 && f.view->panOffset() == still, "a short twitch");

                // Up and down, the page fits: a longer way, one page, with the slide
                f.view->setZoomLevel(0.5);
                pad.down();
                pad.move({0, -10}, 12);
                pad.up();
                f.atRest();
                check(f.page() == 2 && f.centred(), "a little up");
                pad.down();
                pad.move({0, -10}, 16);
                check(f.view->isGestureActive(), "far enough: it slides");
                wheel(*f.view, {0, -20}, {0, -10}, Qt::ScrollUpdate);
                check(f.view->isGestureActive(), "and goes on sliding");
                pad.move({0, -10}, 60);
                pad.up({0, -30}, 20);
                f.atRest();
                check(f.page() == 3 && f.centred(), QStringLiteral("one movement, one page: %1").arg(f.page()));
            }
        }
        {
            Fixture f(single());
            f.view->scrollToPage(5);
            const QPointF rest = f.view->panOffset();
            Pad pad{*f.view};
            pad.down();
            pad.move({-30, 0});
            check(f.shownPan().x() > rest.x(), "behind the last page it gives way");
            pad.up({-30, 0}, 10);
            f.atRest();
            check(f.page() == 5 && f.view->panOffset() == rest, "and comes back");
        }
        {
            Fixture f(single());
            f.view->scrollToPage(1);
            f.view->setZoomLevel(2.0);
            f.view->setPanOffset(f.view->pageRect(1).topLeft());
            Pad pad{*f.view, Rest::BeginsAgain};
            pad.down();
            pad.move({-50, 0});
            pad.up({-50, 0}, 20);
            f.atRest();
            check(f.page() == 1 && near(f.view->visibleRect().right(), f.view->pageRect(1).right()),
                  "zoomed in: to its edge, however fast");
            pad.down();
            pad.move({-50, 0});
            pad.up();
            f.atRest();
            check(f.page() == 2 && near(f.view->visibleRect().left(), f.view->pageRect(2).left()), "then on");
        }
        return true;
    }

    static bool testPlainPad()
    {
        Fixture f(single());
        f.view->setZoomLevel(0.5);
        Pad pad{*f.view};
        pad.move({-10, 0}, 12, Qt::NoScrollPhase);
        check(f.page() == 0 && !f.view->isGestureActive(), "not yet");
        pad.move({-10, 0}, 5, Qt::NoScrollPhase);
        check(f.view->isGestureActive(), "it slides on");
        pad.move({-10, 0}, 100, Qt::NoScrollPhase);
        f.atRest();
        check(f.page() == 1 && f.centred(), QStringLiteral("one page: %1").arg(f.page()));

        // Of a finer wheel, too, what is less than a step doesn't end the slide
        QTest::qWait(250);
        wheel(*f.view, {0, -120});
        wheel(*f.view, {0, -15});
        check(f.view->isGestureActive(), "a finer wheel");
        f.atRest();
        check(f.page() == 2, "one step");
        return true;
    }

    static bool testTurnPage()
    {
        for (Flow flow : {Flow::Down, Flow::Sideways, Flow::Single}) {
            for (Across across : {Across::One, Across::Two}) {
                for (bool rightToLeft : {false, true}) {
                    Fixture f({flow, across, false}, rightToLeft);
                    const int each = f.camera().pagesAcross();
                    const QString in = QStringLiteral("%1, %2: page %3")
                                           .arg(f.view->pageLayout().toString()).arg(rightToLeft);
                    check(!f.view->turnPage(-1), "none before the first");
                    for (int page = each; page < 6; page += each) {
                        check(f.view->turnPage(1), in.arg(page));
                        f.atRest();
                        check(f.page() / each == page / each, in.arg(f.page()));
                        check(f.view->visiblePages().contains(page), in.arg(page) + " in view");
                    }
                    check(!f.view->turnPage(1) && f.doc->pageCount() == 6, "none after the last");
                    f.view->turnPage(-1);
                    f.view->turnPage(-1);  // without waiting
                    f.atRest();
                    check(f.page() / each == 6 / each - 3, in.arg(f.page()) + " back");
                }
            }
        }
        return true;
    }

    static bool testNeighboursLoaded()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        {
            auto doc = notebook(40);
            for (int i = 0; i < 40; ++i) {
                VectorStroke stroke;
                stroke.baseThickness = 4;
                stroke.points = {{QPointF(50, 50), 1.0}, {QPointF(500, 700), 1.0}};
                stroke.updateBoundingBox();
                doc->page(i)->activeLayer()->addStroke(stroke);
            }
            check(doc->saveBundle(path), "saved");
        }
        Fixture f(Document::loadBundle(path), single(), false);
        f.view->scrollToPage(20);
        QElapsedTimer t;
        t.start();
        while (!(f.doc->isPageLoaded(19) && f.doc->isPageLoaded(21)) && t.elapsed() < 3000) {
            QTest::qWait(5);
        }
        check(f.doc->isPageLoaded(20) && f.doc->isPageLoaded(19) && f.doc->isPageLoaded(21),
              "the page and those beside it");
        check(!f.doc->isPageLoaded(35), "not all");
        return true;
    }

    static bool testFitStays()
    {
        for (Flow flow : {Flow::Down, Flow::Sideways, Flow::Single}) {
            for (PageFit fit : {PageFit::Width, PageFit::Page}) {
                Fixture f({flow, Across::One, false}, false);
                f.view->scrollToPage(3);
                f.view->setPageFit(fit);
                const QString in = QStringLiteral(" (%1, %2)").arg(f.view->pageLayout().toString(), pageFitName(fit));
                const auto expected = [&] { return f.camera().fitZoom(fit, 3); };
                const qreal first = f.view->zoomLevel();
                check(near(first, expected()), "fits" + in);
                CanvasWidget::of(f.view)->resize(600, 900);  // turned
                QTest::qWait(10);
                check(near(f.view->zoomLevel(), expected()) && !near(f.view->zoomLevel(), first), "still fits" + in);
                check(f.page() == 3 && f.centred(), QStringLiteral("the same page: %1").arg(f.page()) + in);
                CanvasWidget::of(f.view)->resize(800, 600);
                QTest::qWait(10);
                check(near(f.view->zoomLevel(), first) && f.page() == 3, "and back" + in);
                if (flow == Flow::Down && fit == PageFit::Width) {
                    // A sidebar opens and closes: the text stays where it is
                    for (int page : {0, 3}) {
                        f.view->scrollToPage(page);
                        const qreal top = f.view->visibleRect().top();
                        CanvasWidget::of(f.view)->resize(450, 600);
                        check(near(f.view->visibleRect().top(), top), "nothing empty above" + in);
                        CanvasWidget::of(f.view)->resize(800, 600);
                        check(near(f.view->visibleRect().top(), top), "as it was" + in);
                    }
                }
                f.view->zoomIn();
                const qreal own = f.view->zoomLevel();
                check(f.view->pageFit() == PageFit::None, "by hand" + in);
                CanvasWidget::of(f.view)->resize(600, 900);
                QTest::qWait(10);
                check(near(f.view->zoomLevel(), own) && f.page() == 3, "then it is the user's" + in);
            }
        }
        return true;
    }

    static bool testFitLater()
    {
        for (Flow flow : {Flow::Down, Flow::Single}) {
            Fixture f({flow, Across::One, false}, false);
            f.view->scrollToPage(3);
            f.view->setPageFit(PageFit::Width);
            QWidget* const canvas = CanvasWidget::of(f.view);
            canvas->hide();
            canvas->resize(500, 600);  // as when another tab is in front
            canvas->show();
            QTest::qWait(10);
            check(near(f.view->zoomLevel(), f.camera().fitZoom(PageFit::Width, 3)) && f.page() == 3 && f.centred(),
                  "it fits when it is seen again (" + f.view->pageLayout().toString() + ')');
        }
        for (const qreal width : {620.0, 1600.0}) {  // a little and a lot wider than the others
            auto mixed = notebook(6);
            mixed->setPageSize(4, {width, 700});
            Fixture f(std::move(mixed), {}, false);
            f.view->setPageFit(PageFit::Width);
            for (const QSize& size : {QSize(1000, 500), QSize(500, 700), QSize(800, 600)}) {
                CanvasWidget::of(f.view)->resize(size);
                QTest::qWait(10);
                check(f.page() == 0 && f.centred(), QStringLiteral("in the middle, though another page is %1 wide").arg(width));
            }
        }
        auto doc = notebook(6);
        doc->setPageSize(4, {1600, 700});
        Fixture f(std::move(doc), single(), false);
        f.view->setPageFit(PageFit::Page);
        const qreal first = f.view->zoomLevel();
        f.view->scrollToPage(4);
        check(near(f.view->zoomLevel(), f.camera().fitZoom(PageFit::Page, 4)) && f.view->zoomLevel() < first && f.centred(),
              "a larger page fits as soon as it is there");
        f.view->setHorizontalScrollFraction(0.0);
        check(f.page() == 0 && near(f.view->zoomLevel(), first), "with the scroll bar, too");
        return true;
    }

    static bool testGesturesCut()
    {
        Fixture f(single());
        f.view->turnPage(1);
        check(f.view->isCoasting(), "it slides");
        CanvasWidget::of(f.view)->hide();
        CanvasWidget::of(f.view)->show();
        QTest::qWait(10);
        check(f.page() == 1 && f.centred() && f.view->visiblePages() == QVector<int>{1}, "hidden on the way: it is there");
        f.view->m_input.m_touchCooldownActive = false;

        // Of a pinch, one finger lifts after the other
        f.view->beginZoomGesture({400, 300});
        f.view->updateZoomGesture(1.0, {300, 300});
        f.view->endZoomGesture();
        check(f.view->isCoasting(), "it slides back");
        f.view->beginPanGesture();
        f.view->letPanTurnPages();
        f.view->coastPanGesture({});
        check(f.view->isCoasting(), "and goes on when the second one lifts");
        f.atRest();
        check(f.page() == 1 && f.centred(), "until it is in its place");

        // Held for long, the page goes back. The finger still has it.
        Finger finger(f);
        finger.drag({600, 300}, {-200, 0});
        f.view->onGestureTimeout();
        check(!f.view->isGestureActive() && f.page() == 1, "back");
        for (int i = 1; i <= 10; ++i) {
            finger.move({400 - 35 * i, 300});
            QTest::qWait(4);
        }
        QTest::qWait(150);
        finger.up();
        f.atRest();
        check(f.page() == 2 && f.centred(), QStringLiteral("and turns it: page %1").arg(f.page()));
        return true;
    }

    static bool testWhatFits()
    {
        Fixture f({Flow::Down, Across::WhatFits, false});
        f.view->setZoomLevel(0.5);
        f.view->scrollToPage(3);
        CanvasWidget::of(f.view)->resize(500, 600);
        QTest::qWait(10);
        check(f.camera().pagesAcross() == 1 && f.page() == 3, "narrow: one");
        CanvasWidget::of(f.view)->resize(900, 600);
        QTest::qWait(10);
        check(f.camera().pagesAcross() == 2 && f.view->visiblePages().contains(3), "wide: two");
        f.view->zoomAtPoint(1.2, {400, 300});
        check(f.camera().pagesAcross() == 1, "zoomed in: one");
        // With a zoom that follows the view, it must not go back and forth
        f.view->choosePageLayout({Flow::Single, Across::WhatFits, false});
        f.view->setPageFit(PageFit::Page);
        for (int width : {500, 700, 900, 1100, 1300, 900, 500}) {
            CanvasWidget::of(f.view)->resize(width, 600);
            QTest::qWait(10);
            const int across = f.camera().pagesAcross();
            const qreal zoom = f.view->zoomLevel();
            f.view->setPageFit(PageFit::Page);
            check(f.camera().pagesAcross() == across && near(f.view->zoomLevel(), zoom),
                  QStringLiteral("the same at %1").arg(width));
        }
        return true;
    }

    static bool testSamePage()
    {
        for (bool rightToLeft : {false, true}) {
            Fixture f({}, rightToLeft, 9);
            f.view->setZoomLevel(0.6);
            f.view->scrollToPage(4);
            for (Flow flow : {Flow::Single, Flow::Down, Flow::Sideways, Flow::Single, Flow::Sideways, Flow::Down}) {
                for (Across across : {Across::One, Across::Two}) {
                    for (bool cover : {false, true}) {
                        const int page = f.page();
                        int told = 0;
                        const auto c = QObject::connect(f.view.get(), &DocumentViewport::pageLayoutChanged,
                                                        f.view.get(), [&told] { ++told; });
                        const PageLayout layout{flow, across, cover};
                        const bool same = layout == f.view->pageLayout();
                        f.view->choosePageLayout(layout);
                        QObject::disconnect(c);
                        check(f.view->visiblePages().contains(page),
                              QStringLiteral("page %1 in %2, %3").arg(page).arg(layout.toString()).arg(rightToLeft));
                        check(told == (same ? 0 : 1), "told once");
                    }
                }
            }
        }
        return true;
    }

    static bool testRemembered()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        check(notebook(6)->saveBundle(path), "saved");
        const PageLayout book{Flow::Single, Across::Two, true};
        {
            auto doc = Document::loadBundle(path);
            check(!doc->pageLayout, "none yet");
            const QJsonObject before = doc->viewToJson();
            check(!before.contains(QStringLiteral("layout")) && !before.contains(QStringLiteral("fit")), "nor written");
            doc->pageLayout = book;
            doc->pageFit = PageFit::Page;
            const QJsonObject view = doc->viewToJson();
            auto other = Document::loadBundle(path);
            other->readView(view);
            check(other->pageLayout && *other->pageLayout == book && other->pageFit == PageFit::Page, "read again");
            check(!doc->modified, "the notebook isn't changed by it");
            check(!doc->toJson().contains(QStringLiteral("layout")), "it is not in the notebook");
            Fixture f(std::move(other), book, false);
            check(f.view->pageLayout() == book && f.view->pageFit() == PageFit::Page, "used");
        }
        // A notebook that has none begins with the layout that was chosen last
        {
            Fixture f;
            f.view->choosePageLayout(book);
        }
        auto doc = notebook(3);
        auto view = CanvasWidget::createOwned();
        view->setDocument(doc.get());
        check(view->pageLayout() == book, "the last choice");
        view.reset();
        return true;
    }

    static bool testRightToLeft()
    {
        auto doc = notebook(4);
        check(!doc->toJson().contains(QStringLiteral("right_to_left")), "only where it is needed");
        doc->rightToLeft = true;
        const auto again = Document::fromJson(doc->toJson());
        check(again && again->rightToLeft, "read again");

        Fixture f(row());
        f.view->scrollToPage(2);
        auto second = CanvasWidget::createOwned();
        f.doc->pageLayout = row();
        second->setDocument(f.doc.get());
        f.doc->modified = false;
        f.view->setRightToLeft(true);
        check(f.doc->rightToLeft && f.doc->modified, "in the notebook, to be saved");
        check(f.page() == 2 && f.view->visiblePages().contains(2), "the same page");
        check(f.view->pageRect(3).right() < f.view->pageRect(2).left(), "the next one to the left");
        second.reset();

        Fixture column;
        column.view->setPanOffset(column.view->panOffset() + QPointF(0, 300));
        const QPointF before = column.view->panOffset();
        column.view->setRightToLeft(true);
        check(column.view->panOffset() == before, "in one column, nothing moves");
        return true;
    }

    static bool testObjectToNextPage()
    {
        for (const PageLayout& layout : {PageLayout::column(), row(), PageLayout::twoColumns(),
                                         PageLayout{Flow::Single, Across::Two, false}}) {
            for (bool rightToLeft : {false, true}) {
                Fixture f(layout, rightToLeft);
                f.view->setZoomLevel(0.3);
                f.view->scrollToPage(2);
                auto image = std::make_unique<ImageObject>();
                image->position = QPointF(200, 300);
                image->size = QSizeF(80, 60);
                InsertedObject* obj = image.get();
                f.doc->page(2)->addObject(std::move(image));
                f.view->setCurrentTool(ToolType::ObjectSelect);
                const auto pointer = [&](PointerEvent::Type type, QPointF pos) {
                    PointerEvent pe;
                    pe.type = type;
                    pe.source = PointerEvent::Stylus;
                    pe.viewportPos = pos;
                    pe.pageHit = f.view->viewportToPage(pos);
                    pe.button = Qt::LeftButton;
                    pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
                    pe.pressure = 1.0;
                    f.view->handlePointerEvent(pe);
                };
                const QPointF from = f.view->pageToViewport(2, QPointF(240, 330));
                const QPointF to = f.view->pageToViewport(3, QPointF(340, 430));
                pointer(PointerEvent::Press, from);
                for (int i = 1; i <= 10; ++i) {
                    QTest::qWait(2);
                    pointer(PointerEvent::Move, from + (to - from) * i / 10);
                }
                pointer(PointerEvent::Release, to);
                const QString in = QStringLiteral(" (%1, %2)").arg(layout.toString()).arg(rightToLeft);
                check(f.doc->page(2)->objects.empty() && f.doc->page(3)->objects.size() == 1, "it belongs to the next page" + in);
                check(QLineF(obj->position, QPointF(300, 400)).length() < 1.0, "where it was let go: " + str(obj->position) + in);
            }
        }
        return true;
    }

    static bool testDropIndex()
    {
        for (int pages : {5, 6}) {
            for (bool rightToLeft : {false, true}) {
                Fixture f(notebook(pages), PageLayout::twoColumns(), rightToLeft);
                f.view->setZoomLevel(0.3);
                f.view->scrollToPage(pages - 1);
                const QRectF last = f.view->lastRowRect();
                for (qreal x : {last.left() + 50, last.right() - 50}) {
                    QLineF line;
                    check(f.view->dropInsertIndexAt(f.view->documentToViewport({x, last.bottom() + 40}), line) == pages,
                          "below all of them is the end");
                }
            }
        }
        for (Flow flow : {Flow::Down, Flow::Sideways, Flow::Single}) {
            for (Across across : {Across::One, Across::Two}) {
                for (bool rightToLeft : {false, true}) {
                    Fixture f({flow, across, false}, rightToLeft);
                    f.view->setZoomLevel(0.3);
                    f.view->scrollToPage(2);
                    const bool beside = flow != Flow::Down || across == Across::Two;
                    const bool mirrored = beside && rightToLeft;
                    for (int page : f.view->visiblePages()) {
                        const QRectF r = f.view->pageRect(page);
                        const QPointF by = beside ? QPointF(r.width() / 4, 0) : QPointF(0, r.height() / 4);
                        QLineF line;
                        const int first = f.view->dropInsertIndexAt(f.view->documentToViewport(r.center() - by), line);
                        const int then = f.view->dropInsertIndexAt(f.view->documentToViewport(r.center() + by), line);
                        check(first == (mirrored ? page + 1 : page) && then == (mirrored ? page : page + 1),
                              QStringLiteral("%1 %2 page %3: %4 %5").arg(f.view->pageLayout().toString())
                                  .arg(rightToLeft).arg(page).arg(first).arg(then));
                        check(line.length() > 10 && (std::abs(line.dx()) < 0.01) == beside, "the line");
                    }
                }
            }
        }
        return true;
    }

    static bool testAddPageButton()
    {
        for (bool rightToLeft : {false, true}) {
            Fixture f(row(), rightToLeft);
            f.view->setZoomLevel(0.5);
            f.view->setHorizontalScrollFraction(rightToLeft ? 0.0 : 1.0);
            const QRectF last = f.view->pageRect(5);
            const qreal band = f.view->addPageBandHeight() * f.view->zoomLevel();
            check(band > 40, "room for it");
            const qreal side = f.view->documentToViewport(rightToLeft ? last.topLeft() : last.topRight()).x();
            check(rightToLeft ? side >= band - 1 : side <= 800 - band + 1,
                  QStringLiteral("beside the last page: %1").arg(side));
        }
        {
            // A palm on it, while the pen writes
            Fixture f(row());
            CanvasWidget::of(f.view)->resize(400, 400);  // some window systems make the window small
            f.view->setZoomLevel(0.5);
            f.view->setHorizontalScrollFraction(1.0);
            int asked = 0;
            QObject::connect(f.view.get(), &DocumentViewport::addPageRequested, f.view.get(), [&] { ++asked; });
            QWidget* const canvas = CanvasWidget::of(f.view);
            const auto pen = [&](QEvent::Type type) {
                const bool down = type != QEvent::TabletRelease;
                QTabletEvent ev(type, QPointingDevice::primaryPointingDevice(), {100, 300}, canvas->mapToGlobal(QPoint(100, 300)),
                                down ? 0.7 : 0.0, 0, 0, 0.0, 0.0, 0, Qt::NoModifier, Qt::LeftButton,
                                down ? Qt::LeftButton : Qt::NoButton);
                QApplication::sendEvent(canvas, &ev);
            };
            const QPoint button = f.view->addPageButtonRect().center().toPoint();
            Finger finger(f);
            finger.down(button);
            finger.up();
            check(asked == 1, "a finger presses it");
            Finger palm(f);
            palm.down(button);
            pen(QEvent::TabletPress);
            palm.up();
            pen(QEvent::TabletRelease);
            check(asked == 1, "a palm doesn't");
        }
        // One at a time: at the last page only, and never out of sight
        for (bool rightToLeft : {false, true}) {
            for (QSizeF size : {QSizeF(600, 800), QSizeF(800, 600), QSizeF(800, 560), QSizeF(700, 600)}) {
                Fixture f(notebook(6, size), single(), rightToLeft);
                for (qreal zoom : {0.3, 0.6, 1.0, 1.3, 2.0}) {
                    const QString at = QStringLiteral("%1 x %2 at %3").arg(size.width()).arg(size.height()).arg(zoom);
                    f.view->scrollToPage(3);
                    f.view->setZoomLevel(zoom);
                    check(f.view->addPageButtonRect().isEmpty(), at + QStringLiteral(": not before the last page"));
                    f.view->scrollToPage(5);
                    const QRectF rests = f.camera().restingPans(5);
                    f.view->setPanOffset({rests.center().x(), rests.bottom()});
                    const QRectF button = f.view->addPageButtonRect();
                    check(QRectF(0, 0, 800, 600).contains(button), at + QStringLiteral(": in sight"));
                    const QRectF page(f.view->documentToViewport(f.view->pageRect(5).topLeft()),
                                      f.view->documentToViewport(f.view->pageRect(5).bottomRight()));
                    const bool room = page.width() < 700 || page.height() < 500 || page.height() > 601;
                    check(!room || !button.intersects(page), at + QStringLiteral(": beside the page"));
                    check(!room || page.width() > 700 || page.height() > 601
                              || (rightToLeft ? button.right() <= page.left() : button.left() >= page.right()),
                          at + QStringLiteral(": where the next one will be"));
                }
            }
        }
        {
            Fixture f(single());
            f.view->scrollToPage(5);
            QObject::connect(f.view.get(), &DocumentViewport::addPageRequested, f.view.get(), [&] {
                f.doc->addPage();
                f.view->notifyDocumentStructureChanged(6);
            });
            const QPointF at = f.view->addPageButtonRect().center();
            QWidget* canvas = CanvasWidget::of(f.view);
            QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, at.toPoint());
            check(f.view->isGestureActive(), "it slides to the new page");
            f.atRest();
            check(f.doc->pageCount() == 7 && f.page() == 6 && f.centred(), "a new page, and there it is");
            check(!f.view->addPageButtonRect().isEmpty(), "with the button");
        }
        return true;
    }

    /// The button is where the pages are, in every frame of a gesture.
    static bool testAddPageButtonMoves()
    {
        const CpuCanvas cpu;  // to look at the pictures
        for (PageLayout layout : {PageLayout(), row(), single()}) {
            Fixture f(layout);
            f.view->setZoomLevel(0.5);
            f.view->scrollToPage(5);
            f.view->setPanOffset(f.view->pageRect(5).center() - QPointF(800, 600));
            const QRectF button = f.view->addPageButtonRect();
            check(QRectF(0, 0, 800, 600).contains(button), "in sight");
            const QPoint ground = (button.center() + QPointF(13, 0)).toPoint();  // beside the plus
            const auto shown = [&] { return CanvasWidget::of(f.view)->grab().toImage(); };
            const auto colour = [&](const QImage& frame, QPoint at) {
                return frame.pixelColor(at * frame.devicePixelRatio());
            };
            const QColor its = colour(shown(), ground);
            check(its == QColor(60, 60, 60) || its == QColor(220, 220, 220), its.name());

            const QPoint way(layout.flow == Flow::Down ? 0 : 60, layout.flow == Flow::Down ? 60 : 0);
            f.view->beginPanGesture();
            f.view->letPanTurnPages();
            f.view->updatePanGesture(-QPointF(way) / f.view->zoomLevel());
            const QPointF went = (f.view->panOffset() - f.shownPan()) * f.view->zoomLevel();
            const QImage frame = shown();
            check(colour(frame, ground + went.toPoint()) == its && colour(frame, ground) != its,
                  layout.toString() + QStringLiteral(": a picture that is moved"));

            // Drawn live
            const qreal zoom = f.view->zoomLevel();
            const QPointF pan = f.view->panOffset();
            f.camera().showGesture(f.view->m_gesture.view);
            const QPointF live = f.view->addPageButtonRect().center() - button.center();
            check(QLineF(live, went).length() < 1.1, layout.toString() + QStringLiteral(": live"));
            f.camera().setZoom(zoom);
            f.camera().setPan(pan);
            f.view->endPanGesture();
            f.atRest();
        }
        return true;
    }
};
