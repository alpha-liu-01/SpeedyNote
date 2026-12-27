#pragma once

// ============================================================================
// PenToolsTests - soft start, the dot as a cursor, the laser pointer (E4, F7)
// ============================================================================
// Run with: speedynote --test-pen-tools (debug-output builds)
// ============================================================================

#include "CanvasWidget.h"
#include "CpuCanvas.h"
#include "InputSystem.h"
#include "tools/LaserController.h"
#include "tools/PenController.h"
#include "../app/Settings.h"
#include "../app/ToolState.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../layers/VectorLayer.h"

#include <QApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QImage>
#include <QLabel>

#include <functional>
#include <memory>

class PenToolsTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<bool()> fn; };
        const Test tests[] = {
            {"soft start: off, nothing changes", testSoftStartOff},
            {"soft start: a hard landing rises, a light one stays", testSoftStart},
            {"soft start: dots, marker and mouse stay as they are", testSoftStartNotFor},
            {"soft start: the setting reaches open views", testSoftStartSetting},
            {"cursor: a dot of the pen's colour and size", testCursor},
            {"cursor: limits, and an outline for any paper", testCursorLook},
            {"cursor: not on what lies on the canvas", testCursorOnChildren},
            {"cursor: the eraser end, before it touches", testCursorEraserEnd},
            {"laser: glows, and leaves the notebook alone", testLaserLeavesNothing},
            {"laser: stays while the user goes on, then fades", testLaserTime},
            {"laser: one finger draws, two move the page", testLaserFinger},
            {"laser: the pen takes over from a palm", testLaserPalm},
            {"laser: in notebooks that can't be changed", testLaserReadOnly},
            {"laser: another tool, another notebook, hidden", testLaserEnds},
            {"laser: beside the pages, and without end", testLaserLimits},
            {"laser: its colour", testLaserColor},
        };
        int passed = 0;
        int failed = 0;
        const bool soft = Settings::get(Option::softStart);
        for (const Test& t : tests) {
            s_failures = 0;
            Settings::set(Option::softStart, false);
            const bool ok = t.fn() && s_failures == 0;
            InputSystem::answerWith(nullptr);
            qDebug().noquote() << (ok ? "  PASS" : "  FAIL") << t.name;
            ok ? ++passed : ++failed;
        }
        Settings::set(Option::softStart, soft);
        qDebug().noquote() << QStringLiteral("=== Results: %1 passed, %2 failed ===").arg(passed).arg(failed);
        return failed == 0;
    }

private:
    static inline int s_failures = 0;

    static bool check(bool condition, const QString& what)
    {
        if (!condition) {
            ++s_failures;
            qWarning().noquote() << "    check failed:" << what;
        }
        return condition;
    }

    struct Fixture {
        std::unique_ptr<Document> doc;
        CanvasWidget::Owned view;
        InputSystem::Answers answers;

        explicit Fixture(bool edgeless = false)
        {
            doc = Document::createNew(QStringLiteral("PenTools"),
                                      edgeless ? Document::Mode::Edgeless : Document::Mode::Paged);
            if (!edgeless) {
                doc->addPage();
            }
            view = CanvasWidget::createOwned();
            CanvasWidget::of(view)->resize(800, 600);
            view->setDocument(doc.get());
            CanvasWidget::of(view)->show();
            view->setZoomLevel(1.0);
            view->setPanOffset(QPointF(-20, -20));
            view->setTouchGestureMode(TouchGestureMode::Full);
            answers.nowNs = InputSystem::nowNs() + 1000000000;  // past the cooldown for touch
            InputSystem::answerWith(&answers);
        }
        ~Fixture()
        {
            InputSystem::answerWith(nullptr);
            view.reset();
            doc.reset();
        }

        LaserController& laser() { return *view->m_laserTool; }

        void point(PointerEvent::Type type, QPointF at, qreal pressure = 1.0,
                   PointerEvent::Source source = PointerEvent::Stylus)
        {
            PointerEvent pe;
            pe.type = type;
            pe.source = source;
            pe.viewportPos = at;
            pe.pageHit = view->viewportToPage(at);
            pe.pressure = pressure;
            pe.button = Qt::LeftButton;
            pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
            view->handlePointerEvent(pe);
        }
        /// To the right, 5 pixels per point. @return the pressures as they are stored.
        QVector<qreal> stroke(const QVector<qreal>& pressures,
                              PointerEvent::Source source = PointerEvent::Stylus, qreal step = 5.0)
        {
            QPointF at(150, 150);
            for (int i = 0; i < pressures.size(); ++i) {
                point(i == 0 ? PointerEvent::Press : PointerEvent::Move, at + QPointF(i * step, 0),
                      pressures.at(i), source);
            }
            QVector<qreal> stored;
            for (const StrokePoint& p : view->m_penTool->m_currentStroke.points) {
                stored.append(p.pressure);
            }
            point(PointerEvent::Release, at + QPointF((pressures.size() - 1) * step, 0), 0.0, source);
            return stored;
        }

        void line(QPointF from, QPointF to, PointerEvent::Source source = PointerEvent::Stylus)
        {
            point(PointerEvent::Press, from, 1.0, source);
            for (int i = 1; i <= 10; ++i) {
                point(PointerEvent::Move, from + (to - from) * i / 10.0, 1.0, source);
            }
            point(PointerEvent::Release, to, 0.0, source);
        }

        void touch(TouchFrame::Kind kind, const QVector<QPointF>& at)
        {
            answers.nowNs += 16000000;
            TouchFrame frame;
            frame.kind = kind;
            frame.stamp = answers.nowNs / 1000000;
            for (int i = 0; i < at.size(); ++i) {
                const bool lands = kind == TouchFrame::Begin || i >= m_down;
                frame.points.append({i + 1, kind == TouchFrame::End ? TouchFrame::Released
                                         : lands ? TouchFrame::Pressed : TouchFrame::Updated,
                                     at.at(i), 1.0});
            }
            m_down = kind == TouchFrame::End ? 0 : int(at.size());
            view->m_input.touch(frame);
        }
        int m_down = 0;

        void later(qint64 ms)
        {
            answers.nowNs += ms * 1000000;
            laser().tick();
        }
        int overlays()
        {
            OverlayList out;
            for (auto slot : {ToolController::OverlaySlot::BelowSelection,
                              ToolController::OverlaySlot::Selection, ToolController::OverlaySlot::Cursor}) {
                laser().contributeOverlays(out, slot);
            }
            return int(out.size());
        }
        QCursor cursor() const { return CanvasWidget::of(view)->cursor(); }
        qreal cursorSize() const
        {
            const QPixmap p = cursor().pixmap();
            return p.width() / p.devicePixelRatio();
        }
    };

    static bool near(qreal a, qreal b, qreal by = 1e-6) { return qAbs(a - b) <= by; }

    static QString text(const QVector<qreal>& values)
    {
        QStringList out;
        for (qreal v : values) out << QString::number(v, 'f', 2);
        return out.join(QLatin1Char(' '));
    }

    // ===== Soft start =====

    static bool testSoftStartOff()
    {
        for (bool edgeless : {false, true}) {
            Fixture f(edgeless);
            f.view->setCurrentTool(ToolType::Pen);
            const QVector<qreal> given{0.9, 0.2, 1.0, 0.8, 0.5, 0.6, 0.7, 0.4};
            check(f.stroke(given) == given, "as the pen reports them");
            // Closer than 1.5 pixels: one point with the highest pressure
            const QVector<qreal> slow = f.stroke({0.2, 0.9, 0.4}, PointerEvent::Stylus, 0.4);
            check(slow == QVector<qreal>{0.9}, "peak of what is left out: " + text(slow));
        }
        return true;
    }

    static bool testSoftStart()
    {
        for (bool edgeless : {false, true}) {
            Fixture f(edgeless);
            f.view->setCurrentTool(ToolType::Pen);
            f.view->m_penTool->setSoftStart(true);
            const QVector<qreal> hard = f.stroke(QVector<qreal>(10, 0.9));
            check(near(hard.at(0), 0.3), "begins thin: " + text(hard));
            for (int i = 1; i < 6; ++i) {
                check(hard.at(i) > hard.at(i - 1) && hard.at(i) <= 0.9, "rises: " + text(hard));
            }
            check(near(hard.at(6), 0.9) && near(hard.at(9), 0.9), "and is itself then: " + text(hard));

            const QVector<qreal> light{0.1, 0.2, 0.35, 0.4, 0.45, 0.5, 0.5, 0.3};
            check(f.stroke(light) == light, "a light landing doesn't change");

            // It lands hard and only then moves
            QVector<qreal> rest;
            f.point(PointerEvent::Press, QPointF(150, 300), 0.9);
            f.point(PointerEvent::Move, QPointF(150.5, 300), 1.0);
            f.point(PointerEvent::Move, QPointF(160, 300), 1.0);
            f.point(PointerEvent::Move, QPointF(160.5, 300), 1.0);
            for (const StrokePoint& p : f.view->m_penTool->m_currentStroke.points) rest.append(p.pressure);
            f.point(PointerEvent::Release, QPointF(160.5, 300), 0.0);
            check(rest.size() == 2 && near(rest.at(0), 0.3) && rest.at(1) < 0.45, "no blob: " + text(rest));

            f.view->setPenThickness(4.0);
            f.view->setPenMinStrokeWidth(2.0);
            check(near(f.stroke(QVector<qreal>(4, 0.9)).at(0), 0.5), "not thinner than the pen may be");
        }
        return true;
    }

    static bool testSoftStartNotFor()
    {
        Fixture f;
        f.view->m_penTool->setSoftStart(true);
        f.view->setCurrentTool(ToolType::Pen);
        check(f.stroke({0.4, 0.8, 0.9}, PointerEvent::Stylus, 0.3) == QVector<qreal>{0.9}, "a dot");
        check(f.stroke(QVector<qreal>(8, 1.0), PointerEvent::Mouse) == QVector<qreal>(8, 1.0), "a mouse");
        f.view->setCurrentTool(ToolType::Marker);
        check(f.stroke(QVector<qreal>(8, 0.8)) == QVector<qreal>(8, 1.0), "a marker");
        return true;
    }

    static bool testSoftStartSetting()
    {
        Fixture f;
        check(!Option::softStart.fallback, "off unless the user wants it");
        f.view->followTools();
        check(!f.view->m_penTool->softStart(), "off");
        Settings::set(Option::softStart, true);
        check(f.view->m_penTool->softStart(), "on at once");
        return true;
    }

    // ===== Cursor =====

    static bool testCursor()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pan);
        f.view->setPenColor(Qt::red);
        f.view->setPenThickness(20.0);
        f.view->setCurrentTool(ToolType::Pen);
        const auto middle = [&] {
            const QImage image = f.cursor().pixmap().toImage();
            return image.pixelColor(image.width() / 2, image.height() / 2);
        };
        check(f.cursor().shape() == Qt::BitmapCursor && middle() == QColor(Qt::red), "the pen's colour");
        check(f.cursorSize() >= 22 && f.cursorSize() <= 26, "and size");
        const QPixmap before = f.cursor().pixmap();
        check(f.cursor().hotSpot() * 2 == QPoint(qRound(f.cursorSize()), qRound(f.cursorSize())), "points with its middle");
        f.view->setZoomLevel(2.0);
        check(f.cursorSize() >= 42 && f.cursorSize() <= 46, "as large as the line, zoomed in");
        f.view->setZoomLevel(1.0);
        f.view->setMarkerColor(QColor(0, 0, 255, 128));
        f.view->setCurrentTool(ToolType::Marker);
        check(middle().blue() > 250 && qAbs(middle().alpha() - 128) < 3, "see-through as the marker");
        f.view->setCurrentTool(ToolType::Eraser);
        check(f.cursor().shape() != Qt::BitmapCursor, "the eraser has its circle");

        // As in the app: what the user picks shows at once
        f.view->followTools();
        f.view->setCurrentTool(ToolType::Pen);
        const QColor picked = f.view->toolChoice()->color(Kit::Pen);
        f.view->toolChoice()->nextColor(Kit::Pen);
        check(middle() == f.view->toolChoice()->color(Kit::Pen) && middle() != picked, "another colour");
        return true;
    }

    static bool testCursorLook()
    {
        DotCursor dot;
        const auto width = [&](qreal diameter) {
            const QImage image = dot.get(Qt::black, diameter, 1.0).pixmap().toImage();
            int black = 0;
            for (int x = 0; x < image.width(); ++x) {
                const QColor c = image.pixelColor(x, image.height() / 2);
                black += c.alpha() > 200 && c.lightness() < 60;
            }
            return black;
        };
        check(width(0.5) >= 3 && width(0.5) <= 5, "a fine pen can still be seen");
        check(width(10) >= 9 && width(10) <= 11, "size");
        check(width(5000) <= 128 && width(5000) >= 125, "no larger than a cursor can be");

        const auto seenOn = [&](const QColor& color, const QColor& paper) {
            const QPixmap picture = dot.get(color, 8, 1.0).pixmap();
            QImage image(picture.size(), QImage::Format_RGB32);
            image.fill(paper);
            QPainter(&image).drawPixmap(0, 0, picture);
            int far = 0;
            for (int x = 0; x < image.width(); ++x) {
                far = qMax(far, qAbs(qGray(image.pixel(x, image.height() / 2)) - qGray(paper.rgb())));
            }
            return far;
        };
        check(seenOn(Qt::black, Qt::black) > 60 && seenOn(Qt::white, Qt::white) > 60
                  && seenOn(Qt::black, Qt::white) > 60 && seenOn(Qt::red, Qt::red) > 60, "on any paper");
        const qint64 key = dot.get(Qt::red, 8, 1.0).pixmap().cacheKey();
        check(dot.get(Qt::red, 8.1, 1.0).pixmap().cacheKey() == key, "made once");
        return true;
    }

    static bool testCursorOnChildren()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        f.view->refreshCursor();
        QLabel* bar = new QLabel(CanvasWidget::of(f.view));
        check(bar->cursor().shape() == Qt::ArrowCursor, "an arrow over a bar");
        bar->setCursor(Qt::IBeamCursor);
        check(bar->cursor().shape() == Qt::IBeamCursor, "unless it wants another one");
        return true;
    }

    /// Turned around, the pen is an eraser: its circle, not the dot of the pen.
    static bool testCursorEraserEnd()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Pen);
        const auto circle = [&f] {
            OverlayList out;
            f.view->m_eraserTool->contributeOverlays(out, ToolController::OverlaySlot::Cursor);
            return !out.isEmpty();
        };
        const auto dot = [&f] { return !f.view->m_cursor.pixmap().isNull(); };
        f.view->onTabletHover(QPointF(200, 200), false);
        check(dot() && !circle(), "the tip has the dot");
        f.view->onTabletHover(QPointF(210, 200), true);
        check(!dot() && circle(), "the eraser end has the circle");
        f.view->onMouseHover(QPointF(210, 200));
        check(circle(), "also if the pen is a mouse at the same time");
        f.point(PointerEvent::Press, QPointF(210, 200));
        check(!circle(), "what counts is the end that touches");
        f.point(PointerEvent::Release, QPointF(210, 200));
        f.view->onTabletHover(QPointF(220, 200), false);
        check(dot() && !circle(), "turned back");
        f.view->onTabletHover(QPointF(220, 200), true);
        f.view->setHovered(false);
        check(dot() && !circle(), "gone with the pen");

        // Android: only the system knows, and hovering is the mouse's
        f.view->m_tabletHoverTimer->stop();
        f.answers.penIsEraser = true;
        f.view->onMouseHover(QPointF(230, 200));
        check(!dot() && circle(), "on Android");
        QElapsedTimer waiting;
        for (waiting.start(); circle() && waiting.elapsed() < 2000;) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
        check(dot() && !circle(), "gone when nothing more comes");
        f.view->onMouseHover(QPointF(235, 200));
        check(!dot() && circle(), "there again");
        f.answers.penIsEraser = false;
        f.view->onMouseHover(QPointF(240, 200));
        check(dot() && !circle(), "and back");
        return true;
    }

    // ===== Laser =====

    static bool testLaserLeavesNothing()
    {
        const CpuCanvas cpu;  // to look at the pictures (the golden scene "laser" has the GPU's)
        Fixture f;
        f.view->setCurrentTool(ToolType::Laser);
        f.doc->modified = false;
        check(f.overlays() == 0 && !f.laser().m_timer.isActive(), "nothing to draw before");
        const QImage before = CanvasWidget::of(f.view)->grab().toImage();
        f.line(QPointF(200, 200), QPointF(400, 200));
        check(f.overlays() > 0 && f.laser().glows(), "it glows");
        const QImage glowing = CanvasWidget::of(f.view)->grab().toImage();
        if (const QString out = qEnvironmentVariable("SPEEDYNOTE_LASER_PICTURE"); !out.isEmpty()) {
            glowing.save(out);
        }
        const qreal dpr = glowing.devicePixelRatio();
        const QColor edge = glowing.pixelColor((QPointF(300, 201) * dpr).toPoint());
        check(edge.red() > 200 && edge.green() < 120, "red: " + edge.name());
        check(f.doc->page(0)->activeLayer()->strokeCount() == 0 && !f.doc->modified && !f.view->canUndo(),
              "the notebook knows nothing of it");
        f.later(1499);
        f.later(1000);
        check(f.overlays() == 0 && !f.laser().glows() && !f.laser().m_timer.isActive(), "nothing to draw after");
        check(CanvasWidget::of(f.view)->grab().toImage() == before, "and nothing is left on the page");
        return true;
    }

    static bool testLaserTime()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Laser);
        f.line(QPointF(200, 200), QPointF(400, 200));
        f.later(1400);
        f.line(QPointF(200, 300), QPointF(400, 300));
        f.later(1400);
        check(f.laser().m_lines.size() == 2 && f.laser().m_strength == 1.0, "the first line stays with the second");
        f.point(PointerEvent::Press, QPointF(200, 400));
        f.later(60000);
        check(f.laser().m_lines.size() == 3 && !f.laser().m_timer.isActive(), "as long as it is held");
        f.point(PointerEvent::Release, QPointF(200, 400));
        f.later(1700);
        const qreal strength = f.laser().m_strength;
        check(strength > 0.3 && strength < 0.7, QStringLiteral("it fades: %1").arg(strength));
        f.point(PointerEvent::Press, QPointF(300, 400));
        check(f.laser().m_strength == 1.0 && f.laser().m_lines.size() == 4, "caught, all of it is back");
        f.point(PointerEvent::Release, QPointF(300, 400));
        f.later(1950);
        check(!f.laser().glows(), "gone");
        return true;
    }

    static bool testLaserFinger()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Laser);
        const QPointF pan = f.view->panOffset();
        f.touch(TouchFrame::Begin, {QPointF(300, 300)});
        for (int i = 1; i <= 10; ++i) {
            f.touch(TouchFrame::Update, {QPointF(300, 300 + 10 * i)});
        }
        f.touch(TouchFrame::End, {QPointF(300, 400)});
        check(f.laser().m_lines.size() == 1 && f.view->panOffset() == pan && !f.view->isGestureActive(),
              "one finger draws, the page stays");
        check(!f.view->m_input.pointerActive(), "and it is over");

        f.touch(TouchFrame::Begin, {QPointF(300, 300)});
        f.touch(TouchFrame::Update, {QPointF(302, 303)});
        f.touch(TouchFrame::Update, {QPointF(302, 303), QPointF(400, 303)});
        check(f.laser().m_lines.size() == 1 && !f.view->m_input.pointerActive(),
              "the first of two fingers leaves nothing behind");
        for (int i = 1; i <= 10; ++i) {
            f.touch(TouchFrame::Update, {QPointF(302, 303 - 10 * i), QPointF(400, 303 - 10 * i)});
        }
        f.touch(TouchFrame::End, {QPointF(302, 203), QPointF(400, 203)});
        f.view->stopCoasting();
        check(f.view->panOffset().y() > pan.y() + 50, "two move the page");

        f.view->setCurrentTool(ToolType::Pen);
        const qreal before = f.view->panOffset().y();
        f.touch(TouchFrame::Begin, {QPointF(300, 400)});
        for (int i = 1; i <= 10; ++i) {
            f.touch(TouchFrame::Update, {QPointF(300, 400 - 10 * i)});
        }
        f.touch(TouchFrame::End, {QPointF(300, 300)});
        f.view->stopCoasting();
        check(f.view->panOffset().y() > before + 50, "with the pen one moves it as always");
        return true;
    }

    static bool testLaserPalm()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        Fixture f;
        f.view->setCurrentTool(ToolType::Laser);
        f.touch(TouchFrame::Begin, {QPointF(500, 400)});
        check(f.laser().m_lines.size() == 1, "a palm lands first");
        const QPointF at(300, 300);
        QTabletEvent press(QEvent::TabletPress, QPointingDevice::primaryPointingDevice(), at,
                           CanvasWidget::of(f.view)->mapToGlobal(at.toPoint()), 0.7, 0, 0, 0.0, 0.0, 0,
                           Qt::NoModifier, Qt::LeftButton, Qt::LeftButton);
        QApplication::sendEvent(CanvasWidget::of(f.view), &press);
        f.touch(TouchFrame::Update, {QPointF(505, 420)});
        check(f.laser().m_lines.size() == 1 && f.laser().m_lines.first().points.size() == 1
                  && QLineF(f.view->documentToViewport(f.laser().m_origin
                                                       + f.laser().m_lines.first().points.first().pos), at).length() < 1.0,
              "then only the pen draws");
        QTabletEvent release(QEvent::TabletRelease, QPointingDevice::primaryPointingDevice(), at,
                             CanvasWidget::of(f.view)->mapToGlobal(at.toPoint()), 0.0, 0, 0, 0.0, 0.0, 0,
                             Qt::NoModifier, Qt::LeftButton, Qt::NoButton);
        QApplication::sendEvent(CanvasWidget::of(f.view), &release);
        check(!f.view->m_input.pointerActive() && !f.laser().m_pressed, "and it ends with the pen");
#endif
        return true;
    }

    static bool testLaserReadOnly()
    {
        Fixture f;
        f.doc->m_readOnly = Document::ReadOnly::NewerVersion;
        f.view->setCurrentTool(ToolType::Pen);
        check(f.view->currentTool() == ToolType::Pan, "no pen here");
        f.view->setCurrentTool(ToolType::Laser);
        check(f.view->currentTool() == ToolType::Laser, "but the laser pointer");
        f.line(QPointF(200, 200), QPointF(400, 200));
        check(f.laser().glows(), "works");
        return true;
    }

    static bool testLaserEnds()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Laser);
        f.point(PointerEvent::Press, QPointF(200, 200));
        f.point(PointerEvent::Move, QPointF(300, 200));
        f.view->setCurrentTool(ToolType::Pen);  // a key that was held is let go
        f.point(PointerEvent::Move, QPointF(400, 200));
        f.point(PointerEvent::Release, QPointF(400, 200));
        check(f.laser().glows() && f.laser().m_lines.first().points.size() < 25, "it stays, but nothing is added");
        check(f.doc->page(0)->activeLayer()->strokeCount() == 0, "nor does the pen draw");
        f.later(2000);
        check(!f.laser().glows(), "and fades as always");

        f.view->setCurrentTool(ToolType::Laser);
        f.line(QPointF(200, 200), QPointF(400, 200));
        CanvasWidget::of(f.view)->hide();
        check(!f.laser().glows() && !f.laser().m_timer.isActive(), "gone from a hidden view");
        CanvasWidget::of(f.view)->show();
        f.line(QPointF(200, 200), QPointF(400, 200));
        const auto other = Document::createNew(QStringLiteral("Other"));
        f.view->setDocument(other.get());
        check(!f.laser().glows(), "and from another notebook");
        f.view->setDocument(f.doc.get());
        return true;
    }

    static bool testLaserLimits()
    {
        Fixture f;
        f.view->setCurrentTool(ToolType::Laser);
        f.view->setPanOffset(QPointF(-200, -20));
        f.line(QPointF(40, 200), QPointF(150, 200));
        check(f.laser().m_lines.size() == 1 && f.view->panOffset() == QPointF(-200, -20),
              "beside the page it draws too");
        for (int n = 0; n < 400; ++n) {
            f.line(QPointF(200, 100 + n % 300), QPointF(500, 100 + n % 300));
        }
        int points = 0;
        for (const VectorStroke& line : f.laser().m_lines) points += int(line.points.size());
        check(points == f.laser().m_points && points <= LaserController::kMostPoints && points > 3000,
              QStringLiteral("the oldest go: %1 points, counted %2").arg(points).arg(f.laser().m_points));
        // One that never ends
        f.point(PointerEvent::Press, QPointF(300, 300));
        for (int i = 0; i < 9000; ++i) {
            f.point(PointerEvent::Move, QPointF(300 + 100 * (i % 2), 300 + i % 50));
        }
        check(f.laser().m_points <= LaserController::kMostPoints && f.laser().m_lines.size() == 1,
              QStringLiteral("also of a single line: %1").arg(f.laser().m_points));
        f.point(PointerEvent::Release, QPointF(300, 300));
        return true;
    }

    static bool testLaserColor()
    {
        Fixture f;
        f.view->followTools();
        f.view->setCurrentTool(ToolType::Laser);
        ToolState& tools = ToolState::instance();
        const QList<QColor> colors = tools.colors(Kit::Laser);
        check(colors.size() == 3 && colors.first().red() > 200 && colors.first().green() < 80, "red first");
        const int picked = f.view->toolChoice()->colorIndex(Kit::Laser);
        f.view->toolChoice()->nextColor(Kit::Laser);
        check(f.laser().color() == f.view->toolChoice()->color(Kit::Laser) && f.laser().color().alpha() == 255
                  && f.laser().color() == colors.at((picked + 1) % 3), "the picked one");
        const int now = f.view->toolChoice()->colorIndex(Kit::Laser);
        tools.setColor(Kit::Laser, now, QColor(1, 2, 3));
        check(f.laser().color() == QColor(1, 2, 3), "changed by the user");
        tools.setColor(Kit::Laser, now, colors.at(now));
        f.view->toolChoice()->pickColor(Kit::Laser, picked);
        check(ToolState::kitFor(ToolType::Laser, EraserMode::Normal) == Kit::Laser, "for the shortcut");
        return true;
    }
};
