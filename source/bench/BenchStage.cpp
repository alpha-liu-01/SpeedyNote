// ============================================================================
// BenchStage - Implementation
// ============================================================================

#include "BenchStage.h"

#include "../core/DocumentViewport.h"
#include "../viewport/CanvasSurface.h"
#include "../viewport/CanvasWidget.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QScreen>
#include <QWindow>

#ifdef SPEEDYNOTE_QUICK
#include "../quick/CanvasItem.h"
#include "../quick/QuickFrames.h"
#include "../quick/QuickWindow.h"

#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QQuickWindow>

#include <cmath>
#endif

namespace {

void waitFor(const QWindow* window)
{
    QElapsedTimer t;
    t.start();
    while (!(window && window->isExposed()) && t.elapsed() < 10000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 5);
    }
}

class WidgetStage final : public BenchStage {
public:
    explicit WidgetStage(const QString& title) { m_canvas.setWindowTitle(title); }

    DocumentViewport& viewport() override { return m_canvas.viewport(); }
    QWidget* widget() override { return &m_canvas; }
    QWindow* window() override { return m_canvas.windowHandle(); }
    QWindow* frameWindow() override
    {
        auto* surface = dynamic_cast<CanvasSurface*>(
            m_canvas.findChild<QWidget*>(QStringLiteral("canvasSurface")));
        return surface ? surface->frameWindow() : window();
    }
    void show() override
    {
        // Already that size before the compositor's reply. Left to itself, Qt fits an
        // unsized window around its children, and the button for a new page is below
        // the last page: every page would be visible until the reply arrives.
        m_canvas.resize(m_canvas.screen()->size());
        m_canvas.showFullScreen();
        waitFor(window());
    }
    void hide() override { m_canvas.hide(); }

private:
    CanvasWidget m_canvas;
};

#ifdef SPEEDYNOTE_QUICK

/// What a notebook's cover costs: a picture, made on a thread as if read from a file.
class Thumbs final : public QQuickImageProvider {
public:
    Thumbs() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize&) override
    {
        QImage image(320, 320, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        const int n = id.toInt();
        for (int row = 0; row < 11; ++row) {
            p.setPen(QPen(QColor::fromHsv((n * 37 + row / 4 * 60) % 360, 160, 120), 2));
            QPointF last(20, 24 + row * 28);
            for (int x = 24; x < 200 + (n * 31 + row * 53) % 100; x += 5) {
                const QPointF next(x, 24 + row * 28 + 8 * std::sin(x * 0.4 + n + row));
                p.drawLine(last, next);
                last = next;
            }
        }
        *size = image.size();
        return image;
    }
};

class QuickStage final : public BenchStage {
public:
    explicit QuickStage(const QString& title)
    {
        CanvasItem::registerTypes();
        m_engine.addImageProvider(QStringLiteral("thumbs"), new Thumbs);
        QQmlComponent component(&m_engine, QUrl(QStringLiteral("qrc:/bench/BenchUi.qml")));
        m_ui.reset(qobject_cast<QQuickItem*>(component.create()));
        m_canvas = m_ui ? m_ui->findChild<CanvasItem*>(QStringLiteral("canvas")) : nullptr;
        if (!m_canvas) {
            qWarning() << "BenchStage: no UI:" << component.errors();
            return;
        }
        m_window.frame()->setTitle(title);
        m_window.setItem(m_ui.get());
    }

    bool isGood() const { return m_canvas; }

    DocumentViewport& viewport() override { return m_canvas->viewport(); }
    QWindow* window() override { return m_window.content(); }
    QWindow* frameWindow() override { return m_window.content(); }
    void show() override
    {
        m_window.frame()->resize(m_window.frame()->screen()->size());
        m_window.showFullScreen();
        waitFor(m_window.content());
    }
    void hide() override { m_window.hide(); }
    QObject* ui() override { return m_ui.get(); }
    void onFrame(std::function<void()> call) override
    {
        QuickFrames::of(m_window.content())->onFrame = std::move(call);
    }

private:
    QQmlEngine m_engine;
    QuickWindow m_window;
    std::unique_ptr<QQuickItem> m_ui;
    CanvasItem* m_canvas = nullptr;
};

#endif

} // namespace

bool BenchStage::wantsQuick()
{
    return qEnvironmentVariableIntValue("SPEEDYNOTE_CANVAS_QUICK") != 0;
}

std::unique_ptr<BenchStage> BenchStage::create(const QString& title)
{
    if (!wantsQuick()) {
        return std::make_unique<WidgetStage>(title);
    }
#ifdef SPEEDYNOTE_QUICK
    auto stage = std::make_unique<QuickStage>(title);
    return stage->isGood() ? std::move(stage) : nullptr;
#else
    qWarning() << "BenchStage: this build has no canvas for Qt Quick (SPEEDYNOTE_QUICK)";
    return nullptr;
#endif
}
