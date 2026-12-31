#pragma once

// ============================================================================
// QuickHostTests - DocumentViewport in Qt Quick (alpha3 4.5)
// ============================================================================
//
//   speedynote --test-quick-host        (needs a window system and a graphics API;
//                                        Xvfb will do)
//
// All in real windows with real events. That the renderer draws the same in a part
// of a pass that Qt Quick opened, --test-gpu-golden shows for all of its scenes
// (SPEEDYNOTE_GPU_TEST_PART=1).
// ============================================================================

#include "CanvasItem.h"
#include "QuickFrames.h"
#include "QuickInput.h"
#include "QuickWindow.h"
#include "../bench/SyntheticInk.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../objects/LinkObject.h"
#include "../viewport/TestCanvas.h"
#include "../viewport/gpu/GpuGoldenCompare.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QRandomGenerator>
#include <QTabletEvent>
#include <QThread>

#include <QtQuick/private/qquickevents_p_p.h>

#include <qpa/qwindowsysteminterface.h>

#include <cstdio>
#include <memory>

// How QTest delivers input: as if it came from the window system
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow* window, const QPointF& local, const QPointF& global,
                                      Qt::MouseButtons state, Qt::MouseButton button, QEvent::Type type,
                                      Qt::KeyboardModifiers mods, int timestamp);
Q_GUI_EXPORT bool qt_handleTouchEventv2(QWindow* window, const QPointingDevice* device,
                                        const QList<QEventPoint>& points, Qt::KeyboardModifiers mods);

class QuickHostTests {
public:
    static bool runAllTests()
    {
        printf("\n=== Canvas in Qt Quick (alpha3) ===\n");
        const QByteArray before = qgetenv("SPEEDYNOTE_RENDERER");
        s_failures = 0;
        CanvasItem::registerTypes();
        testPictures();
        testFrames();
        testHidingAndMoving();
        testFallback();
        testPartialPaint();
        testMouse();
        testPen();
        testFingers();
        testSigns();
        testMenus();
        testTextEditor();
        testAnimations();
        testClosing();
        qputenv("SPEEDYNOTE_RENDERER", before);
        printf("%s\n", s_failures ? "=== Canvas in Qt Quick: FAILED ===" : "=== Canvas in Qt Quick: PASSED ===");
        return s_failures == 0;
    }

private:
    friend class AppWindowTests;
    friend class AppShellTests;
    friend class PaneTests;
    friend class AppDutiesTests;
    friend class LauncherTests;
    friend class NotebookPageTests;

    static inline int s_failures = 0;

    static void check(bool ok, const char* what)
    {
        printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
        fflush(stdout);
        s_failures += ok ? 0 : 1;
    }

    static void pump(int ms = 150)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < ms) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
        }
    }

    static std::unique_ptr<Document> inkDocument()
    {
        auto doc = Document::createNew(QStringLiteral("QuickHost"));
        while (doc->pageCount() < 3) {
            doc->addPage();
        }
        QRandomGenerator random(5);
        for (int i = 0; i < doc->pageCount(); ++i) {
            Page* page = doc->page(i);
            page->backgroundType = i % 2 ? Page::BackgroundType::Grid : Page::BackgroundType::None;
            page->backgroundColor = Qt::white;
            for (int n = 0; n < 40; ++n) {
                VectorStroke stroke;
                stroke.color = QColor::fromHsv(random.bounded(360), 200, 160);
                stroke.baseThickness = 2.0 + random.bounded(4);
                QPointF at(40 + random.bounded(600), 40 + random.bounded(900));
                for (int k = 0; k < 20; ++k) {
                    stroke.points.append({at, 0.3 + 0.7 * random.generateDouble()});
                    at += QPointF(random.bounded(24) - 8, random.bounded(24) - 12);
                }
                stroke.updateBoundingBox();
                page->activeLayer()->addStroke(stroke);
            }
        }
        return doc;
    }

    /// A window with a QML item in it, and canvases that show a document.
    struct Stage {
        std::unique_ptr<QQmlEngine> engine = std::make_unique<QQmlEngine>();
        std::unique_ptr<QuickWindow> window;
        QQuickItem* root = nullptr;

        explicit Stage(const QByteArray& qml, QSize size = {900, 640})
        {
            window = std::make_unique<QuickWindow>();
            QQmlComponent component(engine.get());
            component.setData("import QtQuick\nimport SpeedyNote 1.0\nimport \"qrc:/quick\"\n" + qml, QUrl());
            root = qobject_cast<QQuickItem*>(component.create());
            if (!root) {
                check(false, qPrintable(component.errorString()));
                root = new QQuickItem;
            }
            root->setParent(window->content());
            window->setItem(root);
            window->frame()->resize(size);
            window->frame()->setPosition(70, 60);  // not the corner: global is something else
            window->show();
            pump(400);
            if (content()->size() != size || QGuiApplication::focusWindow() != window->frame()) {
                printf("       (the window has %dx%d instead of %dx%d, and %s)\n", content()->width(),
                       content()->height(), size.width(), size.height(),
                       QGuiApplication::focusWindow() == window->frame() ? "the focus" : "not the focus");
            }
        }
        ~Stage() { delete root; }

        CanvasItem* canvas(const char* name) const
        {
            if (root->objectName() == QLatin1String(name)) {
                return qobject_cast<CanvasItem*>(root);
            }
            return root->findChild<CanvasItem*>(QLatin1String(name));
        }
        QQuickItem* item(const char* name) const
        {
            return find(root, QLatin1String(name));
        }
        /// Items that a Repeater made are nobody's QObject children
        static QQuickItem* find(QQuickItem* in, QAnyStringView name)
        {
            if (in->objectName() == name) {
                return in;
            }
            for (QQuickItem* child : in->childItems()) {
                if (QQuickItem* found = find(child, name)) {
                    return found;
                }
            }
            return nullptr;
        }
        QQuickWindow* content() const { return window->content(); }
        QImage grab(const QQuickItem* what) const
        {
            const QImage all = content()->grabWindow();
            const qreal dpr = content()->effectiveDevicePixelRatio();
            const QPointF from = what->mapToScene(QPointF()) * dpr;
            return all.copy(QRect(from.toPoint(), (from + QPointF(what->width(), what->height()) * dpr).toPoint()
                                                      - QPoint(1, 1)));
        }
    };

    static void show(CanvasItem* canvas, Document* doc, qreal zoom = 0.8, QPointF pan = {60, 40})
    {
        DocumentViewport& view = canvas->viewport();
        view.setDarkMode(false);
        view.setDocument(doc);
        view.setZoomLevel(zoom);
        view.setPanOffset(pan);
    }

    /// To the byte.
    static bool same(const QImage& a, const QImage& b)
    {
        const QImage x = a.convertToFormat(QImage::Format_RGB32), y = b.convertToFormat(QImage::Format_RGB32);
        if (x == y) {
            return true;
        }
        QRect where;
        int count = 0, most = 0;
        for (int j = 0; j < qMin(x.height(), y.height()); ++j) {
            for (int i = 0; i < qMin(x.width(), y.width()); ++i) {
                const QRgb p = x.pixel(i, j), q = y.pixel(i, j);
                if ((p ^ q) & 0xffffff) {
                    where |= QRect(i, j, 1, 1);
                    ++count;
                    most = std::max({most, qAbs(qRed(p) - qRed(q)), qAbs(qGreen(p) - qGreen(q)), qAbs(qBlue(p) - qBlue(q))});
                }
            }
        }
        printf("       %dx%d, %dx%d: %d pixels differ, by up to %d, in %d,%d %dx%d\n", x.width(), x.height(),
               y.width(), y.height(), count, most, where.x(), where.y(), where.width(), where.height());
        return false;
    }

    static bool samePicture(const QImage& a, const QImage& b, const DocumentViewport& view,
                            const char* name)
    {
        // Without the last row and column, see CanvasItem::paintPicture()
        const qreal dpr = view.devicePixelRatioF();
        const QRect whole(0, 0, int(view.width() * dpr + 0.001), int(view.height() * dpr + 0.001));
        const GpuGoldenResult r = GpuGolden::compare(a.copy(whole), b.copy(whole), {view.m_backgroundColor, QColor(Qt::white)});
        if (!r.ok()) {
            printf("       %s\n", qPrintable(r.summary()));
        }
        const QString out = qEnvironmentVariable("SPEEDYNOTE_GPU_GOLDEN_OUT");
        if (!out.isEmpty() && QDir().mkpath(out)) {
            a.save(QStringLiteral("%1/quick_%2_expected.png").arg(out, QLatin1String(name)));
            b.save(QStringLiteral("%1/quick_%2.png").arg(out, QLatin1String(name)));
        }
        return r.ok();
    }

    // ----- Input as from the window system. Where: something with a content(). -----

    static QWindow* frameOf(QWindow* content) { return content->parent() ? content->parent() : content; }

    template <typename Where>
    static void mouse(const Where& stage, QEvent::Type type, QPointF at, Qt::MouseButton button,
                      Qt::MouseButtons buttons)
    {
        qt_handleMouseEvent(stage.content(), at, stage.content()->mapToGlobal(at), buttons, button, type,
                            Qt::NoModifier, now());
    }
    static int now()
    {
        static const QElapsedTimer clock = [] { QElapsedTimer t; t.start(); return t; }();
        return int(clock.elapsed()) + 1000;
    }
    template <typename Where>
    static void click(const Where& stage, QPointF at, Qt::MouseButton button = Qt::LeftButton)
    {
        mouse(stage, QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
        mouse(stage, QEvent::MouseButtonPress, at, button, button);
        pump(30);
        mouse(stage, QEvent::MouseButtonRelease, at, button, Qt::NoButton);
        pump(60);
    }
    /// With a finger: Qt handles that differently, for one it doesn't look at the buttons
    template <typename Where>
    static void touch(const Where& stage, QPointF at, int ms = 40)
    {
        fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, at}});
        pump(ms);
        fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, at}});
        pump(60);
    }
    template <typename Where>
    static void pen(const Where& stage, QEvent::Type type, QPointF at, bool rounded = false)
    {
        static const QPointingDevice device(QStringLiteral("test pen"), 77, QInputDevice::DeviceType::Stylus,
                                            QPointingDevice::PointerType::Pen,
                                            QInputDevice::Capability::Position | QInputDevice::Capability::Pressure,
                                            1, 1);
        const bool down = type != QEvent::TabletRelease;
        QTabletEvent event(type, &device, rounded ? QPointF(at.toPoint()) : at, stage.content()->mapToGlobal(at), down ? 0.6 : 0.0, 0, 0,
                           0, 0, 0, Qt::NoModifier,
                           type == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton,
                           down ? Qt::LeftButton : Qt::NoButton);
        // At timestamp zero Qt can reuse a previous stroke's press position, even across windows.
        event.setTimestamp(now());
        QCoreApplication::sendEvent(stage.content(), &event);
    }
    struct Finger {
        int id;
        QEventPoint::State state;
        QPointF at;
    };
    template <typename Where>
    static void fingers(const Where& stage, QEvent::Type type, const QVector<Finger>& down)
    {
        static const QPointingDevice* const device = [] {
            auto* screen = new QPointingDevice(QStringLiteral("test screen"), 78,
                                               QInputDevice::DeviceType::TouchScreen,
                                               QPointingDevice::PointerType::Finger,
                                               QInputDevice::Capability::Position, 10, 0);
            QWindowSystemInterface::registerInputDevice(screen);
            return screen;
        }();
        QList<QEventPoint> points;
        for (const Finger& f : down) {
            points.append(QEventPoint(f.id, f.state, f.at, stage.content()->mapToGlobal(f.at)));
        }
        if (type == QEvent::TouchCancel) {
            QWindowSystemInterface::handleTouchCancelEvent<QWindowSystemInterface::SynchronousDelivery>(
                stage.content(), ulong(now()), device);
        } else {
            qt_handleTouchEventv2(stage.content(), device, points, Qt::NoModifier);
        }
        pump(12);
    }

    static qsizetype strokes(Document& doc)
    {
        qsizetype count = 0;
        for (int i = 0; i < doc.pageCount(); ++i) {
            count += doc.page(i)->activeLayer()->strokes().size();
        }
        return count;
    }

    // ========================================================================

    static constexpr const char* kTwo = R"(
        Item {
            CanvasView { objectName: "a"; width: Math.floor(parent.width / 2); height: parent.height - 40 }
            CanvasView { objectName: "b"; x: Math.floor(parent.width / 2); y: 40
                         width: parent.width - x; height: parent.height - 40 }
            Rectangle { objectName: "bar"; width: parent.width / 2; y: parent.height - 40; height: 40; color: "#336699" }
            Rectangle { objectName: "patch"; x: 30; y: 30; width: 50; height: 50; color: "#ff0000"; visible: false }
        })";

    static void testPictures()
    {
        printf(" pictures\n");
        const std::unique_ptr<Document> doc = inkDocument();
        const std::unique_ptr<Document> other = inkDocument();
        QSize size;  // tablets don't always give a window the size it asks for
        const auto take = [&](const char* renderer, QImage& a, QImage& b, QImage& bar, QString& name) {
            qputenv("SPEEDYNOTE_RENDERER", renderer);
            Stage stage(kTwo);
            show(stage.canvas("a"), doc.get());
            show(stage.canvas("b"), other.get(), 1.3, {-20, 500});
            pump(500);
            a = stage.grab(stage.canvas("a"));
            b = stage.grab(stage.canvas("b"));
            bar = stage.grab(stage.item("bar"));
            name = stage.canvas("a")->viewport().canvasRendererName();
            size = stage.canvas("a")->size().toSize();
        };
        QImage cpuA, cpuB, cpuBar, gpuA, gpuB, gpuBar;
        QString cpuName, gpuName;
        take("cpu", cpuA, cpuB, cpuBar, cpuName);
        take("gpu", gpuA, gpuB, gpuBar, gpuName);
        printf("       %s; %s\n", qPrintable(cpuName), qPrintable(gpuName));
        check(cpuName.startsWith(QLatin1String("CPU")) && gpuName.startsWith(QLatin1String("GPU")),
              "each renderer when asked for");

        // The same view as a widget, which --test-viewport-golden pins
        qputenv("SPEEDYNOTE_RENDERER", "cpu");
        QImage widget;
        QWidget window;
        TestCanvas host(&window);
        {
            host.setFixedSize(size);
            DocumentViewport& view = host.viewport();
            view.setDarkMode(false);
            window.show();
            pump(300);
            view.setDocument(doc.get());
            view.setZoomLevel(0.8);
            view.setPanOffset({60, 40});
            pump();
            widget = host.grab().toImage();
        }
        const DocumentViewport& view = host.viewport();
        // With fractional scaling the widget has only a part of the last pixels
        const qreal dpr = host.devicePixelRatioF();
        const QRect pixels(0, 0, int(size.width() * dpr + 0.001), int(size.height() * dpr + 0.001));
        check(same(widget.copy(pixels), cpuA.copy(pixels)),
              "without the GPU: exactly what the widget shows");
        check(samePicture(cpuA, gpuA, view, "a"), "the GPU's is the same picture");
        check(samePicture(cpuB, gpuB, view, "b"), "and so is that of a second canvas in the window");
        check(gpuBar == cpuBar && gpuBar.pixelColor(gpuBar.rect().center()) == QColor(0x33, 0x66, 0x99),
              "none of it is drawn beside its place");
    }

    static void testFrames()
    {
        printf(" frames\n");
        for (const char* renderer : {"gpu", "cpu"}) {
            qputenv("SPEEDYNOTE_RENDERER", renderer);
            const std::unique_ptr<Document> doc = inkDocument();
            Stage stage(kTwo);
            CanvasItem* a = stage.canvas("a");
            show(a, doc.get());
            pump(700);
            int frames = 0;
            QuickFrames::of(stage.content())->onFrame = [&frames] { ++frames; };
            pump(300);
            check(frames == 0, "no frames while nothing changes");
            for (int i = 0; i < 5; ++i) {
                a->viewport().update();
                a->viewport().update(QRect(10, 10, 5, 5));
            }
            pump();
            check(frames == 1, "requests for one are merged");
            if (frames != 1) printf("       %d\n", frames);
            frames = 0;
            a->polish();  // as a list does when its model changes
            pump();
            check(frames == 1, "one that only has to be laid out gets one as well");
            frames = 0;
            QQuickItem* patch = stage.item("patch");
            patch->setVisible(true);
            pump();
            const QImage shown = stage.content()->grabWindow();
            const qreal dpr = stage.content()->effectiveDevicePixelRatio();
            check(frames >= 1 && frames <= 2 && shown.pixelColor((QPointF(55, 55) * dpr).toPoint()) == QColor(255, 0, 0),
                  "an item that changes gets one, and is on top of the canvas");
            QuickFrames::of(stage.content())->onFrame = nullptr;

            const QSize before = a->canvasSize();
            stage.window->frame()->resize(700, 500);
            pump(300);
            check(a->canvasSize() != before && a->viewport().size() == a->size().toSize()
                      && qAbs(stage.grab(a).width() - a->width() * dpr) < 1,
                  "the canvas follows the window's size");
        }
    }

    static void testHidingAndMoving()
    {
        printf(" hiding and moving\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = inkDocument();
        Stage first(kTwo);
        CanvasItem* a = first.canvas("a");
        show(a, doc.get());
        pump(300);
        const QImage before = first.grab(a);
        a->setVisible(false);
        pump();
        check(!a->viewport().isVisible(), "a hidden item is a hidden canvas");
        a->setVisible(true);
        pump(300);
        check(a->viewport().isVisible() && same(first.grab(a), before), "shown again, it is what it was");
        first.window->hide();
        pump();
        check(!a->viewport().isVisible(), "so is one in a hidden window");
        first.window->show();
        pump(400);
        check(a->viewport().isVisible() && same(first.grab(a), before), "and it comes back with it");
        {
            Stage second("Item {}");
            a->setParentItem(second.root);
            pump(400);
            check(a->viewport().canvasRendererName().startsWith(QLatin1String("GPU"))
                      && samePicture(before, second.grab(a), a->viewport(), "moved"),
                  "in another window, it is the same picture");
            a->setParentItem(first.root);
            pump(400);
        }
        check(samePicture(before, first.grab(a), a->viewport(), "back"),
              "and back again, after that window has gone");
        delete a;
        pump();
        check(!first.content()->grabWindow().isNull(), "the window goes on without it");
    }

    static void testFallback()
    {
        printf(" without the GPU after all\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = inkDocument();
        Stage stage(kTwo);
        CanvasItem* a = stage.canvas("a");
        show(a, doc.get());
        pump(400);
        const QImage gpu = stage.grab(a);
        if (!a->viewport().m_surface) {
            check(false, "there is a GPU");
            return;
        }
        a->viewport().m_surface->onFailed(QStringLiteral("a test"));
        pump(300);
        check(!a->viewport().m_surface && samePicture(gpu, stage.grab(a), a->viewport(), "fallback"),
              "the CPU takes over in the same window");
    }

    /// Small changes are sent to the GPU as small pictures.
    static void testPartialPaint()
    {
        printf(" small changes without the GPU\n");
        qputenv("SPEEDYNOTE_RENDERER", "cpu");
        const std::unique_ptr<Document> doc = inkDocument();
        Stage stage(kTwo);
        CanvasItem* a = stage.canvas("a");
        show(a, doc.get());
        a->viewport().setCurrentTool(ToolType::Pen);
        pump(300);
        const QImage before = stage.grab(a);
        mouse(stage, QEvent::MouseButtonPress, {100, 200}, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 20; ++i) {
            mouse(stage, QEvent::MouseMove, QPointF(100 + 5 * i, 200 + 10 * (i % 2)), Qt::NoButton, Qt::LeftButton);
            pump(12);
        }
        mouse(stage, QEvent::MouseButtonRelease, {200, 200}, Qt::LeftButton, Qt::NoButton);
        pump(300);
        const QImage after = stage.grab(a);
        a->viewport().update();
        pump(300);
        check(before != after && same(after, stage.grab(a)), "writing shows the same as painting all of it");
    }

    static void testMouse()
    {
        printf(" mouse\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = inkDocument();
        Stage stage(R"(
            Item {
                property int taps: 0
                CanvasView { objectName: "a"; anchors.fill: parent }
                Rectangle { x: 300; y: 100; width: 100; height: 60; TapHandler { onTapped: parent.parent.taps++ } }
                Rectangle { objectName: "sign"; x: 500; y: 100; width: 100; height: 60; color: "yellow" }
            })");
        CanvasItem* a = stage.canvas("a");
        show(a, doc.get());
        a->viewport().setCurrentTool(ToolType::Pen);
        pump(300);
        const qsizetype had = strokes(*doc);
        const auto line = [&](QPointF from, QPointF to) {
            mouse(stage, QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            mouse(stage, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 10; ++i) {
                mouse(stage, QEvent::MouseMove, from + (to - from) * i / 10.0, Qt::NoButton, Qt::LeftButton);
            }
            mouse(stage, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
            pump(40);
        };
        line({150, 300}, {250, 340});
        check(strokes(*doc) == had + 1, "it draws on the canvas");
        check(a->hasActiveFocus(), "which has the focus then");
        const auto pointer = [&](QPointF at) {
            mouse(stage, QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
            pump(60);
            return stage.content()->cursor().shape();
        };
        const int there = pointer({200, 300}), onButton = pointer({350, 130}), back = pointer({200, 310});
        check(there == Qt::BitmapCursor && onButton == Qt::ArrowCursor && back == there, "the mouse is a dot of the pen there, and an arrow over a button");
        if (there != Qt::BitmapCursor || onButton != Qt::ArrowCursor) {
            printf("       %d, over the button %d\n", there, onButton);
        }
        line({250, 130}, {450, 130});
        check(strokes(*doc) == had + 2, "a line that passes under a button goes on");
        line({350, 130}, {350, 131});
        check(strokes(*doc) == had + 2 && stage.root->property("taps").toInt() == 1, "a click on the button is the button's");
        line({550, 130}, {560, 150});
        check(strokes(*doc) == had + 3, "what takes no input lets it through");
        check(!a->uiAt({150, 300}) && a->uiAt({350, 130}) && !a->uiAt({550, 130}), "and the canvas knows which is which");

        const QPointF pan = a->viewport().panOffset();
        QWheelEvent wheel(QPointF(200, 300), stage.content()->mapToGlobal(QPointF(200, 300)), QPoint(), QPoint(0, -240),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(stage.content(), &wheel);
        pump(400);
        check(a->viewport().panOffset() != pan, "the wheel moves the page");
    }

    static void testClosing()
    {
        printf(" closing\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = inkDocument();
        Stage stage(kTwo);
        show(stage.canvas("a"), doc.get());
        pump(300);
        bool may = false;
        int asked = 0;
        QObject::connect(stage.content(), &QQuickWindow::closing, stage.content(), [&](QQuickCloseEvent* event) {
            ++asked;
            event->setAccepted(may);
        });
        stage.window->frame()->close();
        pump(200);
        check(asked == 1 && stage.window->frame()->isVisible() && stage.content()->isVisible(), "a window may refuse");
        may = true;
        stage.window->frame()->close();
        pump(200);
        check(asked == 2 && !stage.window->frame()->isVisible() && !stage.content()->isExposed(), "or close");
        stage.window->show();
        pump(500);
        const QImage again = stage.grab(stage.item("bar"));
        check(stage.content()->isExposed() && again.pixelColor(again.rect().center()) == QColor(0x33, 0x66, 0x99),
              "and be shown again");
    }

    static void testPen()
    {
        printf(" pen\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = inkDocument();
        Stage stage(kTwo);
        CanvasItem* a = stage.canvas("a");
        CanvasItem* b = stage.canvas("b");
        const std::unique_ptr<Document> other = inkDocument();
        show(a, doc.get());
        show(b, other.get());
        a->viewport().setCurrentTool(ToolType::Pen);
        b->viewport().setCurrentTool(ToolType::Pen);
        pump(300);
        const qsizetype hadA = strokes(*doc), hadB = strokes(*other);
        const auto line = [&](QPointF from, QPointF to) {
            pen(stage, QEvent::TabletPress, from);
            for (int i = 1; i <= 12; ++i) {
                pen(stage, QEvent::TabletMove, from + (to - from) * i / 12.0);
            }
            pen(stage, QEvent::TabletRelease, to);
            pump(50);
        };
        line({290, 300}, {150, 300});
        check(strokes(*doc) == hadA + 1, "it draws on the canvas it is on");
        const QPointF start(b->x() + 150, 300);
        line(start, start + QPointF(100, 0));
        check(strokes(*doc) == hadA + 1 && strokes(*other) == hadB + 1, "and then on the other one");
        const VectorStroke& last = other->page(0)->activeLayer()->strokes().last();
        const QPointF scene = b->mapToScene(b->viewport().documentToViewport(
            b->viewport().pagePosition(0) + last.points.first().pos));
        check(QLineF(scene, start).length() < 1.5, "where it was put down");

        // As on Windows: whole pixels in the window, but not on the screen
        const QPointF from(150, 340), step(3.3, 1.7);
        for (int i = 0; i <= 12; ++i) {
            pen(stage, i == 0 ? QEvent::TabletPress : i < 12 ? QEvent::TabletMove : QEvent::TabletRelease,
                from + step * i, true);
        }
        qreal off = 0.0;
        const QVector<StrokePoint> points = doc->page(0)->activeLayer()->strokes().last().points;
        for (int i = 0; i < points.size(); ++i) {
            const QPointF at = a->mapToScene(a->viewport().documentToViewport(
                a->viewport().pagePosition(0) + points.at(i).pos));
            off = std::max(off, QLineF(at, from + step * i).length());
        }
        check(points.size() == 12 && off < 0.05, "exact to less than a pixel");
    }

    static void testFingers()
    {
        printf(" fingers\n");
        using P = QEventPoint;
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = inkDocument();
        const std::unique_ptr<Document> other = inkDocument();
        Stage stage(R"(
            Item {
                property int taps: 0
                property alias down: tap.pressed
                CanvasView { objectName: "a"; width: 440; height: parent.height }
                CanvasView { objectName: "b"; x: 460; width: 440; height: parent.height }
                Rectangle { x: 200; y: 500; width: 100; height: 60; TapHandler { id: tap; onTapped: parent.parent.taps++ } }
                Rectangle { objectName: "knob"; x: 20; y: 560; width: 60; height: 60; color: "blue"
                            DragHandler { yAxis.enabled: false } }
            })");
        CanvasItem* a = stage.canvas("a");
        CanvasItem* b = stage.canvas("b");
        for (CanvasItem* c : {a, b}) {
            show(c, c == a ? doc.get() : other.get());
            c->viewport().setTouchGestureMode(TouchGestureMode::Full);
        }
        pump(1100);  // after being shown, a canvas takes no touches for a second
        const auto taps = [&] { return stage.root->property("taps").toInt(); };

        // One finger moves the page, and only its own
        QPointF panA = a->viewport().panOffset(), panB = b->viewport().panOffset();
        fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {150, 400}}});
        for (int i = 1; i <= 12; ++i) {
            fingers(stage, QEvent::TouchUpdate, {{1, P::Updated, {150, 400.0 - 12 * i}}});
        }
        fingers(stage, QEvent::TouchEnd, {{1, P::Released, {150, 256}}});
        pump(1500);
        check(a->viewport().panOffset().y() > panA.y() + 100 && b->viewport().panOffset() == panB,
              "one moves the page it is on");

        // Two at once, one on each canvas
        panA = a->viewport().panOffset();
        fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {150, 300}}});
        fingers(stage, QEvent::TouchUpdate, {{1, P::Stationary, {150, 300}}, {2, P::Pressed, {650, 400}}});
        const qreal zoomA = a->viewport().zoomLevel();
        for (int i = 1; i <= 12; ++i) {
            fingers(stage, QEvent::TouchUpdate, {{1, P::Updated, {150, 300.0 + 8 * i}}, {2, P::Updated, {650, 400.0 - 12 * i}}});
        }
        fingers(stage, QEvent::TouchUpdate, {{1, P::Released, {150, 396}}, {2, P::Stationary, {650, 256}}});
        fingers(stage, QEvent::TouchEnd, {{2, P::Released, {650, 256}}});
        pump(1500);
        check(a->viewport().panOffset().y() < panA.y() && b->viewport().panOffset().y() > panB.y() + 100
                  && a->viewport().zoomLevel() == zoomA && b->viewport().zoomLevel() == zoomA,
              "one on each canvas move both, and nothing is zoomed");

        // A button, while a finger rests on the canvas
        panA = a->viewport().panOffset();
        fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {150, 300}}});
        fingers(stage, QEvent::TouchUpdate, {{1, P::Stationary, {150, 300}}, {2, P::Pressed, {250, 530}}});
        fingers(stage, QEvent::TouchUpdate, {{1, P::Stationary, {150, 300}}, {2, P::Released, {250, 530}}});
        check(taps() == 1, "a button works while a finger is on the canvas");
        for (int i = 1; i <= 12; ++i) {
            fingers(stage, QEvent::TouchUpdate, {{1, P::Updated, {150, 300.0 - 12 * i}}});
        }
        fingers(stage, QEvent::TouchEnd, {{1, P::Released, {150, 156}}});
        pump(1500);
        check(a->viewport().panOffset().y() > panA.y() + 80, "which then still moves the page");

        // The other way round, with the last finger up on the canvas
        fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {250, 530}}});
        fingers(stage, QEvent::TouchUpdate, {{1, P::Stationary, {250, 530}}, {2, P::Pressed, {150, 300}}});
        fingers(stage, QEvent::TouchUpdate, {{1, P::Released, {250, 530}}, {2, P::Stationary, {150, 300}}});
        fingers(stage, QEvent::TouchEnd, {{2, P::Released, {150, 300}}});
        pump(300);
        check(taps() == 2, "and one that was there first");
        fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {250, 530}}});
        fingers(stage, QEvent::TouchEnd, {{1, P::Released, {250, 530}}});
        check(taps() == 3, "the button works again after that");

        // Something that is dragged
        panA = a->viewport().panOffset();
        QQuickItem* knob = stage.item("knob");
        fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {50, 590}}});
        for (int i = 1; i <= 10; ++i) {
            fingers(stage, QEvent::TouchUpdate, {{1, P::Updated, {50.0 + 10 * i, 590}}});
        }
        const qreal during = knob->x();
        fingers(stage, QEvent::TouchEnd, {{1, P::Released, {150, 590}}});
        check(during > 80 && a->viewport().panOffset() == panA, "a handle follows the finger, the page stays");

        // The system takes them all away
        fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {150, 300}}});
        fingers(stage, QEvent::TouchUpdate, {{1, P::Updated, {150, 260}}, {2, P::Pressed, {250, 530}}});
        fingers(stage, QEvent::TouchCancel, {});
        pump(800);
        check(!a->viewport().m_gesture.isActive() && taps() == 3 && !stage.root->property("down").toBool(),
              "a cancelled touch ends for both");
        fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {250, 530}}});
        fingers(stage, QEvent::TouchEnd, {{1, P::Released, {250, 530}}});
        check(taps() == 4, "and leaves nothing behind");
    }

    /// What QML puts on a page, like the card of a note, goes with it in every frame.
    static void testSigns()
    {
        printf(" signs on the page\n");
        using P = QEventPoint;
        const QRectF at(200, 260, 150, 40);
        for (const char* renderer : {"gpu", "cpu"}) {
            qputenv("SPEEDYNOTE_RENDERER", renderer);
            const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("Signs"));
            while (doc->pageCount() < 6) {
                doc->addPage();
            }
            auto mark = std::make_unique<LinkObject>();
            mark->setRegionFromPageRects({at});
            mark->region.color = QColor(255, 0, 0);
            mark->region.style = HighlightRegion::Style::Cover;
            doc->page(1)->addObject(std::move(mark));
            Stage stage(R"(
                CanvasView {
                    id: canvas; objectName: "a"
                    Rectangle {
                        objectName: "sign"; color: "#00a000"
                        readonly property point at: { canvas.shownPan; return canvas.onPage(1, 200, 260) }
                        x: at.x - 2; y: at.y - 2; width: 150 * canvas.shownZoom + 4; height: 40 * canvas.shownZoom + 4
                    }
                })");
            CanvasItem* a = stage.canvas("a");
            DocumentViewport& view = a->viewport();
            const QRectF page = [&] { show(a, doc.get()); return view.pageRect(1); }();
            view.setPanOffset(page.topLeft() + QPointF(-60, 0));
            view.setTouchGestureMode(TouchGestureMode::Full);
            pump(1100);

            QQuickItem* sign = stage.item("sign");
            int frames = 0, moved = 0;
            qreal off = 0.0;
            QPointF last = sign->position();
            const auto connection = QObject::connect(stage.content(), &QQuickWindow::afterRendering, [&] {
                const QPointF shown = view.shownView().map(view.pageRect(1).topLeft() + at.topLeft());
                off = qMax(off, QLineF(sign->position() + QPointF(2, 2), shown).length());
                ++frames;
                moved += sign->position() != last;
                last = sign->position();
            });
            const auto report = [&](const char* what) {
                check(moved >= 5 && off < 0.01, what);
                if (moved < 5 || off >= 0.01) {
                    printf("       %s: moved in %d of %d frames, off by up to %.2f\n", renderer, moved, frames, off);
                }
                frames = moved = 0;
                off = 0.0;
            };
            /// Nothing of the mark is seen beside the sign that covers it
            const auto covered = [&] {
                pump(150);  // the picture is taken without what goes before a frame: the last step has to be on the screen
                const QImage all = stage.grab(a).convertToFormat(QImage::Format_RGB32);
                int red = 0, green = 0;
                for (int y = 0; y < all.height(); ++y) {
                    for (int x = 0; x < all.width(); ++x) {
                        const QRgb c = all.pixel(x, y);
                        red += qRed(c) > 200 && qGreen(c) < 100;
                        green += qGreen(c) > 120 && qRed(c) < 60;
                    }
                }
                return red == 0 && green > 1000;
            };
            const QPointF pan = view.panOffset();
            fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {400, 200}}});
            for (int i = 1; i <= 15; ++i) {
                fingers(stage, QEvent::TouchUpdate, {{1, P::Updated, {400, 200.0 + 8 * i}}});
            }
            report("a sign moves along with the finger");
            check(view.panOffset() == pan && covered(), "and lies where the page is painted");
            for (int i = 1; i <= 6; ++i) {
                fingers(stage, QEvent::TouchUpdate, {{1, P::Updated, {400, 320.0 - 25 * i}}});
            }
            frames = moved = 0;
            fingers(stage, QEvent::TouchEnd, {{1, P::Released, {400, 170}}});
            pump(250);
            report("also when the page goes on by itself");
            pump(1500);
            frames = moved = 0;
            off = 0.0;

            view.setPanOffset(pan);
            pump();
            fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, {300, 300}}, {2, P::Pressed, {400, 300}}});
            for (int i = 1; i <= 15; ++i) {
                fingers(stage, QEvent::TouchUpdate, {{1, P::Updated, {300.0 - 5 * i, 300}}, {2, P::Updated, {400.0 + 5 * i, 300}}});
            }
            report("and while two fingers zoom");
            for (int i = 0; i < 20 && sign->width() <= 150 * 0.8 * 1.3; ++i) {
                pump(50);  // a slow computer hasn't drawn the last step yet
            }
            check(sign->width() > 150 * 0.8 * 1.3 && covered(), "it grows with the page");
            fingers(stage, QEvent::TouchEnd, {{1, P::Released, {225, 300}}, {2, P::Released, {475, 300}}});
            pump(300);
            QObject::disconnect(connection);
            check(covered(), "and is still there afterwards");
        }
    }

    static void testMenus()
    {
        printf(" menus and questions\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = inkDocument();
        Stage stage("CanvasView { objectName: \"a\" }");
        CanvasItem* a = stage.canvas("a");
        show(a, doc.get());
        pump(300);
        int chosen = 0;
        const auto ask = [&] {
            CanvasMenu menu;
            menu.add(QStringLiteral("One"), [&] { chosen = 1; });
            menu.add(QStringLiteral("Not now"), [&] { chosen = 2; }, false);
            menu.addSeparator();
            menu.add(QStringLiteral("Three"), [&] { chosen = 3; });
            a->showMenu(menu, a->mapToGlobal(QPointF(200, 200)).toPoint(), true);
            pump(100);
        };
        const auto at = [&](const char* name) {
            const QQuickItem* item = stage.item(name);
            return item ? item->mapToScene(QPointF(item->width() / 2, item->height() / 2)) : QPointF();
        };
        ask();
        check(stage.root->property("menuOpen").toBool() && stage.item("entry3"), "a menu opens");
        click(stage, at("entry1"));
        check(chosen == 0 && stage.root->property("menuOpen").toBool(), "what is greyed out does nothing");
        click(stage, at("entry3"));
        check(chosen == 3 && !stage.root->property("menuOpen").toBool(), "an entry does what it says");
        ask();
        chosen = 0;
        click(stage, QPointF(a->width() - 20, a->height() - 20));
        check(chosen == 0 && !stage.root->property("menuOpen").toBool(), "a click beside it closes it");

        QString answer = QStringLiteral("none");
        a->askForText(QStringLiteral("Title"), QStringLiteral("Label"), [&](const QString& text) { answer = text; });
        pump(100);
        QQuickItem* field = stage.item("answer");
        check(field && field->hasActiveFocus(), "a question waits for an answer");
        type(stage, QStringLiteral("abc"));
        key(stage, Qt::Key_Return);
        check(answer == QLatin1String("abc") && a->hasActiveFocus(), "and passes it on");

        QSignalSpyLite added(&a->viewport());
        const int last = doc->pageCount() - 1;
        a->viewport().setPanOffset(a->viewport().pagePosition(last) + QPointF(0, doc->pageSizeAt(last).height() - 300));
        pump(200);
        click(stage, a->mapToScene(a->viewport().addPageButtonRect().center()));
        check(added.count == 1, "the button for a new page works");
    }

    /// Counts addPageRequested().
    struct QSignalSpyLite {
        int count = 0;
        explicit QSignalSpyLite(DocumentViewport* view)
        {
            QObject::connect(view, &DocumentViewport::addPageRequested, view, [this] { ++count; });
        }
    };

    template <typename Where>
    static void key(const Where& stage, int key, const QString& text = {}, Qt::KeyboardModifiers modifiers = {})
    {
        QKeyEvent down(QEvent::KeyPress, key, modifiers, text), up(QEvent::KeyRelease, key, modifiers, text);
        QCoreApplication::sendEvent(frameOf(stage.content()), &down);
        QCoreApplication::sendEvent(frameOf(stage.content()), &up);
        pump(20);
    }
    template <typename Where>
    static void type(const Where& stage, const QString& text)
    {
        for (const QChar c : text) {
            key(stage, c.toUpper().unicode(), c);
        }
    }

    static void testTextEditor()
    {
        printf(" text on the page\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = inkDocument();
        Stage stage("CanvasView { objectName: \"a\" }");
        CanvasItem* a = stage.canvas("a");
        show(a, doc.get());
        pump(200);
        CanvasWordEditor* editor = a->viewport().host().wordEditor();
        int changes = 0, done = 0;
        const auto changed = editor->onChanged;
        const auto finished = editor->onDone;
        editor->onChanged = [&] { ++changes; };
        editor->onDone = [&] { ++done; };
        TextBase base;
        base.size = 20;
        base.color = Qt::black;
        const auto plain = [&] { return editor->content().toPlain(); };
        editor->open(StyledText::fromPlain(QStringLiteral("one two")), base, {{100, 100}, {300, 120}, 8, 0}, false);
        editor->takeFocus();
        pump(100);
        check(changes == 0 && plain() == QLatin1String("one two"), "text that is there is not a change");
        check(editor->hasFocus() && !a->canvasHasFocus() && a->isTyping(), "it opens and has the focus");
        key(stage, Qt::Key_Left, {}, Qt::ControlModifier | Qt::ShiftModifier);
        type(stage, QStringLiteral("x"));
        check(plain() == QLatin1String("one x") && changes == 1, "typing replaces what is selected");
        editor->undo();
        check(plain() == QLatin1String("one two"), "and it comes back");
        editor->redo();
        key(stage, Qt::Key_Return, QStringLiteral("\r"));
        type(stage, QStringLiteral("y"));
        check(plain() == QLatin1String("one x\ny") && done == 0, "Enter is a new line");
        key(stage, Qt::Key_Escape);
        check(done == 1, "Escape is done");
        const QPointF corner = a->viewport().documentToViewport({100, 100}) + QPointF(20, 20);
        check(!a->uiAt(corner), "a click on it is the canvas's, which hands it on");
        editor->close();
        pump(50);
        check(a->canvasHasFocus() && !editor->hasFocus() && !a->isTyping(), "closed, the canvas has the focus again");
        editor->onChanged = changed;
        editor->onDone = finished;

        // All of it, from the tool to the page
        a->viewport().setCurrentTool(ToolType::ObjectSelect);
        check(a->viewport().size() == a->canvasSize(), "the canvas is as large as the item");
    }

    static void testAnimations()
    {
        printf(" animations\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = inkDocument();
        Stage stage(R"(
            Item {
                id: root
                property bool out: false
                property int done: 0
                CanvasView { objectName: "a"; anchors.fill: parent }
                Rectangle { objectName: "tray"; width: 100; height: 50; x: root.out ? 400 : 0
                    Behavior on x { NumberAnimation { duration: 250; onRunningChanged: if (!running) root.done++ } } }
            })");
        show(stage.canvas("a"), doc.get());
        pump(500);  // Qt's clock is not to count this
        int frames = 0;
        QuickFrames::of(stage.content())->onFrame = [&frames] { ++frames; };
        QElapsedTimer t;
        t.start();
        stage.root->setProperty("out", true);
        pump(20);
        const qreal early = stage.item("tray")->x();
        while (stage.root->property("done").toInt() == 0 && t.elapsed() < 3000) {
            pump(5);
        }
        const qint64 took = t.elapsed();
        check(early < 200, "one begins at its beginning");
        check(took > 200 && took < 600 && stage.item("tray")->x() == 400 && frames >= 5, "and takes its time");
        if (took <= 200 || took >= 600 || frames < 5) printf("       %d ms, %d frames\n", int(took), frames);
        pump(200);
        frames = 0;
        pump(300);
        check(frames == 0, "after it there are no more frames");
        QuickFrames::of(stage.content())->onFrame = nullptr;
        stage.window->hide();
        pump(100);
        stage.root->setProperty("out", false);
        t.restart();
        while (stage.root->property("done").toInt() < 2 && t.elapsed() < 3000) {
            pump(20);
        }
        check(stage.root->property("done").toInt() == 2, "in a hidden window they end, too");
    }
};
