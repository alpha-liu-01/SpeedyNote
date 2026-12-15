// ============================================================================
// ViewportBenchmark - scripted, repeatable canvas benchmark (2.0 R0 / R2)
// ============================================================================

#include "ViewportBenchmark.h"

#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../pdf/PdfProvider.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineF>
#include <QPixmap>
#include <QScreen>
#include <QSysInfo>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <memory>

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#error "ENABLE_BENCHMARK requires Qt 6"
#endif

namespace ViewportBenchmark {
namespace {

constexpr int kHeartbeatMs = 4;
constexpr int kStepMs = 16;           // 60 Hz input
constexpr int kSteps = 120;           // 2 s of input per gesture
constexpr int kScrollPx = 12;         // logical px per wheel step (750 px/s)
constexpr int kReadyTimeoutMs = 20000;

qint64 procStatusKb(const char* field)
{
    QFile f(QStringLiteral("/proc/self/status"));
    if (!f.open(QIODevice::ReadOnly)) {
        return -1;
    }
    const QByteArray key(field);
    for (const QByteArray& line : f.readAll().split('\n')) {
        if (line.startsWith(key)) {
            return line.mid(key.size()).trimmed().split(' ').value(0).toLongLong();
        }
    }
    return -1;
}

double percentile(QVector<double> v, double p)
{
    if (v.isEmpty()) {
        return 0.0;
    }
    std::sort(v.begin(), v.end());
    const double idx = p * (v.size() - 1);
    const int lo = static_cast<int>(std::floor(idx));
    const int hi = static_cast<int>(std::ceil(idx));
    return v[lo] + (v[hi] - v[lo]) * (idx - lo);
}

void pump(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

struct Phase {
    QString name;
    double zoom = 0.0;
    qint64 beginNs = 0;
    qint64 inputEndNs = -1;   // -1: no input (zoom/open phases)
    qint64 endNs = 0;
    struct Frame { qint64 endNs; double paintMs; int path; };
    QVector<Frame> frames;
    double maxStallActiveMs = 0.0;
    double maxStallSettleMs = 0.0;
    int stallsOver50 = 0;
    double readyMs = -1.0;    // time to final PDF; -2 = timed out
    qint64 rssKb = 0;
};

/// Collects frames and GUI stalls into phases.
class Recorder : public QObject {
public:
    explicit Recorder(DocumentViewport* viewport)
        : m_viewport(viewport)
    {
        m_clock.start();
        m_heartbeat.setTimerType(Qt::PreciseTimer);
        m_heartbeat.setInterval(kHeartbeatMs);
        QObject::connect(&m_heartbeat, &QTimer::timeout, this, [this] { beat(); });
        m_viewport->setPerfFrameSink([this](const ViewportPerfMonitor::FrameRecord& r) {
            if (m_current >= 0) {
                m_phases[m_current].frames.append(
                    {m_clock.nsecsElapsed(), r.durationNs / 1.0e6, static_cast<int>(r.path)});
            }
        });
        m_viewport->startBenchmark();
        m_heartbeat.start();
    }

    ~Recorder() override
    {
        m_viewport->setPerfFrameSink({});
        m_viewport->stopBenchmark();
    }

    qint64 now() const { return m_clock.nsecsElapsed(); }

    void begin(const QString& name, double zoom)
    {
        Phase phase;
        phase.name = name;
        phase.zoom = zoom;
        phase.beginNs = now();
        m_phases.append(phase);
        m_current = m_phases.size() - 1;
        m_lastBeatNs = phase.beginNs;
    }

    void inputEnded() { m_phases[m_current].inputEndNs = now(); }

    void end(double readyMs)
    {
        Phase& phase = m_phases[m_current];
        phase.endNs = now();
        phase.readyMs = readyMs;
        phase.rssKb = procStatusKb("VmRSS:");
        m_current = -1;
    }

    const QVector<Phase>& phases() const { return m_phases; }

    /// Start of the settle period: input end, or phase begin without input.
    qint64 settleStartNs() const
    {
        const Phase& p = m_phases[m_current];
        return p.inputEndNs >= 0 ? p.inputEndNs : p.beginNs;
    }
    int framesSinceSettleStart() const
    {
        const qint64 from = settleStartNs();
        int n = 0;
        for (const Phase::Frame& f : m_phases[m_current].frames) {
            n += f.endNs > from ? 1 : 0;
        }
        return n;
    }
    qint64 lastFrameNs() const
    {
        const auto& frames = m_phases[m_current].frames;
        return frames.isEmpty() ? m_phases[m_current].beginNs : frames.last().endNs;
    }

private:
    void beat()
    {
        const qint64 t = now();
        const double stallMs = (t - m_lastBeatNs) / 1.0e6 - kHeartbeatMs;
        m_lastBeatNs = t;
        if (m_current < 0) {
            return;
        }
        Phase& phase = m_phases[m_current];
        const bool settling = phase.inputEndNs >= 0 && t > phase.inputEndNs;
        double& slot = settling ? phase.maxStallSettleMs : phase.maxStallActiveMs;
        slot = std::max(slot, stallMs);
        if (stallMs > 50.0) {
            ++phase.stallsOver50;
        }
    }

    DocumentViewport* m_viewport;
    QElapsedTimer m_clock;
    QTimer m_heartbeat;
    qint64 m_lastBeatNs = 0;
    QVector<Phase> m_phases;
    int m_current = -1;
};

/**
 * Settle a measured phase: wait until a frame has been painted after the
 * input ended AND the visible PDF is final, then until painting has been
 * quiet for 150 ms (so the post-gesture re-render and its stalls belong to
 * this phase). Returns ms from input end to final, 0 if the content was
 * already final and nothing repainted within 500 ms, or -2 on timeout.
 */
double waitSettled(DocumentViewport& vp, Recorder& rec, int timeoutMs = kReadyTimeoutMs)
{
    const qint64 from = rec.settleStartNs();
    double readyMs = -1.0;
    QElapsedTimer t;
    t.start();
    for (;;) {
        const qint64 now = rec.now();
        if (readyMs < 0.0 && vp.benchmarkPdfVisibleReady()) {
            if (rec.framesSinceSettleStart() > 0) {
                readyMs = (rec.lastFrameNs() - from) / 1.0e6;
            } else if (now - from > 500LL * 1000000) {
                readyMs = 0.0;  // already final; nothing needed repainting
            }
        }
        if (readyMs >= 0.0 && now - rec.lastFrameNs() > 150LL * 1000000) {
            return readyMs;
        }
        if (t.elapsed() > timeoutMs) {
            return readyMs >= 0.0 ? readyMs : -2.0;
        }
        pump(2);
    }
}

/// Unmeasured: wait until the visible PDF is final; returns ms waited or -2.
double waitReady(DocumentViewport& vp, int timeoutMs = kReadyTimeoutMs)
{
    QElapsedTimer t;
    t.start();
    while (!vp.benchmarkPdfVisibleReady()) {
        if (t.elapsed() > timeoutMs) {
            return -2.0;
        }
        pump(2);
    }
    return t.nsecsElapsed() / 1.0e6;
}

void sendWheel(DocumentViewport& vp, int dy, Qt::ScrollPhase phase)
{
    const QPointF pos = QRectF(vp.rect()).center();
    QWheelEvent ev(pos, vp.mapToGlobal(pos), QPoint(0, dy), QPoint(0, dy), Qt::NoButton,
                   Qt::NoModifier, phase, false);
    QCoreApplication::sendEvent(&vp, &ev);
}

/// The PDF text boxes of a notebook page (empty for image-only pages).
QVector<PdfTextBox> textBoxesOf(Document& doc, int pageIndex, QSizeF* pageSizePt)
{
    const Page* page = doc.page(pageIndex);
    if (!page || page->backgroundType != Page::BackgroundType::PDF || page->pdfPageNumber < 0) {
        return {};
    }
    PdfProvider* provider = doc.providerForSource(page->pdfSourceId);
    const int pdfPage = doc.resolveSourcePageIndex(page->pdfSourceId, page->pdfPageNumber);
    if (!provider || pdfPage < 0) {
        return {};
    }
    *pageSizePt = provider->pageSize(pdfPage);
    return provider->textBoxes(pdfPage);
}

/// First page at or after the middle with real body text (>= 150 words), so a
/// near-empty chapter end is never measured; the middle page for image-only PDFs.
int pickStartPage(Document& doc)
{
    const int middle = doc.pageCount() / 2;
    for (int i = middle; i < std::min(doc.pageCount(), middle + 20); ++i) {
        QSizeF size;
        if (textBoxesOf(doc, i, &size).size() >= 150) {
            return i;
        }
    }
    return middle;
}

/// Document point to zoom into: the text box nearest the page centre, or the
/// page centre when the page has no text layer.
QPointF contentAnchor(Document& doc, DocumentViewport& vp, int pageIndex)
{
    const QRectF rect = vp.pageRect(pageIndex);
    QSizeF sizePt;
    const QVector<PdfTextBox> boxes = textBoxesOf(doc, pageIndex, &sizePt);
    if (boxes.isEmpty() || sizePt.isEmpty()) {
        return rect.center();
    }
    const QPointF middle(sizePt.width() / 2, sizePt.height() / 2);
    QPointF best = boxes.first().boundingBox.center();
    for (const PdfTextBox& box : boxes) {
        const QPointF c = box.boundingBox.center();
        if (QLineF(c, middle).length() < QLineF(best, middle).length()) {
            best = c;
        }
    }
    return rect.topLeft() + QPointF(best.x() * rect.width() / sizePt.width(),
                                    best.y() * rect.height() / sizePt.height());
}

/// Put @p anchor (document coordinates) at the viewport centre. Unmeasured
/// preparation only: setPanOffset() counts as scroll activity.
void centreOn(DocumentViewport& vp, QPointF anchor)
{
    const qreal z = vp.zoomLevel();
    vp.setPanOffset(anchor - QPointF(vp.width() / (2.0 * z), vp.height() / (2.0 * z)));
    waitReady(vp);
    pump(300);
}

QJsonObject phaseJson(const Phase& p)
{
    const qint64 activeEnd = p.inputEndNs >= 0 ? p.inputEndNs : p.endNs;
    QVector<double> activePaint;
    QVector<double> intervals;
    double settleMaxPaint = 0.0;
    qint64 prevEnd = -1;
    int activeFrames = 0;
    for (const Phase::Frame& f : p.frames) {
        if (f.endNs <= activeEnd) {
            ++activeFrames;
            activePaint.append(f.paintMs);
            if (prevEnd >= 0) {
                intervals.append((f.endNs - prevEnd) / 1.0e6);
            }
            prevEnd = f.endNs;
        } else {
            settleMaxPaint = std::max(settleMaxPaint, f.paintMs);
        }
    }
    const double activeMs = (activeEnd - p.beginNs) / 1.0e6;

    QJsonObject o;
    o["phase"] = p.name;
    o["zoom"] = p.zoom;
    o["active_ms"] = activeMs;
    o["frames"] = activeFrames;
    o["fps"] = (p.inputEndNs >= 0 && activeMs > 0) ? activeFrames * 1000.0 / activeMs : 0.0;
    o["paint_p50_ms"] = percentile(activePaint, 0.5);
    o["paint_p95_ms"] = percentile(activePaint, 0.95);
    o["paint_max_ms"] = activePaint.isEmpty() ? 0.0 : *std::max_element(activePaint.begin(), activePaint.end());
    o["interval_p50_ms"] = percentile(intervals, 0.5);
    o["interval_p95_ms"] = percentile(intervals, 0.95);
    o["settle_max_paint_ms"] = settleMaxPaint;
    o["max_stall_active_ms"] = p.maxStallActiveMs;
    o["max_stall_settle_ms"] = p.maxStallSettleMs;
    o["stalls_over_50ms"] = p.stallsOver50;
    o["ready_ms"] = p.readyMs;
    o["rss_mb"] = p.rssKb / 1024.0;
    o["all_frames"] = p.frames.size();
    return o;
}

QString fmt(double v, int prec = 1) { return QString::number(v, 'f', prec); }

} // namespace

int run(const QString& pdfPath, const QString& outDir, const QString& label)
{
    QTextStream out(stdout);
    const QFileInfo pdfInfo(pdfPath);
    if (!pdfInfo.exists()) {
        out << "bench: no such file: " << pdfPath << Qt::endl;
        return 2;
    }
    const QString dirPath = outDir.isEmpty() ? QStringLiteral("bench-out") : outDir;
    QDir().mkpath(dirPath);
    const QDir dir(dirPath);

    // Declared first so it outlives the viewport.
    std::unique_ptr<Document> doc;
    DocumentViewport vp;
    vp.setWindowTitle(QStringLiteral("SpeedyNote benchmark"));
    Recorder rec(&vp);

    // ----- Open -----
    rec.begin(QStringLiteral("open"), 0.0);
    doc = Document::createForPdf(pdfInfo.completeBaseName(), pdfInfo.absoluteFilePath());
    if (!doc) {
        out << "bench: failed to open " << pdfPath << Qt::endl;
        return 3;
    }
    vp.setDocument(doc.get());
    vp.showFullScreen();
    QElapsedTimer exposeTimer;
    exposeTimer.start();
    while (!(vp.windowHandle() && vp.windowHandle()->isExposed()) && exposeTimer.elapsed() < 10000) {
        pump(5);
    }
    rec.end(waitSettled(vp, rec));

    // Measure over body text (zooming must never land in an empty margin):
    // a text-rich page near the middle, zoomed into the text nearest its centre.
    const int startPage = pickStartPage(*doc);
    vp.scrollToPage(startPage);
    waitReady(vp);
    const QPointF anchor = contentAnchor(*doc, vp, startPage);

    for (const double zoom : {1.0, 3.0, 7.0}) {
        const QString tag = QStringLiteral("z%1").arg(qRound(zoom * 100));

        // Re-centre on the text (unmeasured), then zoom about the centre the
        // way Ctrl+wheel does and wait until final.
        centreOn(vp, anchor);
        rec.begin(QStringLiteral("zoom"), zoom);
        vp.benchmarkZoomAt(zoom, QRectF(vp.rect()).center());
        rec.inputEnded();
        rec.end(waitSettled(vp, rec));
        pump(300);
        vp.grab().save(dir.filePath(tag + QStringLiteral("_settled.png")));
        pump(300);

        // Touchpad scroll.
        rec.begin(QStringLiteral("scroll"), zoom);
        sendWheel(vp, 0, Qt::ScrollBegin);
        for (int i = 0; i < kSteps; ++i) {
            sendWheel(vp, -kScrollPx, Qt::ScrollUpdate);
            pump(kStepMs);
        }
        sendWheel(vp, 0, Qt::ScrollEnd);
        rec.inputEnded();
        rec.end(waitSettled(vp, rec));
        pump(300);

        // Touch pan (gesture snapshot path).
        rec.begin(QStringLiteral("pan"), zoom);
        vp.beginPanGesture();
        for (int i = 0; i < kSteps; ++i) {
            vp.updatePanGesture(QPointF(0.0, kScrollPx / zoom));
            pump(kStepMs);
        }
        vp.endPanGesture();
        rec.inputEnded();
        rec.end(waitSettled(vp, rec));
        pump(300);

        // Pinch out to ~1.8x and back.
        rec.begin(QStringLiteral("pinch"), zoom);
        const QPointF centre = QRectF(vp.rect()).center();
        vp.beginZoomGesture(centre);
        for (int i = 0; i < kSteps / 2; ++i) {
            vp.updateZoomGesture(1.01, centre);
            pump(kStepMs);
        }
        for (int i = 0; i < kSteps / 2; ++i) {
            vp.updateZoomGesture(1.0 / 1.01, centre);
            pump(kStepMs);
        }
        vp.endZoomGesture();
        rec.inputEnded();
        rec.end(waitSettled(vp, rec));
        pump(300);

        // Visual only (not measured): what a fast scroll reveals mid-way.
        for (int i = 0; i < 8; ++i) {
            sendWheel(vp, -4 * kScrollPx, Qt::ScrollUpdate);
            pump(kStepMs);
        }
        vp.grab().save(dir.filePath(tag + QStringLiteral("_midscroll.png")));
        sendWheel(vp, 0, Qt::ScrollEnd);
        waitReady(vp);
        pump(300);
    }

    // ----- Report -----
    QScreen* screen = vp.screen();
    QJsonObject env;
    env["label"] = label;
    env["pdf"] = pdfInfo.fileName();
    env["pages"] = doc->pageCount();
    env["start_page"] = startPage + 1;
    env["qt"] = QString::fromLatin1(qVersion());
    env["platform"] = QGuiApplication::platformName();
    env["os"] = QSysInfo::prettyProductName();
    env["cpus"] = QThread::idealThreadCount();
    // The window's DPR, not QScreen::devicePixelRatio(): under Wayland
    // fractional scaling the screen reports the integer wl_output scale.
    const qreal dpr = vp.devicePixelRatioF();
    env["screen_px"] = screen ? QStringLiteral("%1x%2").arg(qRound(screen->size().width() * dpr))
                                    .arg(qRound(screen->size().height() * dpr)) : QString();
    env["dpr"] = vp.devicePixelRatioF();
    env["refresh_hz"] = screen ? screen->refreshRate() : 0.0;
    env["peak_rss_mb"] = procStatusKb("VmHWM:") / 1024.0;
    env["date"] = QDateTime::currentDateTime().toString(Qt::ISODate);

    QJsonArray phases;
    for (const Phase& p : rec.phases()) {
        phases.append(phaseJson(p));
    }
    QJsonObject root;
    root["env"] = env;
    root["phases"] = phases;
    QFile json(dir.filePath(QStringLiteral("results.json")));
    if (json.open(QIODevice::WriteOnly)) {
        json.write(QJsonDocument(root).toJson());
    }

    QString md;
    QTextStream s(&md);
    s << "## " << label << ": " << pdfInfo.fileName() << "\n\n"
      << "Qt " << qVersion() << " · " << QGuiApplication::platformName() << " · "
      << env["screen_px"].toString() << " @ DPR " << fmt(vp.devicePixelRatioF(), 2) << " · "
      << fmt(env["refresh_hz"].toDouble(), 0) << " Hz · " << doc->pageCount() << " pages, start p"
      << (startPage + 1) << " · peak RSS " << fmt(env["peak_rss_mb"].toDouble(), 0) << " MB\n\n"
      << "| Phase | Zoom | FPS | Paint p50 / p95 / max (ms) | Frame interval p95 (ms) | Settle paint max (ms) | Max stall active / settle (ms) | Stalls >50 ms | Final after (ms) | RSS (MB) |\n"
      << "|---|---|---|---|---|---|---|---|---|---|\n";
    for (const QJsonValue& v : phases) {
        const QJsonObject o = v.toObject();
        const double ready = o["ready_ms"].toDouble();
        s << "| " << o["phase"].toString() << " | " << (o["zoom"].toDouble() > 0 ? QString::number(qRound(o["zoom"].toDouble() * 100)) + "%" : QStringLiteral("—"))
          << " | " << (o["fps"].toDouble() > 0 ? fmt(o["fps"].toDouble()) : QStringLiteral("—"))
          << " | " << fmt(o["paint_p50_ms"].toDouble()) << " / " << fmt(o["paint_p95_ms"].toDouble()) << " / " << fmt(o["paint_max_ms"].toDouble())
          << " | " << fmt(o["interval_p95_ms"].toDouble())
          << " | " << fmt(o["settle_max_paint_ms"].toDouble())
          << " | " << fmt(o["max_stall_active_ms"].toDouble()) << " / " << fmt(o["max_stall_settle_ms"].toDouble())
          << " | " << o["stalls_over_50ms"].toInt()
          << " | " << (ready == -2.0 ? QStringLiteral("timeout") : fmt(ready))
          << " | " << fmt(o["rss_mb"].toDouble(), 0) << " |\n";
    }
    QFile summary(dir.filePath(QStringLiteral("summary.md")));
    if (summary.open(QIODevice::WriteOnly)) {
        summary.write(md.toUtf8());
    }
    out << md << Qt::endl;

    vp.hide();
    return 0;
}

} // namespace ViewportBenchmark
