// ============================================================================
// CanvasPacer - Implementation
// ============================================================================

#include "CanvasPacer.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QHash>
#include <QWidget>

namespace {

constexpr int kLostMs = 250;

bool allowed(const char* variable)
{
    return qEnvironmentVariable(variable) != QLatin1String("0");
}

/// Only Wayland says when it wants a frame. Elsewhere QWindow::requestUpdate() is a
/// timer of 5 ms, on Android too.
bool compositorAsks()
{
    return QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

} // namespace

std::shared_ptr<CanvasPacer> CanvasPacer::of(const QWidget* window)
{
    static QHash<const QWidget*, std::weak_ptr<CanvasPacer>> pacers;
    pacers.removeIf([](const auto& entry) { return entry.value().expired(); });
    std::shared_ptr<CanvasPacer> pacer = pacers.value(window).lock();
    if (!pacer) {
        pacer = std::make_shared<CanvasPacer>(allowed("SPEEDYNOTE_FRAME_PACING"),
                                              allowed("SPEEDYNOTE_LATE_START"),
                                              CanvasChoice::rate(), compositorAsks());
        pacers.insert(window, pacer);
    }
    return pacer;
}

CanvasPacer::CanvasPacer(bool paced, bool late, CanvasChoice::Rate rate, bool asks)
    : m_paced(paced)
    , m_late(paced && late)
    , m_asks(asks)
    , m_rate(rate)
{
    m_clock.start();
    m_wait.setSingleShot(true);
    m_wait.setTimerType(Qt::PreciseTimer);
    connect(&m_wait, &QTimer::timeout, this, [this] { paint(); });
    m_watchdog.setInterval(kLostMs);
    connect(&m_watchdog, &QTimer::timeout, this, [this] { lookForLost(); });
}

bool CanvasPacer::paintsTwice() const
{
    return m_rate == CanvasChoice::Rate::Twice
        || (m_rate == CanvasChoice::Rate::Auto && m_doubleRate.on());
}

void CanvasPacer::request(Canvas* canvas)
{
    canvas->m_wanted = true;
    if (!canvas->m_inFlight && !m_wait.isActive()) {
        paintSoon();
    }
}

/// Once what is in the event queue has been seen to: more input, more requests.
void CanvasPacer::paintSoon()
{
    if (!m_posted) {
        m_posted = true;
        QCoreApplication::postEvent(this, new QEvent(QEvent::UpdateRequest), Qt::LowEventPriority);
    }
}

bool CanvasPacer::event(QEvent* event)
{
    if (event->type() != QEvent::UpdateRequest) {
        return QObject::event(event);
    }
    m_posted = false;
    if (!m_wait.isActive()) {
        paint();
    }
    return true;
}

void CanvasPacer::paint()
{
    const bool timed = m_paced && (!m_asks || paintsTwice());
    double refreshMs = 0.0;
    bool behind = false;
    const QVector<Canvas*> canvases = m_canvases;
    for (Canvas* canvas : canvases) {
        // One can go while another paints
        if (!m_canvases.contains(canvas) || !canvas->m_wanted || canvas->m_inFlight) {
            continue;
        }
        canvas->m_wanted = false;
        canvas->m_inFlight = m_paced;
        const bool painted = canvas->paintFrame();  // may ask for another
        if (!m_canvases.contains(canvas) || !m_paced) {
            continue;
        }
        if (!painted) {
            canvas->m_inFlight = false;
            canvas->m_since.invalidate();
            if (canvas->m_wanted) {
                paintSoon();
            }
            continue;
        }
        if (timed) {
            canvas->m_inFlight = false;
            refreshMs = canvas->refreshMs();
            behind |= canvas->isBehind();
        } else if (!m_watchdog.isActive()) {
            m_watchdog.start();
        }
        if (!m_asks) {
            continue;
        }
        if (!timed || !canvas->m_waiting) {
            canvas->m_handedOver.start();
        }
        if (!canvas->m_waiting) {
            canvas->m_waiting = true;
            canvas->waitForCompositor();
        } else if (!timed) {
            canvas->m_outdated = true;  // from when there were two per refresh
        }
    }
    if (refreshMs > 0.0) {
        using Rate = CanvasChoice::Rate;
        const double periodMs = m_rate == Rate::Twice ? refreshMs / 2.0
                              : m_rate == Rate::Once  ? refreshMs
                                                      : FrameCap::periodMs(refreshMs);
        if (behind) {
            m_frameCap.leaveOut(m_clock.nsecsElapsed() / 1.0e6, periodMs);
        }
        m_wait.start(m_frameCap.waitMs(m_clock.nsecsElapsed() / 1.0e6, periodMs));
    }
}

void CanvasPacer::asked(Canvas* canvas)
{
    if (!canvas->m_waiting) {
        return;
    }
    canvas->m_waiting = false;
    if (canvas->m_outdated) {
        // The answer to a frame that was given up. Taken for the next one's, it
        // would leave this a frame ahead from then on.
        canvas->m_outdated = false;
        if (canvas->m_inFlight) {
            canvas->m_waiting = true;
            canvas->waitForCompositor();
        }
        return;
    }
    canvas->m_inFlight = false;
    const double refreshMs = canvas->refreshMs();
    if (paintsTwice()) {
        // Input can come less often than frames may, so what counts is not the time
        // between two answers but how long the first frame after the last one took.
        m_doubleRate.refreshed(canvas->m_handedOver.nsecsElapsed() / 1.0e6 > 1.5 * refreshMs);
        canvas->m_since.invalidate();
        if (canvas->m_wanted && !m_wait.isActive()) {
            paintSoon();
        }
        return;
    }
    if (!canvas->m_wanted) {
        canvas->m_since.invalidate();  // the next frame starts whenever something changes
        return;
    }
    if (canvas->m_since.isValid() && FrameCap::isSlow(refreshMs)) {
        m_doubleRate.refreshed(canvas->m_since.nsecsElapsed() / 1.0e6 > 1.5 * refreshMs);
    }
    if (m_late && canvas->m_since.isValid()) {
        m_lateStart.frameShown(canvas->m_since.nsecsElapsed() / 1.0e6, refreshMs);
    }
    canvas->m_since.start();
    if (m_wait.isActive()) {
        return;  // paints with the others
    }
    if (m_late && m_lateStart.waitMs() > 0) {
        m_wait.start(m_lateStart.waitMs());
    } else {
        paint();
    }
}

void CanvasPacer::giveUp(Canvas* canvas)
{
    canvas->m_outdated = canvas->m_waiting;
    canvas->m_inFlight = false;
    canvas->m_since.invalidate();
    if (canvas->m_wanted) {
        request(canvas);
    }
}

void CanvasPacer::lookForLost()
{
    bool any = false;
    const QVector<Canvas*> canvases = m_canvases;
    for (Canvas* canvas : canvases) {
        if (canvas->m_inFlight && canvas->m_handedOver.elapsed() >= kLostMs) {
            giveUp(canvas);
        }
        any |= canvas->m_inFlight;
    }
    if (!any) {
        m_watchdog.stop();
    }
}
