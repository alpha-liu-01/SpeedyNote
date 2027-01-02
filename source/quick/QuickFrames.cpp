// ============================================================================
// QuickFrames - Implementation
// ============================================================================

#include "QuickFrames.h"

#include "../viewport/CanvasChoice.h"
#include "../viewport/gpu/GpuDevice.h"

#include <QAnimationDriver>
#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QScreen>
#include <QSurfaceFormat>
#include <QTimer>

#include <QtQuick/private/qquickwindow_p.h>
#include <rhi/qrhi.h>

/// Animations go on with our frames instead of a timer of their own.
class QuickFrames::Animations final : public QAnimationDriver {
public:
    static std::shared_ptr<Animations> shared()
    {
        static std::weak_ptr<Animations> one;
        std::shared_ptr<Animations> it = one.lock();
        if (!it) {
            it = std::make_shared<Animations>();
            one = it;
        }
        return it;
    }

    Animations()
    {
        m_clock.start();
        // Nobody paints a hidden window, but what waits for an animation must go on.
        m_hidden.setInterval(200);
        QObject::connect(&m_hidden, &QTimer::timeout, this, [this] {
            if (m_sinceFrame.elapsed() >= m_hidden.interval()) {
                advanceAnimation();
            }
        });
        install();
    }
    ~Animations() override { uninstall(); }

    void advance() override
    {
        m_sinceFrame.start();
        advanceAnimation();
    }
    qint64 elapsed() const override { return m_clock.elapsed(); }

protected:
    void start() override
    {
        // From zero, or the first step is as long as nothing was animated
        m_clock.restart();
        m_sinceFrame.start();
        m_hidden.start();
        QAnimationDriver::start();
    }
    void stop() override
    {
        m_hidden.stop();
        QAnimationDriver::stop();
    }

private:
    QElapsedTimer m_clock;
    QElapsedTimer m_sinceFrame;
    QTimer m_hidden;
};

void QuickFrames::prepareApp()
{
    // Text with grey edges, not coloured ones: screens turn, and a frame needs fewer steps
    if (!qEnvironmentVariableIsSet("QSG_DISTANCEFIELD_ANTIALIASING")) {
        qputenv("QSG_DISTANCEFIELD_ANTIALIASING", "gray");
    }
    // On a thread of its own Qt Quick paints a frame later, and out of our hands.
    qputenv("QSG_RENDER_LOOP", "basic");
    // Small pictures would share one large texture. Some drivers (Mali-T860) take 5 ms
    // for each that is put into it.
    if (!qEnvironmentVariableIsSet("QSG_ATLAS_SIZE_LIMIT")) {
        qputenv("QSG_ATLAS_SIZE_LIMIT", "64");
    }
}

void QuickFrames::prepareWindow(QQuickWindow* window)
{
#ifdef Q_OS_WIN
    // Qt reads all of it when the window is shown.
    if (useDirect3D12()) {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D12);
    } else {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        if (!qEnvironmentVariableIsSet("QT_D3D_MAX_FRAME_LATENCY")) {
            qputenv("QT_D3D_MAX_FRAME_LATENCY", "1");
        }
    }
#endif
    QSurfaceFormat format = window->format();
    format.setAlphaBufferSize(0);  // KWin is as slow with one as with two windows
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    format.setSwapInterval(0);     // CanvasPacer keeps the rate
    window->setFormat(format);
}

QuickFrames* QuickFrames::of(QQuickWindow* window)
{
    const QObjectList children = window->children();
    for (QObject* child : children) {
        if (auto* frames = dynamic_cast<QuickFrames*>(child)) {
            return frames;
        }
    }
    return new QuickFrames(window);
}

QuickFrames::QuickFrames(QQuickWindow* window)
    : QObject(window)
    , m_window(window)
    , m_pacer(std::make_unique<CanvasPacer>(
          qEnvironmentVariable("SPEEDYNOTE_FRAME_PACING") != QLatin1String("0"),
          qEnvironmentVariable("SPEEDYNOTE_LATE_START") != QLatin1String("0"), CanvasChoice::rate(),
          QGuiApplication::platformName().startsWith(QLatin1String("wayland"))))
    , m_animations(Animations::shared())
{
    m_pacer->add(this);
    connect(m_animations.get(), &QAnimationDriver::started, this, [this] { request(); });
    m_window->installEventFilter(this);

    // All of them on this thread, see prepareApp()
    connect(m_window, &QQuickWindow::beforeFrameBegin, this, [this] { m_begin.start(); },
            Qt::DirectConnection);
    connect(m_window, &QQuickWindow::beforeSynchronizing, this, [this] {
        m_beginMs = m_begin.isValid() ? m_begin.nsecsElapsed() / 1.0e6 : 0.0;
        m_clearedTo = m_window->color();
    }, Qt::DirectConnection);
    connect(m_window, &QQuickWindow::beforeRendering, this, [this] { prepareParts(); },
            Qt::DirectConnection);
    connect(m_window, &QQuickWindow::beforeRenderPassRecording, this, [this] { drawParts(); },
            Qt::DirectConnection);
    connect(m_window, &QQuickWindow::sceneGraphInvalidated, this, [this] {
        for (Part* part : std::as_const(m_parts)) {
            part->releaseGraphics();
        }
    }, Qt::DirectConnection);
}

QuickFrames::~QuickFrames()
{
    m_pacer->remove(this);
}

void QuickFrames::add(Part* part)
{
    m_parts.append(part);
    if (m_parts.size() == 1) {
        m_window->setColor(part->color());
    }
    request();
}

void QuickFrames::remove(Part* part)
{
    m_parts.removeAll(part);
    m_drawn.removeIf([part](const auto& drawn) { return drawn.first == part; });
}

double QuickFrames::refreshMs() const
{
    const double hz = m_window->screen() ? m_window->screen()->refreshRate() : 0.0;
    return 1000.0 / (hz < 1.0 ? 60.0 : hz);
}

/// Items have changed since the last frame, or are moving. A list whose model has changed
/// is laid out in the next frame, and until then nothing else tells of it.
bool QuickFrames::uiChanged() const
{
    const QQuickWindowPrivate* window = QQuickWindowPrivate::get(m_window);
    return window->dirtyItemList != nullptr || !window->itemsToPolish.isEmpty() || m_animations->isRunning();
}

void QuickFrames::request()
{
    if (m_window->isExposed()) {  // otherwise showing it paints it
        m_pacer->request(this);
    }
}

void QuickFrames::waitForCompositor()
{
    m_awaited = true;
    m_window->requestUpdate();
}

bool QuickFrames::paintFrame()
{
    if (!m_window->isExposed()) {
        return false;
    }
    if (m_animations->isRunning()) {
        m_animations->advance();
    }
    m_window->update();  // without it the frame is drawn, but not shown
    m_painted = false;
    m_passing = true;
    QEvent now(QEvent::UpdateRequest);
    QCoreApplication::sendEvent(m_window, &now);
    m_passing = false;
    if (uiChanged()) {
        m_pacer->request(this);
    }
    return m_painted;
}

bool QuickFrames::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_window) {
        return QObject::eventFilter(watched, event);
    }
    if (event->type() == QEvent::UpdateRequest && !m_passing) {
        // The compositor's answer, or Qt Quick has something new, or both.
        // It also keeps the moves of a finger for the next frame, and only asks for one. If nothing has changed
        // there is none, and a list would stand still until the finger is lifted.
        QQuickDeliveryAgentPrivate* const agent = QQuickWindowPrivate::get(m_window)->deliveryAgentPrivate();
        if (agent && agent->delayedTouch && !uiChanged()) {
            agent->flushFrameSynchronousEvents(m_window);
        }
        if (uiChanged()) {
            m_pacer->request(this);
        }
        if (m_awaited) {
            m_awaited = false;
            m_pacer->asked(this);
        }
        return true;
    }
    if (event->type() == QEvent::Expose) {
        m_pacer->giveUp(this);
        QTimer::singleShot(0, this, [this] { request(); });
    }
    return false;
}

void QuickFrames::prepareParts()
{
    m_painted = true;
    m_drawn.clear();
    if (onFrame) {
        onFrame();
    }
    const QVector<Part*> parts = m_parts;
    QRhiSwapChain* chain = m_window->swapChain();
    if (!chain || !m_window->rhi()) {
        if (!m_window->rhi()) {
            for (Part* part : parts) {
                part->noGraphics();
            }
        }
        return;
    }
    RenderTarget target;
    target.rhi = m_window->rhi();
    target.cb = chain->currentFrameCommandBuffer();
    target.rt = chain->currentFrameRenderTarget();
    target.dpr = m_window->effectiveDevicePixelRatio();
    target.clearedTo = m_clearedTo.rgb();
    for (Part* part : parts) {
        std::function<void()> inPass;
        target.inPass = &inPass;
        part->prepareFrame(target);
        if (inPass && m_parts.contains(part)) {
            m_drawn.append({part, std::move(inPass)});
        }
    }
    // Then the canvas needn't fill what is around its pages, which on the slowest GPUs
    // is a good part of a frame. From the next one on.
    if (!m_drawn.isEmpty() && m_drawn.first().first->color() != m_window->color()) {
        m_window->setColor(m_drawn.first().first->color());
    }
}

void QuickFrames::drawParts()
{
    const auto drawn = std::exchange(m_drawn, {});
    for (const auto& [part, inPass] : drawn) {
        inPass();
    }
}
