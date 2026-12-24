#pragma once

// ============================================================================
// CanvasWidgetsTests - the widgets on a canvas in front of them (R5 Task 5.4)
// ============================================================================
// Run with: speedynote --test-canvas-widgets (debug-output builds)
//
// Without a GPU: the canvas here is a plain widget. What a real one makes of the
// layers is in --test-gpu-host.
// ============================================================================

#include "CanvasWidgets.h"
#include "QPainterCanvasRenderer.h"
#include "../ui/widgets/ViewportScrollBar.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGraphicsDropShadowEffect>
#include <QImage>
#include <QPainter>
#include <QSplitter>
#include <QThread>
#include <QWidget>

#include <cstdio>
#include <memory>
#include <utility>

class CanvasWidgetsTests {
public:
    static bool runAllTests()
    {
        printf("\n=== Widgets on a canvas ===\n");
        s_failures = 0;
        testLayers();
        testPictures();
        testChanged();
        testDeleted();
        testShadow();
        testSplitter();
        testScrollBar();
        printf("%s\n", s_failures ? "=== Widgets on a canvas: FAILED ==="
                                  : "=== Widgets on a canvas: PASSED ===");
        return s_failures == 0;
    }

private:
    static inline int s_failures = 0;

    static void check(bool ok, const char* what)
    {
        printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
        fflush(stdout);
        s_failures += ok ? 0 : 1;
    }

    static void pump(int ms = 60)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < ms) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            QThread::msleep(1);
        }
    }

    /// One colour, and how often it was painted.
    class Box : public QWidget {
    public:
        Box(QWidget* parent, const QRect& where, const QColor& c) : QWidget(parent), colour(c)
        {
            setGeometry(where);
            show();
        }
        QColor colour;
        int paints = 0;

    protected:
        void paintEvent(QPaintEvent*) override
        {
            ++paints;
            QPainter(this).fillRect(rect(), colour);
        }
    };

    /// A viewport with its canvas, in a window with something beside it.
    struct Stage {
        QWidget window;
        QWidget* host = new QWidget(&window);
        QWidget* canvas = new QWidget(host);
        int wakes = 0;
        std::unique_ptr<CanvasWidgets> widgets;

        Stage()
        {
            window.resize(500, 400);
            host->setGeometry(50, 40, 400, 300);
            canvas->setGeometry(host->rect());
            widgets = std::make_unique<CanvasWidgets>(host, canvas, [this] { ++wakes; });
        }
        ~Stage() { widgets.reset(); }
        void show()
        {
            window.show();
            pump();
            settle();
        }
        void settle()
        {
            pump();
            widgets->layers(1.0);
            wakes = 0;
        }
    };

    static QColor colourOf(const CanvasWidgetLayer& layer)
    {
        const QImage image = layer.picture.toImage();
        return image.isNull() ? QColor() : image.pixelColor(image.rect().center());
    }

    static void testLayers()
    {
        printf(" which, where and in what order\n");
        Stage s;
        Box below(&s.window, QRect(60, 50, 30, 30), Qt::black);
        below.stackUnder(s.host);
        Box inside(s.host, QRect(10, 20, 40, 30), Qt::red);
        Box above(&s.window, QRect(40, 30, 30, 30), Qt::green);
        Box beside(&s.window, QRect(0, 0, 20, 20), Qt::blue);
        Box hidden(s.host, QRect(100, 100, 20, 20), Qt::blue);
        hidden.hide();
        Box outside(s.host, QRect(390, 100, 40, 20), Qt::yellow);
        s.show();
        const auto& layers = s.widgets->layers(1.0);
        check(layers.size() == 3 && colourOf(layers[0]) == QColor(Qt::red)
                  && colourOf(layers[1]) == QColor(Qt::yellow)
                  && colourOf(layers[2]) == QColor(Qt::green),
              "the visible ones above the canvas, lowest first");
        if (layers.size() != 3) {
            return;
        }
        check(layers[0].topLeft == QPointF(10, 20) && layers[0].picture.size() == QSize(40, 30),
              "a child of the viewport");
        check(layers[1].topLeft == QPointF(390, 100) && layers[1].picture.size() == QSize(10, 20),
              "one that the viewport cuts off");
        check(layers[2].topLeft == QPointF(0, 0) && layers[2].picture.size() == QSize(20, 20),
              "one of the window that reaches in");
        const auto& large = s.widgets->layers(1.5);
        check(large[0].picture.size() == QSize(60, 45) && colourOf(large[0]) == QColor(Qt::red),
              "in device pixels");
        s.settle();
        inside.raise();
        above.stackUnder(s.host);
        const auto& changed = s.widgets->layers(1.0);
        check(s.wakes > 0 && changed.size() == 2 && colourOf(changed[1]) == QColor(Qt::red),
              "in another order");
    }

    static void testPictures()
    {
        printf(" pictures\n");
        Stage s;
        Box box(s.host, QRect(10, 20, 40, 30), Qt::red);
        Box child(&box, QRect(5, 5, 30, 20), Qt::green);
        Box beside(&s.window, QRect(0, 0, 20, 20), Qt::blue);
        s.show();
        const auto taking = [&] {
            const int before = s.widgets->picturesTaken();
            s.widgets->layers(1.0);
            return s.widgets->picturesTaken() - before;
        };
        check(taking() == 0 && taking() == 0 && s.wakes == 0, "none while nothing changes");
        beside.update();
        pump();
        check(taking() == 0 && s.wakes == 0, "nor for a widget beside the canvas");
        child.colour = Qt::cyan;
        child.update();
        pump();
        check(s.wakes > 0 && taking() == 1
                  && colourOf(s.widgets->layers(1.0)[0]) == QColor(Qt::cyan),
              "a new one when a part of it is painted");
        s.wakes = 0;
        pump();
        check(s.wakes == 0, "taking one does not ask for the next");
        box.move(60, 70);
        check(s.wakes > 0 && taking() == 0
                  && s.widgets->layers(1.0)[0].topLeft == QPointF(60, 70),
              "it moves with the one it has");
        s.settle();
        box.hide();
        check(s.wakes > 0 && s.widgets->layers(1.0).isEmpty(), "hidden it is gone");
        s.settle();
        box.show();
        check(s.wakes > 0 && s.widgets->layers(1.0).size() == 1, "and shown it is back");
        s.settle();
        beside.move(60, 60);
        check(s.wakes > 0 && s.widgets->layers(1.0).size() == 2, "one can move onto the canvas");
        s.canvas->hide();
        s.settle();
        child.update();
        pump();
        check(s.wakes == 0, "a hidden canvas is left alone");
    }

    static void testChanged()
    {
        printf(" changes that Qt does not paint\n");
        Stage s;
        Box box(s.host, QRect(10, 20, 40, 30), Qt::red);
        s.show();
        box.paints = 0;
        box.colour = Qt::green;
        CanvasWidgets::changed(&box);
        pump();
        check(box.paints == 0 && s.wakes == 1
                  && colourOf(s.widgets->layers(1.0)[0]) == QColor(Qt::green),
              "the canvas shows it");
        s.settle();
        box.paints = 0;
        s.widgets->canvasHidden();
        pump();
        check(box.paints == 1, "Qt paints it when the canvas goes");
        s.settle();
        box.colour = Qt::blue;
        CanvasWidgets::changed(&box);
        s.widgets->layers(1.0);
        box.paints = 0;
        box.move(380, 20);
        pump();
        check(box.paints >= 1, "and when it moves");
        s.settle();
        box.paints = 0;
        CanvasWidgets::changed(&box);
        pump();
        check(box.paints >= 1, "one that is partly beside the canvas is painted as usual");
        Box beside(&s.window, QRect(0, 0, 20, 20), Qt::blue);
        pump();
        beside.paints = 0;
        CanvasWidgets::changed(&beside);
        pump();
        check(beside.paints == 1, "and so is one that is not on it");
    }

    static void testDeleted()
    {
        printf(" deleted widgets\n");
        Stage s;
        auto* box = new Box(s.host, QRect(10, 20, 40, 30), Qt::red);
        s.show();
        CanvasWidgets::changed(box);
        s.wakes = 0;
        delete box;
        check(s.wakes > 0 && s.widgets->layers(1.0).isEmpty(), "they leave the canvas");
        s.widgets->canvasHidden();
        // Likely at the same address
        bool right = true;
        for (int i = 0; i < 20; ++i) {
            const QColor colour = i % 2 ? Qt::green : Qt::blue;
            box = new Box(s.host, QRect(10, 20, 40, 30), colour);
            const auto& layers = s.widgets->layers(1.0);
            right &= layers.size() == 1 && colourOf(layers[0]) == colour;
            delete box;
        }
        check(right, "and the next ones do not get their pictures");
        s.widgets.reset();
        Box after(s.host, QRect(10, 20, 40, 30), Qt::red);
        CanvasWidgets::changed(&after);
        pump();
        check(after.paints > 0, "without a canvas everything is as usual");
    }

    static void testShadow()
    {
        printf(" shadows\n");
        Stage s;
        Box box(s.host, QRect(100, 100, 40, 30), Qt::red);
        auto* shadow = new QGraphicsDropShadowEffect(&box);
        shadow->setBlurRadius(10);
        shadow->setOffset(0, 4);
        shadow->setColor(Qt::black);
        box.setGraphicsEffect(shadow);
        // As the action bars: in a container
        QWidget container(s.host);
        container.setGeometry(200, 100, 80, 80);
        Box inside(&container, QRect(20, 20, 40, 30), Qt::red);
        auto* other = new QGraphicsDropShadowEffect(&inside);
        other->setBlurRadius(10);
        other->setOffset(0, 4);
        other->setColor(Qt::black);
        inside.setGraphicsEffect(other);
        container.show();
        s.show();
        const auto& layers = s.widgets->layers(1.0);
        const QImage in = layers.size() == 2 ? layers[1].picture.toImage() : QImage();
        check(!in.isNull() && in.pixelColor(40, 35) == QColor(Qt::red)
                  && in.pixelColor(40, 51).alpha() > 40 && in.pixelColor(2, 2).alpha() == 0,
              "a part of the widget has one");
        const QPoint at = layers.isEmpty() ? QPoint() : layers[0].topLeft.toPoint();
        const QImage image = layers.isEmpty() ? QImage() : layers[0].picture.toImage();
        const auto shown = [&](int x, int y) {
            return image.valid(QPoint(x, y) - at) ? image.pixelColor(QPoint(x, y) - at) : QColor();
        };
        check(at.x() < 100 && shown(120, 115) == QColor(Qt::red)
                  && shown(120, 131).alpha() > 40,
              "the widget has one itself, which goes beyond it");
        s.settle();
        pump();
        check(s.wakes == 0, "and that does not keep the canvas busy");
    }

    static void testSplitter()
    {
        printf(" two canvases with a handle on both\n");
        QWidget window;
        window.resize(600, 300);
        auto* splitter = new QSplitter(&window);
        splitter->setHandleWidth(1);  // Qt then makes it wider than the gap
        splitter->setGeometry(window.rect());
        QWidget* canvas[2];
        std::unique_ptr<CanvasWidgets> widgets[2];
        int wakes[2] = {0, 0};
        bool waiting[2] = {false, false};
        for (int i = 0; i < 2; ++i) {
            auto* host = new QWidget(splitter);
            host->setMinimumWidth(50);
            splitter->addWidget(host);
            canvas[i] = new QWidget(host);
            canvas[i]->setGeometry(0, 0, 600, 300);
            widgets[i] = std::make_unique<CanvasWidgets>(host, canvas[i], [&wakes, &waiting, i] {
                ++wakes[i];
                waiting[i] = true;
            });
        }
        window.show();
        pump();
        const auto frames = [&](int ms) {
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < ms) {
                pump(5);
                for (int i = 0; i < 2; ++i) {
                    if (std::exchange(waiting[i], false)) {
                        widgets[i]->layers(1.0);
                    }
                }
            }
        };
        widgets[0]->layers(1.0);
        widgets[1]->layers(1.0);
        frames(200);
        check(!widgets[0]->layers(1.0).isEmpty() && !widgets[1]->layers(1.0).isEmpty(),
              "both show it");
        wakes[0] = wakes[1] = 0;
        splitter->handle(1)->update();
        frames(200);
        const bool woken = wakes[0] > 0 && wakes[1] > 0;
        wakes[0] = wakes[1] = 0;
        frames(200);
        check(woken && wakes[0] == 0 && wakes[1] == 0, "a change of it wakes both, and only once");
    }

    static void testScrollBar()
    {
        printf(" the scroll bar\n");
        Stage s;
        ViewportScrollBar bar(Qt::Vertical, ViewportScrollBar::DockEdge::Right, s.host);
        bar.setGeometry(380, 0, 16, 300);
        bar.setAccentRegions({{0.1, 0.4, QColor(200, 30, 30)}});
        bar.setMarkers({{0.5, QColor(30, 90, 200), 3}});
        bar.show();
        s.show();
        const int taken = s.widgets->picturesTaken();
        const auto& layers = s.widgets->layers(1.0);
        check(layers.size() == 1 && layers[0].items.size() == 4 && layers[0].picture.isNull(),
              "it describes itself");
        bar.setFraction(0.7);
        check(s.wakes == 1, "it tells the canvas when it moves");
        QImage drawn(bar.size(), QImage::Format_ARGB32_Premultiplied);
        drawn.fill(Qt::transparent);
        {
            QPainter p(&drawn);
            for (const OverlayItem& item : s.widgets->layers(1.0)[0].items) {
                QPainterCanvasRenderer::drawItem(p, item);
            }
        }
        QImage painted(bar.size(), QImage::Format_ARGB32_Premultiplied);
        painted.fill(Qt::transparent);
        bar.render(&painted, QPoint(), QRegion(), QWidget::DrawChildren);
        check(drawn == painted && s.widgets->picturesTaken() == taken, "as it looks, without a picture");
        s.settle();
        bar.setGeometry(390, 0, 16, 300);
        const auto& cut = s.widgets->layers(1.0);
        check(cut.size() == 1 && cut[0].items.isEmpty() && cut[0].picture.width() == 10,
              "cut off by the edge it is a picture");
    }
};
