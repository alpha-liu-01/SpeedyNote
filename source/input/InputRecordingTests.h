#pragma once

// ============================================================================
// InputRecordingTests - recorded gestures give what they gave before (alpha3)
// ============================================================================
// Run with: speedynote --test-input-recordings (debug-output builds)
//
// tests/input holds gestures recorded on real devices, with what the view did.
// If something changes on purpose: speedynote --play-input tests/input --accept
// ============================================================================

#include "InputStage.h"
#include "../core/DocumentViewport.h"

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QPointingDevice>
#include <QTabletEvent>
#include <QTest>

#include <functional>

class InputRecordingTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<void()> fn; };
        const Test tests[] = {
            {"a recording survives being saved", testText},
            {"what is no recording is refused", testBadText},
            {"playing gives what happened live", testLive},
            {"a finger held still: the gesture ends after three seconds", testHeld},
            {"Android: a finger that Qt loses", testAndroid},
            {"Android: a finger that lands during an event", testSameFingers},
            {"iOS: the second finger begins anew", testIos},
            {"one finger lifts as another lands: the page stays", testChange},
            {"two fingers: moving the page is no zoom", testTwoFingers},
            {"Android: its positions include the status bar", testStatusBar},
            {"iOS: three fingers of which Qt knows one", testThree},
            {"a palm while the pen writes", testPalm},
            {"macOS: a crooked scroll stays straight", testMac},
            {"Android: the eraser end", testEraser},
            {"the player notices differences", testDifferences},
            {"recordings from devices", testDevices},
        };
        int failed = 0;
        for (const Test& t : tests) {
            s_failures = 0;
            t.fn();
            qDebug().noquote() << (s_failures == 0 ? "  PASS" : "  FAIL") << t.name;
            failed += s_failures > 0;
        }
        qDebug().noquote() << QStringLiteral("=== Results: %1 failed ===").arg(failed);
        return failed == 0;
    }

private:
    using Step = InputRecording::Step;
    using Platform = InputSystem::Platform;
    static inline int s_failures = 0;

    static void check(bool condition, const QString& what)
    {
        if (!condition) {
            ++s_failures;
            qWarning().noquote() << "    check failed:" << what;
        }
    }

    static InputRecording empty(Platform platform)
    {
        InputRecording r;
        r.device = QStringLiteral("made up");
        r.gesture = QStringLiteral("test");
        r.platform = platform;
        r.viewSize = QSize(800, 600);
        r.startPan = QPointF(0, 1500);
        return r;
    }
    struct Finger { int id; TouchFrame::State state; QPointF pos; };
    static Step touch(qreal ms, TouchFrame::Kind kind, const QVector<Finger>& fingers)
    {
        Step step;
        step.kind = Step::Touch;
        step.ns = qRound64(ms * 1.0e6);
        step.touch.kind = kind;
        step.touch.stamp = 1000 + qRound64(ms);
        for (const Finger& f : fingers) step.touch.points.append({f.id, f.state, f.pos, 0.5});
        return step;
    }
    static Step native(Step step, int count, QPointF first, QPointF second)
    {
        step.fingers = {count, 3, first, second, count >= 2};
        return step;
    }
    static Step note(qreal ms, const char* text)
    {
        Step step;
        step.ns = qRound64(ms * 1.0e6);
        step.text = QLatin1String(text);
        return step;
    }
    /// The view after the last step: "rest", "pan", ... and where.
    static QStringList lastView(const InputRecording& r)
    {
        QStringList view;
        for (const Step& step : r.steps) {
            for (const QString& result : step.results) {
                if (result.startsWith(QLatin1String("view "))) view = result.split(QLatin1Char(' '));
            }
        }
        return view.size() == 5 ? view : QStringList{QString(), QString(), QString(), QString(), QString()};
    }
    static qreal zoomOf(const InputRecording& r) { return lastView(r)[4].toDouble(); }

    static void testText()
    {
        InputRecording r = empty(Platform::Android);
        r.steps << native(touch(1.25, TouchFrame::Begin, {{3, TouchFrame::Pressed, {10.5, -2.125}},
                                                          {4, TouchFrame::Stationary, {700, 1}}}),
                          2, {10, 11}, {12.5, 13});
        r.steps << native(touch(2, TouchFrame::Cancel, {}), 1, {}, {});
        r.steps.last().touch.touchpad = true;
        r.steps.last().results = {QStringLiteral("tool"), QStringLiteral("view rest 1.000 2.000 1.000000")};
        Step s;
        s.kind = Step::Pen;
        s.ns = 3000000;
        s.type = QEvent::TabletRelease;
        s.pos = QPointF(1.5, 2.5);
        s.button = 1;
        s.buttons = 2;
        s.modifiers = int(Qt::ShiftModifier);
        s.pressure = 0.512;
        s.tilt = QPointF(-10, 20.5);
        s.rotation = 45;
        s.eraserTip = s.penIsEraser = true;
        r.steps << s;
        s = Step();
        s.kind = Step::Mouse;
        s.type = QEvent::MouseMove;
        s.pos = QPointF(5, 6);
        s.source = int(Qt::MouseEventSynthesizedByQt);
        s.finger = true;
        r.steps << s;
        s = Step();
        s.kind = Step::Wheel;
        s.angle = QPoint(0, -120);
        s.pixels = QPoint(3, -4);
        s.phase = int(Qt::ScrollMomentum);
        r.steps << s;
        s = Step();
        s.kind = Step::Pinch;
        s.type = int(Qt::ZoomNativeGesture);
        s.value = -0.0123;
        r.steps << s;
        s = Step();
        s.kind = Step::Key;
        s.type = QEvent::KeyRelease;
        s.key = Qt::Key_Control;
        s.repeated = true;
        r.steps << s << note(9, "cooldown");
        s = Step();
        s.kind = Step::Resize;
        s.size = QSize(300, 400);
        r.steps << s;

        InputRecording back;
        QString error;
        const QByteArray text = r.toText();
        check(InputRecording::fromText(text, &back, &error), QStringLiteral("it can be read: ") + error);
        check(back.toText() == text, QStringLiteral("nothing is lost:\n") + QString::fromUtf8(back.toText()));
        check(back.steps.size() == r.steps.size(), "as many steps");
        if (back.steps.size() != r.steps.size()) return;
        const Step& pen = back.steps[2];
        check(pen.type == QEvent::TabletRelease && pen.pressure == 0.512 && pen.tilt == QPointF(-10, 20.5)
                  && pen.eraserTip && pen.penIsEraser && pen.modifiers == int(Qt::ShiftModifier),
              "the pen's fields");
        check(back.steps[0].touch.points[0].pos == QPointF(10.5, -2.125)
                  && back.steps[0].touch.points[1].state == TouchFrame::Stationary
                  && back.steps[0].fingers.second == QPointF(12.5, 13) && back.steps[0].fingers.positions,
              "the fingers' fields");
        check(back.steps[1].touch.touchpad && !back.steps[1].fingers.positions
                  && back.steps[1].results.size() == 2, "a frame without fingers");
        check(back.steps[4].phase == int(Qt::ScrollMomentum) && back.steps[4].pixels == QPoint(3, -4),
              "the wheel's fields");
        check(back.steps[6].type == QEvent::KeyRelease && back.steps[8].size == QSize(300, 400), "key, resize");
    }

    static void testBadText()
    {
        const QByteArray good = empty(Platform::Other).toText();
        const QByteArray bad[] = {
            "", "hello\n", "speedynote-input 2\n" + good.mid(good.indexOf('\n') + 1),
            good + "1 touch sideways\n", good + "1 touch begin 1:pressed:3\n", good + "x touch begin\n",
            good + "1 pen press here p=1\n", good + "= view rest 0 0 1\n",
            "speedynote-input 1\nplatform other\n",
        };
        for (const QByteArray& text : bad) {
            InputRecording r;
            QString error;
            check(!InputRecording::fromText(text, &r, &error) && !error.isEmpty(),
                  QStringLiteral("refused: ") + QString::fromUtf8(text.right(30)));
        }
        InputRecording r;
        QString error;
        check(InputRecording::fromText(good, &r, &error), "while the plain one is read");
    }

    /// With Qt's own events and in real time, then from the recording.
    static void testLive()
    {
        InputRecording live;
        {
            InputStage stage;
            DocumentViewport& view = stage.view();
            CanvasWidget::of(view).resize(800, 600);
            CanvasWidget::of(view).show();
            (void)QTest::qWaitForWindowExposed(CanvasWidget::of(&view));
            stage.settle(QPointF(0, 1500), 1.0);
            InputTape tape(stage);
            tape.start(InputSystem::nowNs());
            std::unique_ptr<QPointingDevice> device(QTest::createTouchDevice());
            const auto fingers = [&] { return QTest::touchEvent(CanvasWidget::of(&view), device.get()); };

            // Drag, and stop before lifting: no coasting, whose way depends on the frames
            fingers().press(0, QPoint(400, 400), CanvasWidget::of(&view));
            for (int i = 1; i <= 10; ++i) {
                QTest::qWait(5);
                fingers().move(0, QPoint(400 - i, 400 - 9 * i), CanvasWidget::of(&view));
            }
            QTest::qWait(120);
            fingers().release(0, QPoint(390, 310), CanvasWidget::of(&view));
            // Two fingers, one after the other, and one stays longer. (Not stationary():
            // QTest says of such a finger that it is at -2, -2.)
            fingers().press(0, QPoint(300, 300), CanvasWidget::of(&view));
            QTest::qWait(5);
            fingers().move(0, QPoint(300, 300), CanvasWidget::of(&view)).press(1, QPoint(500, 300), CanvasWidget::of(&view));
            for (int i = 1; i <= 10; ++i) {
                QTest::qWait(5);
                fingers().move(0, QPoint(300 - 8 * i, 300), CanvasWidget::of(&view)).move(1, QPoint(500 + 8 * i, 300 + i), CanvasWidget::of(&view));
            }
            fingers().release(0, QPoint(220, 300), CanvasWidget::of(&view)).move(1, QPoint(580, 310), CanvasWidget::of(&view));
            fingers().move(1, QPoint(560, 330), CanvasWidget::of(&view));
            QTest::qWait(120);
            fingers().release(1, QPoint(560, 330), CanvasWidget::of(&view));
            // The pen
            const auto pen = [&view](QEvent::Type type, QPointF pos, qreal pressure) {
                QTabletEvent ev(type, QPointingDevice::primaryPointingDevice(), pos, CanvasWidget::of(view).mapToGlobal(pos),
                                pressure, 0, 0, 0, 0, 0, Qt::NoModifier,
                                type == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton,
                                type == QEvent::TabletRelease ? Qt::NoButton : Qt::LeftButton);
                QApplication::sendEvent(CanvasWidget::of(&view), &ev);
            };
            pen(QEvent::TabletPress, QPointF(300.25, 200), 0.25);
            pen(QEvent::TabletMove, QPointF(310, 210.5), 0.75);
            pen(QEvent::TabletRelease, QPointF(311, 211), 0.0);
            tape.end();
            live = tape.recording();
        }
        int tools = 0;
        for (const Step& step : live.steps) tools += step.results.contains(QStringLiteral("tool"));
        check(tools == 3, QStringLiteral("the tool got the pen: %1").arg(tools));
        check(zoomOf(live) > 1.2, QStringLiteral("it did zoom: %1").arg(zoomOf(live)));

        // By way of the file, whose numbers have three decimals
        InputRecording read;
        QString error;
        check(InputRecording::fromText(live.toText(), &read, &error), error);
        const InputPlayer::Comparison c = InputPlayer::compare(live, InputPlayer::play(read));
        check(c.steps > 30 && c.same(), c.summary());
        const InputPlayer::Comparison again =
            InputPlayer::compare(InputPlayer::play(read), InputPlayer::play(read), 0.0);
        check(again.same(), QStringLiteral("and always the same: ") + again.summary());
    }

    static void testHeld()
    {
        InputRecording r = empty(Platform::Other);
        r.steps << touch(0, TouchFrame::Begin, {{1, TouchFrame::Pressed, {400, 400}}})
                << touch(10, TouchFrame::Update, {{1, TouchFrame::Updated, {400, 300}}})
                << note(2900, "look");
        check(lastView(InputPlayer::play(r))[1] == QLatin1String("pan"), "not yet over");
        r.steps << note(3100, "look");
        const QStringList view = lastView(InputPlayer::play(r));
        check(view[1] == QLatin1String("rest") && view[3].toDouble() == 1600.0,
              QStringLiteral("over, and it stays there: ") + view.join(QLatin1Char(' ')));
    }

    /// Two fingers go apart, but Qt only tells of one.
    static InputRecording lostFinger(Platform platform)
    {
        InputRecording r = empty(platform);
        for (int i = 0; i <= 10; ++i) {
            const QPointF a(350 - 10 * i, 300);
            const QPointF b(450 + 10 * i, 300);
            const Step step = touch(8 * i, i == 0 ? TouchFrame::Begin : TouchFrame::Update,
                                    {{1, i == 0 ? TouchFrame::Pressed : TouchFrame::Updated, a}});
            r.steps << native(step, 2, a, b);
        }
        return r;
    }

    static void testAndroid()
    {
        InputRecording r = lostFinger(Platform::Android);
        check(zoomOf(InputPlayer::play(r)) > 1.5, "Android's own count makes it a zoom");
        // An end that Qt made up: the zoom goes on
        r.steps << native(touch(90, TouchFrame::End, {{1, TouchFrame::Released, {250, 300}}}), 2,
                          {250, 300}, {550, 300});
        check(lastView(InputPlayer::play(r))[1] == QLatin1String("zoom"), "a made up end is ignored");
        r.steps << native(touch(100, TouchFrame::End, {{1, TouchFrame::Released, {250, 300}}}), 0, {}, {});
        check(lastView(InputPlayer::play(r))[1] == QLatin1String("rest"), "the real one isn't");
        // What Android knows is old: Qt is right
        InputRecording old = lostFinger(Platform::Android);
        for (Step& step : old.steps) step.fingers.ageMs = 150;
        check(zoomOf(InputPlayer::play(old)) == 1.0, "an old count is not believed");
    }

    /// Android counts on another thread: the second finger can land while an event
    /// is dealt with. The recording must say what SpeedyNote went by.
    static void testSameFingers()
    {
        InputSystem::Answers answers;
        answers.platform = Platform::Android;
        answers.fingers = {1, 0, {}, {}, false};
        InputSystem::answerWith(&answers);
        {
            InputStage stage;
            InputTape tape(stage);
            tape.start(0);
            TouchFrame frame;
            frame.points = {{1, TouchFrame::Pressed, QPointF(100, 100), 0.5}};
            static_cast<InputTrace&>(tape).touch(frame);
            answers.fingers = {2, 0, QPointF(100, 100), QPointF(300, 100), true};
            QPointF a, b;
            check(InputSystem::fingers().count == 1 && !InputSystem::fingerPositions(stage.view().host(), a, b),
                  "during an event the fingers are those in the recording");
            static_cast<InputTrace&>(tape).handled();
            check(InputSystem::fingers().count == 2 && InputSystem::fingerPositions(stage.view().host(), a, b),
                  "after it the system is asked again");
        }
        InputSystem::answerWith(nullptr);
    }

    static void testIos()
    {
        const auto play = [](Platform platform) {
            InputRecording r = empty(platform);
            r.steps << native(touch(0, TouchFrame::Begin, {{1, TouchFrame::Pressed, {300, 300}}}), 1, {}, {})
                    << native(touch(10, TouchFrame::Update, {{1, TouchFrame::Updated, {300, 280}}}), 1, {}, {})
                    // Both: Qt tells of two in the event, but calls it a beginning
                    << native(touch(20, TouchFrame::Begin, {{2, TouchFrame::Pressed, {500, 280}},
                                                            {1, TouchFrame::Updated, {300, 280}}}),
                              2, {300, 280}, {500, 280})
                    << native(touch(30, TouchFrame::Update, {{1, TouchFrame::Updated, {200, 280}}}),
                              2, {200, 280}, {600, 280});
            const InputRecording played = InputPlayer::play(r);
            return played.steps[2].results.join(QLatin1Char(';'));
        };
        check(play(Platform::IOS).startsWith(QLatin1String("view zoom")), "it becomes a zoom");
    }

    static QPointF panOf(const InputRecording& r)
    {
        const QStringList view = lastView(r);
        return QPointF(view[2].toDouble(), view[3].toDouble());
    }

    static void testChange()
    {
        InputRecording r = empty(Platform::Other);
        r.steps << touch(0, TouchFrame::Begin, {{1, TouchFrame::Pressed, {300, 300}}})
                << touch(50, TouchFrame::Update, {{1, TouchFrame::Released, {300, 300}},
                                                  {2, TouchFrame::Pressed, {500, 400}}})
                << touch(60, TouchFrame::Update, {{2, TouchFrame::Updated, {500, 390}}});
        const QPointF pan = panOf(InputPlayer::play(r));
        check(pan == r.startPan + QPointF(0, 10), QStringLiteral("it moves with the new one only: %1").arg(pan.y()));
        // The same with one of two
        r.steps.resize(1);
        r.steps << touch(50, TouchFrame::Update, {{1, TouchFrame::Stationary, {300, 300}},
                                                  {2, TouchFrame::Pressed, {500, 300}}})
                << touch(60, TouchFrame::Update, {{1, TouchFrame::Released, {300, 300}},
                                                  {2, TouchFrame::Stationary, {500, 300}},
                                                  {3, TouchFrame::Pressed, {600, 500}}});
        const InputRecording two = InputPlayer::play(r);
        check(zoomOf(two) == r.startZoom && panOf(two) == r.startPan, "two of three: it stays as well");
    }

    /// Two fingers, an event every 10 ms: at each one the middle and the distance between them.
    static InputRecording twoFingers(int events, const std::function<QPair<QPointF, qreal>(int)>& at)
    {
        InputRecording r = empty(Platform::Other);
        for (int i = 0; i < events; ++i) {
            const auto [middle, distance] = at(i);
            const auto state = i == 0 ? TouchFrame::Pressed : TouchFrame::Updated;
            const QPointF half(distance / 2, 0);
            r.steps << touch(i * 10, i == 0 ? TouchFrame::Begin : TouchFrame::Update,
                             {{1, state, middle - half}, {2, state, middle + half}});
        }
        return InputPlayer::play(r);
    }
    static void testTwoFingers()
    {
        // The hand wanders about, and the fingers come and go by a third meanwhile
        const auto wander = [](int i) {
            return QPair(QPointF(400 + 250 * std::sin(i / 20.0), 300 + 120 * std::sin(i / 13.0)),
                         110.0 + 25 * std::sin(i / 35.0));
        };
        check(zoomOf(twoFingers(400, wander)) == 1.0, "moving, for long and in all directions");
        // Slowly, so that nothing is quick enough to be clear
        const auto slowly = [](int i) { return QPair(QPointF(200 + i, 300), 110.0 + 0.1 * i); };
        check(zoomOf(twoFingers(400, slowly)) == 1.0, "slowly");

        // Turning back, the hand is where it was a moment ago, and the fingers spread just then
        const auto back = [](int i) {
            const int off = std::abs(i - 50);
            return QPair(QPointF(200 + 4 * off, 300), 115.0 + 40 * qBound(0.0, (i - 38) / 24.0, 1.0));
        };
        check(zoomOf(twoFingers(100, back)) == 1.0, "and turning back");

        const auto apart = [](int i) { return QPair(QPointF(400, 300), 110.0 + 3 * i); };
        const qreal zoomed = zoomOf(twoFingers(60, apart));
        check(zoomed > 2.0, QStringLiteral("fingers that spread zoom: %1").arg(zoomed));
        const auto oneRests = [](int i) { return QPair(QPointF(400 + 1.5 * i, 300), 110.0 + 3 * i); };
        check(zoomOf(twoFingers(60, oneRests)) > 2.0, "also if one of them rests");
        const auto together = [](int i) { return QPair(QPointF(400, 300), 350.0 - 3 * i); };
        check(zoomOf(twoFingers(80, together)) < 0.5, "and together");
        const auto bitByBit = [](int i) { return QPair(QPointF(400, 300), 110.0 + 0.2 * i); };
        check(zoomOf(twoFingers(300, bitByBit)) > 1.2, "however slowly");

        const auto thenZoom = [&](int i) {
            const auto [middle, distance] = wander(std::min(i, 100));
            return QPair(middle, distance + 3 * std::max(0, i - 100));
        };
        check(zoomOf(twoFingers(100, thenZoom)) == 1.0, "first moving");
        check(zoomOf(twoFingers(160, thenZoom)) > 1.8, "then zooming, without lifting them");

        // A finger that lands at the edge is somewhere else at first
        const auto landing = [](int i) { return QPair(QPointF(400 + 5 * i, 300), i == 0 ? 102.0 : 115.0); };
        check(zoomOf(twoFingers(60, landing)) == 1.0, "the first position doesn't count");
    }

    static void testStatusBar()
    {
        InputRecording r = empty(Platform::Android);
        const QPointF bar(0, 28);
        r.steps << native(touch(0, TouchFrame::Begin, {{1, TouchFrame::Pressed, {300, 300}}}), 2,
                          QPointF(300, 300) + bar, QPointF(500, 300) + bar)
                << native(touch(1, TouchFrame::Update, {{1, TouchFrame::Stationary, {300, 300}},
                                                        {2, TouchFrame::Pressed, {500, 300}}}), 2,
                          QPointF(300, 300) + bar, QPointF(500, 300) + bar);
        const InputRecording played = InputPlayer::play(r);
        check(lastView(played)[1] == QLatin1String("zoom") && panOf(played) == r.startPan,
              QStringLiteral("the page doesn't jump by it: %1").arg(panOf(played).y()));
    }

    static void testThree()
    {
        InputRecording r = empty(Platform::IOS);
        r.steps << native(touch(0, TouchFrame::Begin, {{1, TouchFrame::Pressed, {300, 300}}}), 1, {}, {});
        for (int i = 1; i <= 5; ++i) {
            const QPointF by(10 * i, 8 * i);
            r.steps << native(touch(100 * i, TouchFrame::Update, {{1, TouchFrame::Updated, QPointF(300, 300) + by}}), 3,
                              QPointF(500, 200) + by, QPointF(300, 300) + by);
        }
        // Qt says that it is over, and begins again with one, while all are still there
        r.steps << native(touch(520, TouchFrame::End, {{1, TouchFrame::Released, {350, 340}}}), 3, {550, 240}, {350, 340})
                << native(touch(540, TouchFrame::Begin, {{2, TouchFrame::Pressed, {352, 342}}}), 3, {552, 242}, {352, 342});
        const InputRecording played = InputPlayer::play(r);
        check(lastView(played)[1] == QLatin1String("rest") && panOf(played) == r.startPan && zoomOf(played) == r.startZoom,
              QStringLiteral("nothing moves: ") + lastView(played).join(QLatin1Char(' ')));
    }

    static void testPalm()
    {
        const auto pen = [](qreal ms, QEvent::Type type) {
            Step step;
            step.kind = Step::Pen;
            step.ns = qRound64(ms * 1.0e6);
            step.type = type;
            step.pos = QPointF(400, 300);
            step.button = type == QEvent::TabletMove ? 0 : int(Qt::LeftButton);
            step.buttons = type == QEvent::TabletRelease ? 0 : int(Qt::LeftButton);
            step.pressure = 0.5;
            return step;
        };
        const auto palm = [](qreal ms, TouchFrame::Kind kind, qreal y) {
            return touch(ms, kind, {{1, kind == TouchFrame::Begin ? TouchFrame::Pressed
                                        : kind == TouchFrame::End ? TouchFrame::Released : TouchFrame::Updated, {600, y}}});
        };
        // It lands while the pen is down, and stays longer
        InputRecording r = empty(Platform::Other);
        r.steps << pen(0, QEvent::TabletPress) << palm(10, TouchFrame::Begin, 500) << palm(20, TouchFrame::Update, 450)
                << pen(30, QEvent::TabletRelease) << palm(40, TouchFrame::Update, 400);
        check(panOf(InputPlayer::play(r)) == r.startPan, "it moves nothing");
        r.steps << palm(50, TouchFrame::End, 400) << palm(100, TouchFrame::Begin, 500) << palm(110, TouchFrame::Update, 450);
        check(panOf(InputPlayer::play(r)).y() == r.startPan.y() + 50, "the next finger does");
        // It was there first
        r.steps.clear();
        r.steps << palm(0, TouchFrame::Begin, 500) << palm(10, TouchFrame::Update, 490) << pen(20, QEvent::TabletPress)
                << palm(30, TouchFrame::Update, 400);
        const InputRecording first = InputPlayer::play(r);
        check(panOf(first).y() == r.startPan.y() + 10 && lastView(first)[1] == QLatin1String("rest"), "the pen ends it");
        // The pen's release got lost: fingers work again after a while
        r.steps.clear();
        r.steps << pen(0, QEvent::TabletPress) << palm(1500, TouchFrame::Begin, 500) << palm(1510, TouchFrame::Update, 450);
        check(panOf(InputPlayer::play(r)).y() == r.startPan.y() + 50, "a pen that says nothing doesn't write");
    }

    static void testMac()
    {
        const auto play = [](Platform platform) {
            InputRecording r = empty(platform);
            r.startZoom = 3.0;  // wide enough to move sideways
            r.startPan = QPointF(200, 1500);
            for (int i = 0; i < 20; ++i) {
                Step step;
                step.kind = Step::Wheel;
                step.ns = i * 8000000;
                step.pos = QPointF(400, 300);
                step.pixels = QPoint(-2, -12);
                step.phase = int(i == 0 ? Qt::ScrollBegin : Qt::ScrollUpdate);
                r.steps << step;
            }
            return lastView(InputPlayer::play(r))[2].toDouble() - 200.0;
        };
        check(play(Platform::MacOS) < 1.5, QStringLiteral("straight on a Mac: %1").arg(play(Platform::MacOS)));
        check(play(Platform::Other) > 10.0, "elsewhere the system does that");
    }

    static void testEraser()
    {
        InputRecording r = empty(Platform::Android);
        Step step;
        step.kind = Step::Pen;
        step.type = QEvent::TabletPress;
        step.pos = QPointF(400, 300);
        step.button = step.buttons = int(Qt::LeftButton);
        step.pressure = 0.5;
        r.steps << step;
        check(InputPlayer::play(r).steps[0].results.contains(QStringLiteral("tool")), "the tip draws");
        r.steps[0].penIsEraser = true;
        check(InputPlayer::play(r).steps[0].results.join(QLatin1Char(';')).contains(QLatin1String("eraser")),
              "the other end erases");
    }

    static void testDifferences()
    {
        const InputRecording before = InputPlayer::play(lostFinger(Platform::Android));
        InputRecording after = before;
        check(InputPlayer::compare(before, after, 0.0).same(), "same");
        after.steps[4].touch.points[0].pos += QPointF(0, 40);
        after.steps[4].fingers.first += QPointF(0, 40);
        const InputPlayer::Comparison moved = InputPlayer::compare(before, InputPlayer::play(after));
        check(moved.moved >= 1 && moved.gestures == 0 && moved.farthest > 5.0 && moved.first.startsWith(QLatin1String("event 5")),
              moved.summary());
        after = before;
        for (Step& step : after.steps) step.fingers.count = 1;
        const InputPlayer::Comparison other = InputPlayer::compare(before, InputPlayer::play(after));
        check(other.gestures > 5, other.summary());
        after = before;
        after.steps[2].results << QStringLiteral("tool");
        check(InputPlayer::compare(before, after).tools == 1, "the tool");
        after = before;
        after.steps.removeLast();
        check(!InputPlayer::compare(before, after).same(), "an event is missing");
    }

    static void testDevices()
    {
#ifdef SPEEDYNOTE_SOURCE_DIR
        QDirIterator it(QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/input"), {QStringLiteral("*.input")},
                        QDir::Files, QDirIterator::Subdirectories);
        int count = 0;
        while (it.hasNext()) {
            const QString file = it.next();
            const QString name = it.fileInfo().dir().dirName() + QLatin1Char('/') + it.fileName();
            InputRecording r;
            QString error;
            ++count;
            if (!InputRecording::load(file, &r, &error)) {
                check(false, name + QLatin1String(": ") + error);
                continue;
            }
            const InputPlayer::Comparison c = InputPlayer::compare(r, InputPlayer::play(r));
            check(c.same(), name + QLatin1String(": ") + c.summary());
            if (QStringList{QStringLiteral("04-two-fingers.input"), QStringLiteral("11-two-slow.input"),
                            QStringLiteral("12-two-above.input")}.contains(it.fileName())) {
                check(zoomOf(r) == r.startZoom, name + QLatin1String(": was only to move the page"));
            }
        }
        qDebug().noquote() << QStringLiteral("    %1 recordings").arg(count);
#endif
    }
};
