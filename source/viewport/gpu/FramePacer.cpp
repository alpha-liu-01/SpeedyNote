// ============================================================================
// FramePacer - Implementation
// ============================================================================

#include "FramePacer.h"

#include "../CanvasChoice.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QPaintEvent>
#include <QScreen>
#include <QWidget>

#include <utility>

namespace {

constexpr int kWatchdogMs = 250;

bool onWindows()
{
    static const bool windows = QGuiApplication::platformName() == QLatin1String("windows");
    return windows;
}

bool pacingUseful()
{
    static const bool useful =
        (onWindows() || QGuiApplication::platformName().startsWith(QLatin1String("wayland")))
        && qEnvironmentVariable("SPEEDYNOTE_FRAME_PACING") != QLatin1String("0");
    return useful;
}

bool lateStartAllowed()
{
    static const bool allowed = qEnvironmentVariable("SPEEDYNOTE_LATE_START") != QLatin1String("0");
    return allowed;
}

} // namespace

FramePacer* FramePacer::of(QWidget* window)
{
    if (!window || !window->windowHandle()) {
        return nullptr;
    }
    const QObjectList children = window->children();
    for (QObject* child : children) {
        if (auto* pacer = dynamic_cast<FramePacer*>(child)) {
            if (pacer->m_handle == window->windowHandle()) {
                return pacer;
            }
            delete pacer;  // the native window was recreated
        }
    }
    return new FramePacer(window);
}

FramePacer::FramePacer(QWidget* window)
    : QObject(window)
    , m_window(window)
    , m_handle(window->windowHandle())
    , m_paced(pacingUseful())
{
    m_watchdog.setSingleShot(true);
    m_watchdog.setInterval(kWatchdogMs);
    connect(&m_watchdog, &QTimer::timeout, this, [this] { giveUp(); });
    m_clock.start();
    m_wait.setSingleShot(true);
    m_wait.setTimerType(Qt::PreciseTimer);
    connect(&m_wait, &QTimer::timeout, this, [this] { frameTaken(); });
    m_window->installEventFilter(this);
    m_handle->installEventFilter(this);
}

void FramePacer::requestFrame(QWidget* canvas)
{
    if (!m_canvases.contains(canvas)) {
        m_canvases.append(canvas);
    }
    if (!m_posted) {
        m_posted = true;
        QCoreApplication::postEvent(m_window, new QEvent(QEvent::UpdateRequest),
                                    Qt::LowEventPriority);  // as Qt does
    }
}

bool FramePacer::eventFilter(QObject* object, QEvent* event)
{
    if (object == m_window && event->type() == QEvent::UpdateRequest && !m_updating) {
        if (m_inFlight) {
            m_held = true;  // what is dirty stays dirty
        } else {
            update();
        }
        return true;
    }
    if (object == m_handle) {
        if (event->type() == QEvent::UpdateRequest && m_requested) {
            // The answer to our request. QWidgetWindow would repaint the whole
            // window for it.
            m_requested = false;
            if (!m_outdated) {
                frameAsked();
            } else {
                m_outdated = false;
                if (m_inFlight) {
                    framePainted();
                }
            }
            return true;
        }
        if (event->type() == QEvent::Expose) {
            giveUp();  // hidden or shown again: don't wait for an old frame
        }
    }
    return false;
}

/// Paints and shows one frame.
void FramePacer::update()
{
    m_posted = m_held = false;
    // Ours and Qt's may both be in the queue
    QCoreApplication::removePostedEvents(m_window, QEvent::UpdateRequest);
    if (m_paced || capped()) {
        m_inFlight = true;
        QMetaObject::invokeMethod(this, [this] { framePainted(); }, Qt::QueuedConnection);
    }
    m_updating = true;
    QElapsedTimer paint;
    paint.start();
    const QVector<QPointer<QWidget>> canvases = std::exchange(m_canvases, {});
    for (const QPointer<QWidget>& canvas : canvases) {
        // Hidden ones render when they are shown
        if (canvas && canvas->isVisible() && canvas->updatesEnabled()
            && canvas->window() == m_window) {
            // As QRhiWidget itself does when resized
            QPaintEvent event(canvas->rect());
            QCoreApplication::sendEvent(canvas, &event);
        }
    }
    m_waitAfterFrame.painted(paint.nsecsElapsed() / 1.0e6);
    QEvent update(QEvent::UpdateRequest);
    QCoreApplication::sendEvent(m_window, &update);
    m_updating = false;
}

/// The swap doesn't wait (GpuCanvasSurface chose that), so the pacer has to.
bool FramePacer::capped() const
{
    return m_handle && m_handle->requestedFormat().swapInterval() == 0
        && !QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

/// Runs once an update has painted and swapped, and asks to be told when the
/// compositor wants the next frame. With nothing swapped, that is right away.
/// On Windows, and where the swap doesn't wait, nobody asks; a timer takes that part.
void FramePacer::framePainted()
{
    if (!m_handle || !m_inFlight) {
        return;
    }
    if (onWindows() || capped()) {
        const QScreen* screen = m_handle->screen();
        const double hz = screen ? screen->refreshRate() : 60.0;
        const double refreshMs = 1000.0 / (hz < 1.0 ? 60.0 : hz);
        int wait = 0;
        if (capped()) {
            const bool twice = CanvasChoice::rate() == CanvasChoice::Rate::Twice;
            wait = m_frameCap.waitMs(m_clock.nsecsElapsed() / 1.0e6,
                                     twice ? refreshMs / 2.0 : FrameCap::periodMs(refreshMs));
        } else if (lateStartAllowed()) {
            wait = m_waitAfterFrame.waitMs(refreshMs);
        }
        if (wait > 0) {
            m_wait.start(wait);  // updates stay held until then
        } else {
            frameTaken();
        }
        return;
    }
    m_watchdog.start();
    if (!m_requested) {
        m_requested = true;
        m_handle->requestUpdate();
    }
}

/// Lets updates through although the compositor has not answered. The answer
/// may still come; taken for the next frame's, it would leave the pacer one
/// frame ahead from then on.
void FramePacer::giveUp()
{
    m_outdated = m_requested;
    m_asked.invalidate();
    frameTaken();
}

/// The compositor wants the next frame. Paints it now or a little later.
void FramePacer::frameAsked()
{
    const QScreen* screen = m_handle->screen();
    if (!m_inFlight || !lateStartAllowed() || !screen || screen->refreshRate() < 1.0) {
        frameTaken();
        return;
    }
    if (m_asked.isValid()) {
        m_lateStart.frameShown(m_asked.nsecsElapsed() / 1.0e6, 1000.0 / screen->refreshRate());
    }
    m_asked.start();
    if (m_lateStart.waitMs() > 0) {
        m_watchdog.stop();
        m_wait.start(m_lateStart.waitMs());  // updates stay held until then
    } else {
        frameTaken();
    }
}

void FramePacer::frameTaken()
{
    m_watchdog.stop();
    m_wait.stop();
    m_inFlight = false;
    if (m_held) {
        update();
    } else {
        m_asked.invalidate();  // the next frame starts whenever something changes
    }
}
