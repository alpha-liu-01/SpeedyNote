// Cross-build smoke test (R3.1): proves the bundled Qt runs on the device,
// that a QRhiWidget gets a GPU backend, and (if built with it) that Canvas
// Painter works. Prints the backend and the frame interval over 180 frames,
// then exits. Not shipped.

#include <QApplication>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QRhiWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <rhi/qrhi.h>

#include <algorithm>
#include <cstdio>
#include <vector>

#ifdef SN_HAVE_CANVAS_PAINTER
#include <QCanvasPainter>
#include <QCanvasPainterWidget>
#endif

namespace {

void report(const char* what, std::vector<qint64>& ns)
{
    if (ns.size() < 2) {
        std::printf("%s: only %zu frames\n", what, ns.size());
        return;
    }
    std::vector<double> ms;
    for (size_t i = 1; i < ns.size(); ++i)
        ms.push_back((ns[i] - ns[i - 1]) / 1e6);
    std::sort(ms.begin(), ms.end());
    double sum = 0;
    for (double v : ms) sum += v;
    std::printf("%s: %zu intervals, mean %.2f ms, p50 %.2f, p95 %.2f, max %.2f\n", what,
                ms.size(), sum / ms.size(), ms[ms.size() / 2],
                ms[std::min(ms.size() - 1, ms.size() * 95 / 100)], ms.back());
}

constexpr int kFrames = 180;

class ClearWidget : public QRhiWidget {
public:
    std::vector<qint64> frames;
    QElapsedTimer clock;

protected:
    void initialize(QRhiCommandBuffer*) override
    {
        std::printf("QRhiWidget: backend %s, device \"%s\"\n", rhi()->backendName(),
                    rhi()->driverInfo().deviceName.constData());
        clock.start();
    }
    void render(QRhiCommandBuffer* cb) override
    {
        const float t = (frames.size() % 60) / 60.0f;
        cb->beginPass(renderTarget(), QColor::fromRgbF(t, 0.3f, 1.0f - t), {1.0f, 0});
        cb->endPass();
        frames.push_back(clock.nsecsElapsed());
        if (frames.size() < kFrames)
            update();
    }
};

#ifdef SN_HAVE_CANVAS_PAINTER
class PainterWidget : public QCanvasPainterWidget {
public:
    std::vector<qint64> frames;
    QElapsedTimer clock;

protected:
    void paint(QCanvasPainter* p) override
    {
        if (!clock.isValid())
            clock.start();
        const float w = width(), h = height();
        const float x = (frames.size() % 60) / 60.0f * (w - 40);
        p->setFillStyle(QColor(240, 240, 235));
        p->fillRect(0, 0, w, h);
        p->setFillStyle(QColor(30, 90, 200));
        p->fillRect(x, h * 0.25f, 40, h * 0.5f);
        frames.push_back(clock.nsecsElapsed());
        if (frames.size() < kFrames)
            update();
    }
};
#endif

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    std::printf("Qt %s, platform %s\n", qVersion(), qPrintable(QGuiApplication::platformName()));

    QWidget window;
    auto* layout = new QHBoxLayout(&window);
    auto* clear = new ClearWidget;
    layout->addWidget(clear, 1);
#ifdef SN_HAVE_CANVAS_PAINTER
    auto* painter = new PainterWidget;
    layout->addWidget(painter, 1);
#endif
    window.showMaximized();

    QTimer::singleShot(8000, &app, [&] {
        report("QRhiWidget clear", clear->frames);
#ifdef SN_HAVE_CANVAS_PAINTER
        report("QCanvasPainterWidget", painter->frames);
#else
        std::printf("Canvas Painter: not built\n");
#endif
        app.quit();
    });
    return app.exec();
}
