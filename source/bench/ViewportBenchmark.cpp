// ============================================================================
// ViewportBenchmark - scripted, repeatable canvas benchmark (2.0 R0 / R2)
// ============================================================================

#include "ViewportBenchmark.h"

#include "BenchStage.h"
#include "ScreenWatch.h"
#include "SyntheticInk.h"

#include "../viewport/CanvasWidget.h"
#include "../app/Settings.h"
#include "../core/Annotations.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../ui/widgets/ViewportScrollBar.h"
#include "../viewport/CanvasSurface.h"
#include "../core/Page.h"
#include "../core/PageBackground.h"
#include "../pdf/PdfProvider.h"
#include "../pdf/PdfTileCache.h"
#include "../pdf/MuPdfLocks.h"
#include "../layers/VectorLayer.h"
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"
#include "../objects/TextBoxObject.h"
#include "../strokes/VectorStroke.h"
#include "WaylandPresentation.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineF>
#include <QLinearGradient>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPointingDevice>
#include <QtGui/qtestsupport_gui.h>
#include <QRandomGenerator>
#include <QScreen>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <functional>

#ifdef Q_OS_LINUX
#include <unistd.h>
#endif
#include <memory>
#include <vector>

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#error "ENABLE_BENCHMARK requires Qt 6"
#endif

// How QTest delivers touches: as if they came from the window system
Q_GUI_EXPORT bool qt_handleTouchEventv2(QWindow* window, const QPointingDevice* device,
                                        const QList<QEventPoint>& points,
                                        Qt::KeyboardModifiers mods);

namespace ViewportBenchmark {
namespace {

constexpr int kHeartbeatMs = 4;
constexpr int kStepMs = 16;           // 60 Hz input
constexpr int kSteps = 120;           // 2 s of input per gesture
constexpr int kScrollPx = 12;         // logical px per wheel step (750 px/s)
constexpr int kReadyTimeoutMs = 20000;

// Soak action tags recorded with blank-page episodes.
constexpr int kTagSetup = 0;
constexpr int kTagJump = 1;   // + action index: 1 jump, 2 zoom, 3 scroll, 4 pinch
const char* const kTagNames[] = {"setup", "jump", "zoom", "scroll", "pinch"};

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

/// Full screen, and already that size before the compositor's reply. Left to
/// itself, Qt fits an unsized window around its children, and the viewport's
/// add-page button is below the last page: every page would be visible until
/// the reply arrives.
void showSized(DocumentViewport& vp)
{
    CanvasWidget::of(vp).resize(CanvasWidget::of(vp).screen()->size());
    CanvasWidget::of(vp).showFullScreen();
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
    // Criterion 3 ("never blank"): visible pages painted without their base.
    QVector<double> blankMs;  // finished episodes
    QVector<double> blankOpenMs;  // still blank when the phase ended
    QVector<DocumentViewport::BlankEpisode> blankEpisodes;  // finished, with context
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
        if (m_viewport) {  // it may be deleted first
            m_viewport->setPerfFrameSink({});
            m_viewport->stopBenchmark();
        }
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
        m_viewport->benchmarkTakeBlankEpisodes();  // drop unmeasured preparation
    }

    void inputEnded() { m_phases[m_current].inputEndNs = now(); }

    void end(double readyMs)
    {
        Phase& phase = m_phases[m_current];
        phase.endNs = now();
        phase.readyMs = readyMs;
        phase.rssKb = procStatusKb("VmRSS:");
        const DocumentViewport::BlankEpisodes blank = m_viewport->benchmarkTakeBlankEpisodes();
        phase.blankMs = blank.finishedMs;
        phase.blankOpenMs = blank.openMs;
        phase.blankEpisodes = blank.finished;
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

    QPointer<DocumentViewport> m_viewport;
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
    QWheelEvent ev(pos, CanvasWidget::of(vp).mapToGlobal(pos), QPoint(0, dy), QPoint(0, dy), Qt::NoButton,
                   Qt::NoModifier, phase, false);
    QCoreApplication::sendEvent(CanvasWidget::of(&vp), &ev);
}

/// The PDF text boxes of a notebook page (empty for image-only pages).
QVector<PdfTextBox> textBoxesOf(Document& doc, int pageIndex, QSizeF* pageSizePt)
{
    const Page* page = doc.page(pageIndex);
    if (!page || page->backgroundType != Page::BackgroundType::PDF || page->pdfPageNumber < 0) {
        return {};
    }
    const int pdfPage = doc.resolveSourcePageIndex(page->pdfSourceId, page->pdfPageNumber);
    PdfProvider* provider = doc.providerForSource(page->pdfSourceId);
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
    o["blank_episodes"] = p.blankMs.size();
    o["blank_max_ms"] = p.blankMs.isEmpty() ? 0.0 : *std::max_element(p.blankMs.begin(), p.blankMs.end());
    o["blank_over_100ms"] = static_cast<int>(std::count_if(p.blankMs.begin(), p.blankMs.end(),
                                                           [](double ms) { return ms > 100.0; }));
    o["blank_open"] = p.blankOpenMs.size();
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
    CanvasWidget vpWidget;
    DocumentViewport& vp = vpWidget.viewport();
    CanvasWidget::of(vp).setWindowTitle(QStringLiteral("SpeedyNote benchmark"));
    Recorder rec(&vp);

    // ----- Open -----
    rec.begin(QStringLiteral("open"), 0.0);
    doc = Document::createForPdf(pdfInfo.completeBaseName(), pdfInfo.absoluteFilePath());
    if (!doc) {
        out << "bench: failed to open " << pdfPath << Qt::endl;
        return 3;
    }
    vp.setDocument(doc.get());
    showSized(vp);
    QElapsedTimer exposeTimer;
    exposeTimer.start();
    while (!(CanvasWidget::of(vp).windowHandle() && CanvasWidget::of(vp).windowHandle()->isExposed()) && exposeTimer.elapsed() < 10000) {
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
        CanvasWidget::of(vp).grab().save(dir.filePath(tag + QStringLiteral("_settled.png")));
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
        CanvasWidget::of(vp).grab().save(dir.filePath(tag + QStringLiteral("_midscroll.png")));
        sendWheel(vp, 0, Qt::ScrollEnd);
        waitReady(vp);
        pump(300);
    }

    // ----- Report -----
    QScreen* screen = CanvasWidget::of(vp).screen();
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
    const PdfTileCache::Stats tiles = PdfTileCache::instance().stats();
    env["gui_thread_renders"] = tiles.guiThreadRenders;
    env["tile_workers"] = tiles.workerThreads;
    env["tiles_rendered"] = static_cast<double>(tiles.rendered);
    env["tile_aborts"] = static_cast<double>(tiles.aborts);
    env["tile_mean_render_ms"] = tiles.meanRenderMs;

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
    s << "\nPDF renders on the GUI thread: " << tiles.guiThreadRenders
      << " · tile workers: " << tiles.workerThreads << "\n\n"
      << "Never blank (a visible page painted without its base image):\n\n"
      << "| Phase | Zoom | Blank episodes | Longest (ms) | > 100 ms | Still blank at end |\n"
      << "|---|---|---|---|---|---|\n";
    for (const QJsonValue& v : phases) {
        const QJsonObject o = v.toObject();
        s << "| " << o["phase"].toString() << " | "
          << (o["zoom"].toDouble() > 0 ? QString::number(qRound(o["zoom"].toDouble() * 100)) + "%" : QStringLiteral("—"))
          << " | " << o["blank_episodes"].toInt() << " | " << fmt(o["blank_max_ms"].toDouble())
          << " | " << o["blank_over_100ms"].toInt() << " | " << o["blank_open"].toInt() << " |\n";
    }
    QFile summary(dir.filePath(QStringLiteral("summary.md")));
    if (summary.open(QIODevice::WriteOnly)) {
        summary.write(md.toUtf8());
    }
    out << md << Qt::endl;

    CanvasWidget::of(vp).hide();
    return 0;
}

int runSoak(const QString& pdfPath, const QString& outDir, const QString& label, int seconds)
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

    std::unique_ptr<Document> doc = Document::createForPdf(pdfInfo.completeBaseName(),
                                                           pdfInfo.absoluteFilePath());
    if (!doc) {
        out << "bench: failed to open " << pdfPath << Qt::endl;
        return 3;
    }
    CanvasWidget vpWidget;
    DocumentViewport& vp = vpWidget.viewport();
    CanvasWidget::of(vp).setWindowTitle(QStringLiteral("SpeedyNote soak"));
    vp.setDocument(doc.get());
    showSized(vp);
    QElapsedTimer exposeTimer;
    exposeTimer.start();
    while (!(CanvasWidget::of(vp).windowHandle() && CanvasWidget::of(vp).windowHandle()->isExposed()) && exposeTimer.elapsed() < 10000) {
        pump(5);
    }
    waitReady(vp);

    struct Sample {
        double t;
        double detailMb, detailBudgetMb, baseMb, baseBudgetMb, rssMb, zoom;
        int page;
    };
    QVector<Sample> samples;
    QElapsedTimer clock;
    clock.start();
    PdfTileCache& cache = PdfTileCache::instance();
    QTimer sampler;
    sampler.setInterval(500);
    QObject::connect(&sampler, &QTimer::timeout, [&] {
        const PdfTileCache::Stats st = cache.stats();
        samples.append({clock.elapsed() / 1000.0, st.detailBytes / 1048576.0,
                        st.detailBudget / 1048576.0, st.baseBytes / 1048576.0,
                        st.baseBudget / 1048576.0, procStatusKb("VmRSS:") / 1024.0,
                        vp.zoomLevel(), vp.currentPageIndex()});
    });

    Recorder rec(&vp);
    rec.begin(QStringLiteral("soak"), 0.0);
    sampler.start();

    // Fixed seed: every run performs the same action sequence. It starts with
    // the zoom extremes the criterion names, then random-walks.
    QRandomGenerator rng(20261215u);
    const QPointF centre = QRectF(vp.rect()).center();
    double zoomMin = vp.zoomLevel();
    double zoomMax = vp.zoomLevel();
    int actions = 0;
    const auto noteZoom = [&] {
        zoomMin = std::min(zoomMin, vp.zoomLevel());
        zoomMax = std::max(zoomMax, vp.zoomLevel());
    };
    vp.setBenchmarkTag(kTagSetup);
    for (const double z : {0.25, 1.0, 4.0, 10.0, 1.0}) {
        vp.benchmarkZoomAt(z, centre);
        noteZoom();
        waitReady(vp, 5000);
        pump(300);
    }
    while (clock.elapsed() < seconds * 1000LL) {
        ++actions;
        const int action = rng.bounded(4);
        vp.setBenchmarkTag(kTagJump + action);
        switch (action) {
        case 0:  // jump anywhere in the document
            vp.scrollToPage(rng.bounded(doc->pageCount()));
            pump(400);
            break;
        case 1: {  // zoom, log-uniform over 25% .. 1000%
            const double z = std::exp(std::log(0.25) + rng.generateDouble() * std::log(40.0));
            vp.benchmarkZoomAt(z, centre);
            pump(400);
            break;
        }
        case 2: {  // fast touchpad scroll, either direction
            const int dir = rng.bounded(2) ? 1 : -1;
            sendWheel(vp, 0, Qt::ScrollBegin);
            for (int i = 0; i < 45; ++i) {
                sendWheel(vp, dir * 3 * kScrollPx, Qt::ScrollUpdate);
                pump(kStepMs);
            }
            sendWheel(vp, 0, Qt::ScrollEnd);
            pump(300);
            break;
        }
        default: {  // pinch in or out
            const double step = rng.bounded(2) ? 1.02 : 1.0 / 1.02;
            vp.beginZoomGesture(centre);
            for (int i = 0; i < 30; ++i) {
                vp.updateZoomGesture(step, centre);
                pump(kStepMs);
            }
            vp.endZoomGesture();
            pump(300);
            break;
        }
        }
        noteZoom();
        if (actions % 4 == 0) {
            waitReady(vp, 3000);  // let the budgets fill now and then
        }
    }
    sampler.stop();
    rec.end(-1.0);
    const Phase& phase = rec.phases().first();
    const QJsonObject p = phaseJson(phase);

    // ----- Report -----
    double maxDetail = 0, maxDetailRatio = 0, maxBase = 0, maxBaseRatio = 0, maxRss = 0;
    int detailOver = 0, baseOver = 0;
    double rssFirstMin = 0, rssLastMin = 0;
    int nFirst = 0, nLast = 0;
    const double total = samples.isEmpty() ? 0.0 : samples.last().t;
    QJsonArray series;
    for (const Sample& s : samples) {
        maxDetail = std::max(maxDetail, s.detailMb);
        maxBase = std::max(maxBase, s.baseMb);
        maxRss = std::max(maxRss, s.rssMb);
        if (s.detailBudgetMb > 0) {
            maxDetailRatio = std::max(maxDetailRatio, s.detailMb / s.detailBudgetMb);
            detailOver += s.detailMb > s.detailBudgetMb ? 1 : 0;
        }
        if (s.baseBudgetMb > 0) {
            maxBaseRatio = std::max(maxBaseRatio, s.baseMb / s.baseBudgetMb);
            baseOver += s.baseMb > s.baseBudgetMb ? 1 : 0;
        }
        if (s.t >= 60.0 && s.t < 120.0) {
            rssFirstMin += s.rssMb;
            ++nFirst;
        }
        if (s.t >= total - 60.0) {
            rssLastMin += s.rssMb;
            ++nLast;
        }
        series.append(QJsonArray{s.t, s.detailMb, s.detailBudgetMb, s.baseMb, s.baseBudgetMb,
                                 s.rssMb, s.zoom, s.page});
    }
    rssFirstMin = nFirst ? rssFirstMin / nFirst : 0.0;
    rssLastMin = nLast ? rssLastMin / nLast : 0.0;
    const PdfTileCache::Stats st = cache.stats();
    const double blankMax = phase.blankMs.isEmpty()
        ? 0.0 : *std::max_element(phase.blankMs.begin(), phase.blankMs.end());

    QJsonObject root;
    root["label"] = label;
    root["pdf"] = pdfInfo.fileName();
    root["pages"] = doc->pageCount();
    root["seconds"] = total;
    root["actions"] = actions;
    root["zoom_min"] = zoomMin;
    root["zoom_max"] = zoomMax;
    root["detail_max_mb"] = maxDetail;
    root["detail_max_ratio"] = maxDetailRatio;
    root["detail_samples_over_budget"] = detailOver;
    root["base_max_mb"] = maxBase;
    root["base_max_ratio"] = maxBaseRatio;
    root["base_samples_over_budget"] = baseOver;
    root["rss_max_mb"] = maxRss;
    root["rss_minute2_mean_mb"] = rssFirstMin;
    root["rss_last_minute_mean_mb"] = rssLastMin;
    root["peak_rss_mb"] = procStatusKb("VmHWM:") / 1024.0;
    root["gui_thread_renders"] = st.guiThreadRenders;
    root["tiles_rendered"] = static_cast<double>(st.rendered);
    root["stale_drops"] = static_cast<double>(st.staleDrops);
    root["aborts"] = static_cast<double>(st.aborts);
    root["tile_workers"] = st.workerThreads;
    root["phase"] = p;
    QJsonArray episodes;  // one object per finished blank episode
    for (const DocumentViewport::BlankEpisode& e : phase.blankEpisodes) {
        QJsonObject o;
        o["ms"] = e.ms;
        o["first_content_ms"] = e.firstContentMs;
        o["page"] = e.page;
        o["zoom"] = e.zoom;
        o["scale_over_base"] = e.scaleOverBase;
        o["policy"] = e.policy;
        o["action"] = QString::fromLatin1(kTagNames[std::clamp(e.tag, 0, 4)]);
        o["queued"] = e.queued;
        o["in_flight"] = e.inFlight;
        o["cells"] = e.cells;
        o["exact_at_end"] = e.exactAtEnd;
        o["ended_by_base"] = e.endedByBase;
        episodes.append(o);
    }
    root["blank_episodes"] = episodes;
    root["samples"] = series;  // [t, detailMB, detailBudgetMB, baseMB, baseBudgetMB, rssMB, zoom, page]
    QFile json(dir.filePath(QStringLiteral("soak.json")));
    if (json.open(QIODevice::WriteOnly)) {
        json.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    }

    QString md;
    QTextStream s(&md);
    s << "## " << label << " soak: " << pdfInfo.fileName() << "\n\n"
      << fmt(total, 0) << " s, " << actions << " actions, zoom " << qRound(zoomMin * 100) << "%–"
      << qRound(zoomMax * 100) << "%, " << doc->pageCount() << " pages, " << samples.size()
      << " samples\n\n"
      << "| Measure | Value |\n|---|---|\n"
      << "| Detail tiles, max / budget (MB) | " << fmt(maxDetail) << " / "
      << fmt(samples.isEmpty() ? 0.0 : samples.last().detailBudgetMb) << " (max ratio "
      << fmt(maxDetailRatio, 2) << ", " << detailOver << " samples over) |\n"
      << "| Base images, max / budget (MB) | " << fmt(maxBase) << " / "
      << fmt(samples.isEmpty() ? 0.0 : samples.last().baseBudgetMb) << " (max ratio "
      << fmt(maxBaseRatio, 2) << ", " << baseOver << " samples over) |\n"
      << "| RSS: minute 2 mean / last minute mean / max (MB) | " << fmt(rssFirstMin, 0) << " / "
      << fmt(rssLastMin, 0) << " / " << fmt(maxRss, 0) << " |\n"
      << "| Peak RSS (MB) | " << fmt(root["peak_rss_mb"].toDouble(), 0) << " |\n"
      << "| PDF renders on the GUI thread | " << st.guiThreadRenders << " |\n"
      << "| Tiles rendered / stale drops / aborts | " << st.rendered << " / " << st.staleDrops
      << " / " << st.aborts << " |\n"
      << "| Tile workers | " << st.workerThreads << " |\n"
      << "| Blank episodes / longest (ms) / > 100 ms / still blank | " << phase.blankMs.size()
      << " / " << fmt(blankMax) << " / " << p["blank_over_100ms"].toInt() << " / "
      << phase.blankOpenMs.size() << " |\n"
      << "| Max GUI stall (ms) / stalls > 50 ms | " << fmt(phase.maxStallActiveMs) << " / "
      << phase.stallsOver50 << " |\n"
      << "| Paint p50 / p95 / max (ms) | " << fmt(p["paint_p50_ms"].toDouble()) << " / "
      << fmt(p["paint_p95_ms"].toDouble()) << " / " << fmt(p["paint_max_ms"].toDouble()) << " |\n";
    // Long blanks (> 100 ms) broken down by what was going on.
    {
        const auto row = [&](const QString& name, auto pred) {
            QVector<double> ms;
            int all = 0;
            for (const auto& e : phase.blankEpisodes) {
                if (pred(e)) {
                    ++all;
                    if (e.ms > 100.0) ms.append(e.ms);
                }
            }
            s << "| " << name << " | " << all << " | " << ms.size() << " | "
              << (ms.isEmpty() ? QStringLiteral("—") : fmt(percentile(ms, 0.5), 0)) << " | "
              << (ms.isEmpty() ? QStringLiteral("—") : fmt(*std::max_element(ms.begin(), ms.end()), 0))
              << " |\n";
        };
        using E = DocumentViewport::BlankEpisode;
        const double ratio = PdfTileCache::kBaseFirstRatio;
        s << "\nBlank episodes by context (all / > 100 ms / median and max of those, ms):\n\n"
          << "| Context | All | > 100 ms | Median | Max |\n|---|---|---|---|---|\n";
        for (int tag = 0; tag <= 4; ++tag) {
            row(QStringLiteral("action: ") + QString::fromLatin1(kTagNames[tag]),
                [tag](const E& e) { return e.tag == tag; });
        }
        row(QStringLiteral("policy: gesture"), [](const E& e) { return e.policy == 0; });
        row(QStringLiteral("policy: scrolling"), [](const E& e) { return e.policy == 1; });
        row(QStringLiteral("policy: settled"), [](const E& e) { return e.policy == 2; });
        row(QStringLiteral("path: base final (zoomed out)"), [](const E& e) { return e.scaleOverBase <= 1.0; });
        row(QStringLiteral("path: tiles first (1–2× base)"),
            [ratio](const E& e) { return e.scaleOverBase > 1.0 && e.scaleOverBase < ratio; });
        row(QStringLiteral("path: base first (≥ 2× base)"), [ratio](const E& e) { return e.scaleOverBase >= ratio; });
        row(QStringLiteral("fully blank at first, content later"), [](const E& e) { return e.firstContentMs > 0.0; });
        row(QStringLiteral("partly covered from the start"), [](const E& e) { return e.firstContentMs == 0.0; });
        row(QStringLiteral("nothing drawn until covered"), [](const E& e) { return e.firstContentMs < 0.0; });
        row(QStringLiteral("ended by base"), [](const E& e) { return e.endedByBase; });
        row(QStringLiteral("ended by tiles completing"), [](const E& e) { return !e.endedByBase; });
        // The snapshot is taken just after this page queued its own work.
        row(QStringLiteral("nothing in flight at start"), [](const E& e) { return e.inFlight == 0; });
        row(QStringLiteral("a render in flight at start"), [](const E& e) { return e.inFlight > 0; });
        row(QStringLiteral("queue at start > 10 jobs"), [](const E& e) { return e.queued > 10; });
    }
    QFile summary(dir.filePath(QStringLiteral("soak.md")));
    if (summary.open(QIODevice::WriteOnly)) {
        summary.write(md.toUtf8());
    }
    out << md << Qt::endl;
    CanvasWidget::of(vp).hide();
    return 0;
}

// ============================================================================
// R1 Task 0.2: page-count scaling benchmark
// ============================================================================
namespace {

/// One N-page vector PDF (no fonts): a few shapes per page, page-dependent.
bool writeVectorPdf(const QString& path, int pages)
{
    fz_context* ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    bool ok = true;
    pdf_document* doc = nullptr;
    fz_var(doc);
    fz_try(ctx) {
        doc = pdf_create_document(ctx);
        for (int i = 0; i < pages; ++i) {
            pdf_obj* resources = pdf_new_dict(ctx, doc, 1);
            fz_buffer* contents = fz_new_buffer(ctx, 128);
            fz_append_printf(ctx, contents,
                             "0 g %d 600 200 100 re f 0.2 0.3 0.8 rg 72 %d 400 20 re f "
                             "0 G 2 w 72 200 m 540 %d l S\n",
                             72 + (i % 7) * 30, 300 + (i % 11) * 10, 250 + (i % 5) * 40);
            pdf_obj* page = pdf_add_page(ctx, doc, fz_make_rect(0, 0, 612, 792), 0, resources, contents);
            pdf_insert_page(ctx, doc, -1, page);
            pdf_drop_obj(ctx, page);
            pdf_drop_obj(ctx, resources);
            fz_drop_buffer(ctx, contents);
        }
        pdf_save_document(ctx, doc, path.toUtf8().constData(), nullptr);
    }
    fz_always(ctx) {
        pdf_drop_document(ctx, doc);
    }
    fz_catch(ctx) {
        ok = false;
    }
    fz_drop_context(ctx);
    return ok;
}

VectorStroke scalingStroke(QPointF from, QPointF to)
{
    VectorStroke stroke;
    stroke.color = Qt::black;
    stroke.baseThickness = 3.0;
    for (int i = 0; i <= 16; ++i) {
        StrokePoint pt;
        pt.pos = from + (to - from) * (i / 16.0);
        pt.pressure = 1.0;
        stroke.points.append(pt);
    }
    stroke.updateBoundingBox();
    return stroke;
}

enum class Kind { Paged, Pdf, Imported, Edgeless, EdgelessWide };

bool isEdgeless(Kind k)
{
    return k == Kind::Edgeless || k == Kind::EdgelessWide;
}

const char* kindName(Kind k)
{
    switch (k) {
    case Kind::Paged: return "paged";
    case Kind::Pdf: return "pdf";
    case Kind::Imported: return "imported";
    case Kind::Edgeless: return "edgeless";
    case Kind::EdgelessWide: return "edgeless-wide";
    }
    return "?";
}

/// Build and save one notebook. Returns the bundle path, or empty on failure.
QString buildScalingNotebook(const QString& root, Kind kind, int n)
{
    const QString bundle = QDir(root).filePath(QStringLiteral("%1-%2.snb").arg(kindName(kind)).arg(n));
    QDir(bundle).removeRecursively();
    std::unique_ptr<Document> doc;
    if (kind == Kind::Paged) {
        doc = Document::createNew(QStringLiteral("Scaling"));
        while (doc->pageCount() < n) {
            doc->addPage();
        }
        for (int i = 0; i < n; ++i) {
            Page* page = doc->page(i);
            page->backgroundType = Page::BackgroundType::Lines;
            for (int s = 0; s < 3; ++s) {
                page->activeLayer()->addStroke(
                    scalingStroke(QPointF(80, 120 + s * 90), QPointF(600, 150 + s * 90)));
            }
            doc->markPageDirty(i);
        }
    } else if (kind == Kind::Pdf) {
        const QString pdf = QDir(root).filePath(QStringLiteral("vector-%1.pdf").arg(n));
        if (!QFileInfo::exists(pdf) && !writeVectorPdf(pdf, n)) {
            return QString();
        }
        doc = Document::createForPdf(QStringLiteral("Scaling"), pdf);
        if (!doc) {
            return QString();
        }
        // Like real PDF notebooks: annotations on a few pages, the rest pristine.
        for (int i = 0; i < n; i += 100) {
            doc->page(i)->activeLayer()->addStroke(scalingStroke(QPointF(80, 120), QPointF(600, 150)));
            doc->markPageDirty(i);
        }
    } else if (kind == Kind::Imported) {
        // All pages but the first are those of a PDF notebook, copied into this one
        const QString pdf = QDir(root).filePath(QStringLiteral("vector-%1.pdf").arg(n));
        if (!QFileInfo::exists(pdf) && !writeVectorPdf(pdf, n)) {
            return QString();
        }
        const std::unique_ptr<Document> source = Document::createForPdf(QStringLiteral("Source"), pdf);
        doc = Document::createNew(QStringLiteral("Scaling"));
        QStringList pages;
        for (int i = 0; i < source->pageCount(); ++i) {
            pages.append(source->pageUuidAt(i));
        }
        doc->importPagesFrom(source.get(), pages, 1);
        return doc->saveBundle(bundle, /*finalize=*/true) ? bundle : QString();
    } else {
        doc = Document::createNew(QStringLiteral("Scaling"), Document::Mode::Edgeless);
        // One row of tiles: every tile's neighbourhood looks the same at every
        // N, so the scroll start (1,0) and the navigation target (6,0) cost the
        // same and only the number of other tiles changes.
        for (int i = 0; i < n; ++i) {
            Page* tile = doc->getOrCreateTile(i, 0);
            tile->activeLayer()->addStroke(scalingStroke(QPointF(100, 300), QPointF(900, 360)));
        }
        if (kind == Kind::EdgelessWide) {
            // Seen in every step, and must not make other tiles be looked at
            auto wide = std::make_unique<ImageObject>();
            QPixmap picture(200, 2);
            picture.fill(QColor(200, 220, 240));
            wide->setPixmap(picture);
            wide->position = QPointF(500, 500);
            wide->size = QSizeF(20000, 200);
            doc->getTile(0, 0)->addObject(std::move(wide));
            doc->markTileDirty({0, 0});
        }
    }
    if (!doc->saveBundle(bundle)) {
        return QString();
    }
    return bundle;
}

double medianOf(QVector<double> v)
{
    if (v.isEmpty()) return -1.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

PointerEvent scalingPointer(DocumentViewport& vp, PointerEvent::Type type, QPointF pos)
{
    PointerEvent pe;
    pe.type = type;
    pe.source = PointerEvent::Stylus;
    pe.viewportPos = pos;
    pe.button = Qt::LeftButton;
    pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
    pe.pressure = 1.0;
    pe.pageHit = vp.viewportToPage(pos);
    return pe;
}

struct OpSpec {
    const char* name;
    const char* owner;  // R1 = viewport, N1 = document layer, S1 = format, info = not gated
};

const OpSpec kOps[] = {
    {"open_document", "S1"},      // manifest parse: O(N) small allowed (Q0.2)
    {"first_frame", "R1"},
    {"pdf_final", "info"},        // + PDF engine open on the tile worker (O(N) page map)
    {"index_ready", "info"},      // in the background: until it is known what is on which page
    {"link_markers", "N1"},       // what the scroll bar asks for then
    {"source_bands", "N1"},       // and where the pages of which PDF are
    {"scroll_paint_p95", "R1"},
    {"navigate_far", "R1"},
    {"turn_paint_p95", "R1"},     // paged: five pages on, one after the other
    {"change_layout", "R1"},      // and then another way to arrange the pages
    {"draw_stroke", "R1"},
    {"zoom_to_floor", "R1"},      // edgeless: as far out as it goes, until all is loaded
    {"floor_paint_p95", "R1"},    // and a pan there
    {"save_after_stroke", "S1"},
    {"insert_page", "N1"},
    {"move_page", "N1"},
    {"delete_page", "N1"},
    {"outline_targets", "N1"},    // where 500 entries of an outline lead, after a page was added
    {"save_after_structure", "S1"},
    {"close_checks", "N1"},       // needsMaterialization + cleanUpInBackground
    {"close_background", "info"}, // the rest of it
    {"gpu_memory_kb", "R1"},      // the most after any of the steps; 0 on the CPU
};

} // namespace

int runScaling(const QString& outDir, const QString& label)
{
    QTextStream out(stdout);
    const QString dirPath = outDir.isEmpty() ? QStringLiteral("bench-scaling") : outDir;
    QDir().mkpath(dirPath);
    const QString work = QDir(dirPath).filePath(QStringLiteral("notebooks"));
    QDir().mkpath(work);

    QVector<int> sizes;
    const QString env = qEnvironmentVariable("SPEEDYNOTE_SCALING_NS", QStringLiteral("10,1000,5000"));
    for (const QString& part : env.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        sizes.append(part.trimmed().toInt());
    }
    // Empty: all. Several processes with one each are done sooner.
    const QStringList only =
        qEnvironmentVariable("SPEEDYNOTE_SCALING_KINDS").split(QLatin1Char(','), Qt::SkipEmptyParts);
    QVector<Kind> kinds;
    for (Kind kind : {Kind::Paged, Kind::Pdf, Kind::Imported, Kind::Edgeless, Kind::EdgelessWide}) {
        if (only.isEmpty() || only.contains(QLatin1String(kindName(kind)))) {
            kinds.append(kind);
        }
    }
    // Such as "sideways" or "single two cover right" (PageLayout, and right to left)
    const QString arranged = qEnvironmentVariable("SPEEDYNOTE_SCALING_LAYOUT", QStringLiteral("down"));
    const PageLayout layout = PageLayout::fromString(arranged);
    constexpr int kReps = 3;

    // results[kind][op][n] = median ms
    QJsonObject results;
    for (Kind kind : std::as_const(kinds)) {
        QJsonObject perKind;
        for (int n : sizes) {
            QElapsedTimer build;
            build.start();
            const QString bundle = buildScalingNotebook(work, kind, n);
            if (bundle.isEmpty()) {
                out << "scaling: could not build " << kindName(kind) << " N=" << n << Qt::endl;
                return 3;
            }
            out << "scaling: built " << kindName(kind) << " N=" << n << " in " << build.elapsed()
                << " ms" << Qt::endl;

            QHash<QString, QVector<double>> samples;
            for (int rep = 0; rep < kReps; ++rep) {
                QElapsedTimer t;
                t.start();
                std::unique_ptr<Document> doc = Document::loadBundle(bundle);
                samples["open_document"].append(t.nsecsElapsed() / 1e6);
                if (!doc) {
                    out << "scaling: could not open " << bundle << Qt::endl;
                    return 3;
                }
                const bool edgeless = isEdgeless(kind);
                doc->pageLayout = layout;
                doc->rightToLeft = arranged.contains(QLatin1String("right"));

                auto vp = CanvasWidget::createOwned();
                Recorder rec(vp.get());
                CanvasWidget::of(vp)->resize(1200, 800);
                // From binding the document: the first painted frame (viewport
                // work), then until the visible PDF is final. The latter includes
                // the PDF engine opening the file on its worker, which for MuPDF
                // builds a page map linear in the page count -- an open cost.
                rec.begin(QStringLiteral("first_frame"), 0.0);
                t.restart();
                vp->setDocument(doc.get());
                CanvasWidget::of(vp)->show();
                while (rec.framesSinceSettleStart() == 0 && t.elapsed() < 10000) {
                    pump(1);
                }
                samples["first_frame"].append(t.nsecsElapsed() / 1e6);
                while (!vp->benchmarkPdfVisibleReady() && t.elapsed() < 10000) {
                    pump(1);
                }
                if (kind == Kind::Pdf || kind == Kind::Imported) {
                    samples["pdf_final"].append(t.nsecsElapsed() / 1e6);
                }
                rec.end(-1);

                while (!doc->isIndexReady() && t.elapsed() < 10000) {
                    pump(1);
                }
                samples["index_ready"].append(t.nsecsElapsed() / 1e6);
                if (!edgeless) {
                    t.restart();
                    const QVector<Document::PageLinkMarker> markers = doc->pageLinkMarkers();
                    Q_UNUSED(markers)
                    samples["link_markers"].append(t.nsecsElapsed() / 1e6);
                    t.restart();
                    const QVector<Document::SourceRun> runs = doc->sourceRuns();
                    Q_UNUSED(runs)
                    samples["source_bands"].append(t.nsecsElapsed() / 1e6);
                }

                // Scroll / pan in the middle of the document.
                if (!edgeless) {
                    vp->scrollToPage(doc->pageCount() / 2);
                } else {
                    vp->setPanOffset(QPointF(1024.0, 0.0));  // tile (1,0)
                }
                waitReady(*vp);
                pump(200);
                rec.begin(QStringLiteral("scroll"), 1.0);
                sendWheel(*vp, 0, Qt::ScrollBegin);
                for (int i = 0; i < 60; ++i) {
                    sendWheel(*vp, -12, Qt::ScrollUpdate);
                    pump(16);
                }
                sendWheel(*vp, 0, Qt::ScrollEnd);
                rec.inputEnded();
                rec.end(waitSettled(*vp, rec));
                samples["scroll_paint_p95"].append(phaseJson(rec.phases().last())["paint_p95_ms"].toDouble());
                qint64 gpuBytes = vp->benchmarkGpuBytes();
                const auto noteGpuBytes = [&] { gpuBytes = qMax(gpuBytes, vp->benchmarkGpuBytes()); };

                // Navigate: a fixed 9-page jump at the far end of the document,
                // so the work is the same at every N (prefetched neighbours
                // included) and only the page indices grow.
                if (!edgeless) {
                    vp->scrollToPage(doc->pageCount() - 10);
                    waitReady(*vp);
                    pump(300);
                }
                t.restart();
                if (!edgeless) {
                    vp->scrollToPage(doc->pageCount() - 1);
                } else {
                    vp->setPanOffset(QPointF(6 * 1024.0, 0.0));  // tile (6,0): same jump at every N
                }
                CanvasWidget::of(vp)->repaint();
                waitReady(*vp);
                samples["navigate_far"].append(t.nsecsElapsed() / 1e6);
                noteGpuBytes();
                if (!edgeless) {
                    vp->scrollToPage(doc->pageCount() / 2);
                    waitReady(*vp);
                    pump(300);
                    rec.begin(QStringLiteral("turn"), 1.0);
                    for (int i = 0; i < 5; ++i) {
                        vp->turnPage(i < 3 ? 1 : -1);
                        pump(320);  // longer than a page slides
                    }
                    rec.inputEnded();
                    rec.end(waitSettled(*vp, rec));
                    samples["turn_paint_p95"].append(
                        phaseJson(rec.phases().last())["paint_p95_ms"].toDouble());
                    t.restart();
                    PageLayout other = layout;
                    other.across = layout.across == PageLayout::Across::One ? PageLayout::Across::Two
                                                                            : PageLayout::Across::One;
                    vp->setPageLayout(other);
                    CanvasWidget::of(vp)->repaint();
                    samples["change_layout"].append(t.nsecsElapsed() / 1e6);
                    vp->setPageLayout(layout);
                    vp->scrollToPage(doc->pageCount() - 1);
                    waitReady(*vp);
                }

                // Draw one stroke where the viewport is.
                vp->setCurrentTool(ToolType::Pen);
                const QPointF a(300, 300);
                const QPointF b(700, 360);
                t.restart();
                vp->benchmarkPointer(scalingPointer(*vp, PointerEvent::Press, a));
                for (int i = 1; i <= 20; ++i) {
                    vp->benchmarkPointer(scalingPointer(*vp, PointerEvent::Move, a + (b - a) * (i / 20.0)));
                }
                vp->benchmarkPointer(scalingPointer(*vp, PointerEvent::Release, b));
                CanvasWidget::of(vp)->repaint();
                samples["draw_stroke"].append(t.nsecsElapsed() / 1e6);

                if (edgeless) {
                    // Tiles 2 to 8 at every N, the rows above and below empty
                    t.restart();
                    vp->setZoomLevel(0.01);
                    vp->setPanOffset(QPointF(2.2 * 1024.0, -1024.0));
                    CanvasWidget::of(vp)->repaint();
                    while (vp->benchmarkPending() > 0 && t.elapsed() < 10000) {
                        pump(1);
                    }
                    samples["zoom_to_floor"].append(t.nsecsElapsed() / 1e6);
                    rec.begin(QStringLiteral("floor"), vp->zoomLevel());
                    sendWheel(*vp, 0, Qt::ScrollBegin);
                    for (int i = 0; i < 30; ++i) {
                        sendWheel(*vp, i < 15 ? -12 : 12, Qt::ScrollUpdate);
                        pump(16);
                    }
                    sendWheel(*vp, 0, Qt::ScrollEnd);
                    rec.inputEnded();
                    rec.end(waitSettled(*vp, rec));
                    samples["floor_paint_p95"].append(
                        phaseJson(rec.phases().last())["paint_p95_ms"].toDouble());
                    noteGpuBytes();
                }

                t.restart();
                doc->saveBundle(bundle);
                samples["save_after_stroke"].append(t.nsecsElapsed() / 1e6);

                if (!edgeless) {
                    const int mid = doc->pageCount() / 2;
                    doc->notebookPageIndexForPdfPage(0);  // as the outline panel did on opening
                    t.restart();
                    doc->insertPage(mid);
                    vp->notifyDocumentStructureChanged(mid);
                    CanvasWidget::of(vp)->repaint();
                    samples["insert_page"].append(t.nsecsElapsed() / 1e6);
                    if (kind != Kind::Paged) {
                        QString source;
                        int page = -1;
                        doc->pdfBindingWithoutLoading(1, source, page);
                        t.restart();
                        for (int i = 0; i < 500; ++i) {
                            doc->notebookPageIndexForSourcePage(source, i * n / 500);
                        }
                        samples["outline_targets"].append(t.nsecsElapsed() / 1e6);
                    }
                    t.restart();
                    doc->saveBundle(bundle);
                    samples["save_after_structure"].append(t.nsecsElapsed() / 1e6);

                    t.restart();
                    doc->movePage(mid, mid + 1);
                    vp->notifyDocumentStructureChanged(mid);
                    CanvasWidget::of(vp)->repaint();
                    samples["move_page"].append(t.nsecsElapsed() / 1e6);
                    t.restart();
                    doc->saveBundle(bundle);
                    samples["save_after_structure"].append(t.nsecsElapsed() / 1e6);

                    t.restart();
                    doc->removePage(mid + 1);
                    vp->notifyDocumentStructureChanged(mid + 1);
                    CanvasWidget::of(vp)->repaint();
                    samples["delete_page"].append(t.nsecsElapsed() / 1e6);
                    t.restart();
                    doc->saveBundle(bundle);
                    samples["save_after_structure"].append(t.nsecsElapsed() / 1e6);
                }

                // What closing a tab runs (MainWindow / DocumentManager).
                t.restart();
                const bool materialize = doc->needsMaterialization();
                Q_UNUSED(materialize)
                doc->cleanUpInBackground();
                samples["close_checks"].append(t.nsecsElapsed() / 1e6);
                IndexWork::finish();
                samples["close_background"].append(t.nsecsElapsed() / 1e6);
                noteGpuBytes();
                samples["gpu_memory_kb"].append(gpuBytes / 1024.0);

                CanvasWidget::of(vp)->hide();
                vp.reset();
                doc.reset();
                pump(20);
            }

            QJsonObject perN;
            for (auto it = samples.cbegin(); it != samples.cend(); ++it) {
                perN[it.key()] = medianOf(it.value());
            }
            perKind[QString::number(n)] = perN;
        }
        results[QString::fromLatin1(kindName(kind))] = perKind;
    }

    // ----- Report -----
    const int nMin = sizes.isEmpty() ? 0 : *std::min_element(sizes.begin(), sizes.end());
    const int nMax = sizes.isEmpty() ? 0 : *std::max_element(sizes.begin(), sizes.end());
    QString md;
    QTextStream s(&md);
    s << "## " << label << ": page-count scaling (R1 Task 0.2), " << arranged << "\n\n"
      << "Median of " << kReps << " runs, ms (memory: KB). Rule (Q0.2): an operation at N=" << nMax
      << " stays within 10% of N=" << nMin << " plus 2 ms or KB; open_document may grow (small"
      << " O(N) read allowed). Owner: R1 viewport, N1 document layer, S1 format.\n";
    QJsonObject verdicts;
    for (Kind kind : std::as_const(kinds)) {
        const QJsonObject perKind = results[QString::fromLatin1(kindName(kind))].toObject();
        s << "\n### " << kindName(kind) << "\n\n| Operation | Owner |";
        for (int n : sizes) s << " N=" << n << " |";
        s << " Flat? |\n|---|---|";
        for (int i = 0; i < sizes.size(); ++i) s << "---|";
        s << "---|\n";
        for (const OpSpec& op : kOps) {
            const QString key = QString::fromLatin1(op.name);
            if (!perKind[QString::number(nMin)].toObject().contains(key)) {
                continue;  // not applicable to this kind
            }
            s << "| " << op.name << " | " << op.owner << " |";
            for (int n : sizes) {
                s << " " << fmt(perKind[QString::number(n)].toObject()[key].toDouble(), 1) << " |";
            }
            const double small = perKind[QString::number(nMin)].toObject()[key].toDouble();
            const double large = perKind[QString::number(nMax)].toObject()[key].toDouble();
            QString verdict;
            if (key == QLatin1String("open_document") || QLatin1String(op.owner) == QLatin1String("info")) {
                verdict = QStringLiteral("info (%1 µs/page)")
                              .arg(nMax > nMin ? (large - small) * 1000.0 / (nMax - nMin) : 0.0, 0, 'f', 1);
            } else {
                verdict = large <= small * 1.10 + 2.0 ? QStringLiteral("yes") : QStringLiteral("**NO**");
            }
            verdicts[QStringLiteral("%1/%2").arg(kindName(kind), key)] = verdict;
            s << " " << verdict << " |\n";
        }
    }
    QJsonObject root;
    root["label"] = label;
    root["layout"] = arranged;
    root["sizes"] = QJsonArray::fromVariantList([&] { QVariantList l; for (int n : sizes) l << n; return l; }());
    root["results"] = results;
    root["verdicts"] = verdicts;
    root["platform"] = QGuiApplication::platformName();
    root["cpus"] = QThread::idealThreadCount();
    root["date"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    QFile json(QDir(dirPath).filePath(QStringLiteral("scaling.json")));
    if (json.open(QIODevice::WriteOnly)) {
        json.write(QJsonDocument(root).toJson());
    }
    QFile summary(QDir(dirPath).filePath(QStringLiteral("scaling.md")));
    if (summary.open(QIODevice::WriteOnly)) {
        summary.write(md.toUtf8());
    }
    out << md << Qt::endl;
    QDir(work).removeRecursively();  // the notebooks are large and regenerated each run
    return 0;
}

// ============================================================================
// --bench-pan (R3 Task 2.1): presented frames during pan and pinch
// ============================================================================

namespace {

constexpr double kPanSeconds = 4.0;
constexpr double kPinchSeconds = 4.0;
constexpr double kPanSpeedPx = 1000.0;  // logical px per second on screen
constexpr double kPinchScale = 1.8;     // out to 1.8x and back
constexpr double kFlings = 6;           // up and down in turns
constexpr double kFlingSeconds = 1.2;   // from one to the next
constexpr double kFlingTouch = 0.12;    // the finger is down
constexpr double kFlingSpeedPx = 2000.0;
constexpr double kWriteSeconds = 4.0;
constexpr double kWordSeconds = 0.5;    // then the pen is lifted for a fifth of that

qint64 monoNs()
{
#ifdef Q_OS_LINUX
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);  // the clock wp_presentation reports in
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
#else
    static QElapsedTimer clock = [] { QElapsedTimer t; t.start(); return t; }();
    return clock.nsecsElapsed();
#endif
}

/// CPU time of the process or the calling thread in ns; -1 where unsupported.
qint64 cpuNs(bool thread)
{
#ifdef Q_OS_LINUX
    timespec ts;
    clock_gettime(thread ? CLOCK_THREAD_CPUTIME_ID : CLOCK_PROCESS_CPUTIME_ID, &ts);
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
#else
    Q_UNUSED(thread)
    return -1;
#endif
}

/// The Wayland compositor's pid if it is ours to read (same user), else -1.
qint64 findCompositorPid(QString* name)
{
#ifdef Q_OS_LINUX
    static const char* const kNames[] = {"kwin_wayland", "gnome-shell", "sway", "weston",
                                         "Hyprland", "labwc", "phoc", "mutter"};
    const QStringList pids = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs);
    for (const QString& pid : pids) {
        bool ok = false;
        const qint64 n = pid.toLongLong(&ok);
        if (!ok) {
            continue;
        }
        QFile comm(QStringLiteral("/proc/%1/comm").arg(pid));
        if (!comm.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray c = comm.readAll().trimmed();
        for (const char* k : kNames) {
            if (c == k && QFile::exists(QStringLiteral("/proc/%1/stat").arg(pid))) {
                *name = QString::fromLatin1(c);
                return n;
            }
        }
    }
#endif
    Q_UNUSED(name)
    return -1;
}

/// utime + stime of @p pid in ms; -1 if unreadable.
double processCpuMs(qint64 pid)
{
#ifdef Q_OS_LINUX
    if (pid <= 0) {
        return -1.0;
    }
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly)) {
        return -1.0;
    }
    const QByteArray s = f.readAll();
    const int close = s.lastIndexOf(')');  // comm may contain spaces
    const QList<QByteArray> fields = s.mid(close + 2).split(' ');
    if (fields.size() < 13) {
        return -1.0;
    }
    // After "pid (comm) ": field 3 is index 0, so utime (14) is 11, stime (15) is 12.
    const double ticks = fields[11].toDouble() + fields[12].toDouble();
    return ticks * 1000.0 / sysconf(_SC_CLK_TCK);
#else
    Q_UNUSED(pid)
    return -1.0;
#endif
}

// ----- Synthetic notebooks -----------------------------------------------------

/// 2,300 dots 5 mm apart, and slanted lines through them.
QVector<PageBackground::Item> dotPaper(const QSizeF& size)
{
    using Item = PageBackground::Item;
    constexpr qreal step = 18.9;
    const int columns = int(size.width() / step), rows = int(size.height() / step);
    const QColor colour(150, 170, 200);
    QVector<Item> items;
    items << Item::dot({step / 2, step / 2}, 1.2, colour).repeated(columns, step, rows, step);
    items << Item::line({-size.height(), 0}, {0, size.height()}, colour)
                 .repeated(int((size.width() + size.height()) / (4 * step)), 4 * step, 1, 0);
    return items;
}

/// A 3 megapixel image, 30 lines of text, two highlights and some handwriting.
void addPanObjects(Page* page, int number)
{
    static QHash<int, QImage> pictures;  // few, because writing them takes longest
    QImage& picture = pictures[number % 4];
    if (picture.isNull()) {
        picture = QImage(2000, 1500, QImage::Format_RGB32);
        QPainter p(&picture);
        QLinearGradient sky(0, 0, 2000, 1500);
        sky.setColorAt(0, QColor::fromHsv(number * 80, 120, 240));
        sky.setColorAt(1, QColor::fromHsv(number * 80 + 40, 200, 90));
        p.fillRect(picture.rect(), sky);
        p.setRenderHint(QPainter::Antialiasing);
        for (int i = 0; i < 60; ++i) {
            p.setPen(QPen(QColor::fromHsv((i * 37) % 360, 160, 200), 4));
            p.drawEllipse(QPointF(1000, 750), 20.0 + 14 * i, 12.0 + 11 * i);
        }
    }
    auto image = std::make_unique<ImageObject>();
    image->setPixmap(QPixmap::fromImage(picture));
    image->position = QPointF(60, 60);
    image->size = QSizeF(560, 420);
    page->addObject(std::move(image));
    auto text = std::make_unique<TextBoxObject>();
    for (int i = 0; i < 30; ++i) {
        text->text += QStringLiteral("%1. Some **notes** about page %2, a line of text\n")
                          .arg(i + 1).arg(number + 1);
    }
    text->fontSize = 14;
    text->textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
    text->reflowToWidth(560);
    text->position = QPointF(60, 500);
    page->addObject(std::move(text));
    for (const HighlightRegion::Style style :
         {HighlightRegion::Style::Cover, HighlightRegion::Style::DottedUnderline}) {
        auto link = std::make_unique<LinkObject>();
        const qreal y = style == HighlightRegion::Style::Cover ? 520 : 620;
        link->setRegionFromPageRects({QRectF(80, y, 500, 18), QRectF(80, y + 20, 300, 18)});
        link->region.style = style;
        link->region.color = QColor(255, 200, 0, HighlightRegion::DEFAULT_OPACITY);
        link->descriptionUserEdited = true;
        page->addObject(std::move(link));
    }
    for (int row = 0; row < 12; ++row) {
        VectorStroke stroke;
        stroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        stroke.color = QColor(20, 30, 70);
        stroke.baseThickness = 2.2;
        for (int k = 0; k < 200; ++k) {
            StrokePoint pt;
            pt.pos = QPointF(60 + 3 * k, 80 + 80 * row + 8 * std::sin(k * 0.5));
            pt.pressure = 0.7;
            stroke.points.append(pt);
        }
        stroke.updateBoundingBox();
        page->activeLayer()->addStroke(stroke);
    }
}

/// 200 text boxes: old ones with Markdown, or @p styled ones, each with a formula
void addPanBoxes(Page* page, int number, bool styled)
{
    static const char* const formulas[] = {"x_n^2", "\\frac{1}{n}", "\\sqrt{a+b}", "\\sum_{k=1}^n k", "\\int_0^1 f", "\\alpha\\le\\beta"};
    for (int i = 0; i < 200; ++i) {
        auto box = std::make_unique<TextBoxObject>();
        box->fontSize = 9;
        box->textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
        if (styled) {
            TextPiece words, bold, formula;
            words.text = QStringLiteral("No. %1 ").arg(number * 200 + i);
            bold.text = QStringLiteral("words ");
            bold.bold = true;
            bold.color = QColor::fromHsv((i * 37) % 360, 200, 150);
            formula.text = QLatin1String(formulas[(i + number) % 6]);
            formula.formula = TextPiece::Formula::Line;
            TextParagraph first, second;
            first.pieces = {words, bold};
            second.pieces = {formula};
            box->setStyled(StyledText({first, second}));
        } else {
            box->text = QStringLiteral("No. %1 **words**\n- a line").arg(number * 200 + i);
        }
        box->reflowToWidth(74);
        box->position = QPointF(20 + 78 * (i % 10), 20 + 51 * (i / 10));
        page->addObject(std::move(box));
    }
}

/// "ink": 24 lined pages of dense handwriting. "layers": the same, with every
/// other stroke in a layer of half opacity. "template": the same as "ink" on
/// isometric dot paper. "objects": a large image, a long text box, highlights and
/// a little ink on each page. "blank", "boxes", "formulas": nothing, or 200 text
/// boxes on each page. "cards": 50 annotations, pinned beside the page. "edgeless": 3 x 6 dense tiles. "overview": 8 x 26.
QString buildPanNotebook(const QString& root, const QString& kind)
{
    const QString bundle = QDir(root).filePath(QStringLiteral("pan-%1.snb").arg(kind));
    QDir(bundle).removeRecursively();
    QRandomGenerator rng(20261221);  // fixed: identical notebooks every run
    std::unique_ptr<Document> doc;
    const bool overview = kind == QLatin1String("overview");
    if (!overview && kind != QLatin1String("edgeless")) {
        doc = Document::createNew(QStringLiteral("Pan ink"));
        while (doc->pageCount() < 24) {
            doc->addPage();
        }
        for (int i = 0; i < doc->pageCount(); ++i) {
            Page* page = doc->page(i);
            page->backgroundType = kind == QLatin1String("template")
                ? Page::BackgroundType::Custom : Page::BackgroundType::Lines;
            if (kind == QLatin1String("objects")) {
                addPanObjects(page, i);
                doc->markPageDirty(i);
                continue;
            }
            if (kind == QLatin1String("cards")) {
                for (int n = 0; n < 50; ++n) {
                    MarkdownNote note = Annotations::newNote({});
                    note.content = QStringLiteral("A **few** words and $x^{%1}$").arg(n);
                    doc->saveNote(note);
                    LinkSlot slot;
                    slot.type = LinkSlot::Type::Markdown;
                    slot.markdownNoteId = note.id;
                    auto link = std::make_unique<LinkObject>();
                    link->position = QPointF(40 + 70 * (n % 10), 40 + 20 * n);
                    link->description = QStringLiteral("Number %1").arg(n);
                    link->pinned = true;
                    link->attach(slot);
                    page->addObject(std::move(link));
                }
                doc->markPageDirty(i);
                continue;
            }
            if (kind == QLatin1String("blank") || kind == QLatin1String("boxes") || kind == QLatin1String("formulas")) {
                if (kind != QLatin1String("blank")) {
                    addPanBoxes(page, i, kind == QLatin1String("formulas"));
                }
                doc->markPageDirty(i);
                continue;
            }
            SyntheticInk::fill(page, rng, doc->pageSizeAt(i));
            if (kind == QLatin1String("layers")) {
                const QVector<VectorStroke> strokes = page->layer(0)->strokes();
                VectorLayer* second = page->addLayer(QStringLiteral("Second"));
                second->opacity = 0.5;
                page->layer(0)->clear();
                for (int k = 0; k < strokes.size(); ++k) {
                    (k % 2 ? second : page->layer(0))->addStroke(strokes.at(k));
                }
            }
            doc->markPageDirty(i);
        }
    } else {
        doc = Document::createNew(QStringLiteral("Pan edgeless"), Document::Mode::Edgeless);
        const qreal t = Document::EDGELESS_TILE_SIZE;
        for (int ty = 0; ty < (overview ? 26 : 6); ++ty) {
            for (int tx = 0; tx < (overview ? 8 : 3); ++tx) {
                SyntheticInk::fill(doc->getOrCreateTile(tx, ty), rng, QSizeF(t, t));
            }
        }
    }
    return doc->saveBundle(bundle) ? bundle : QString();
}

// ----- Recording --------------------------------------------------------------

struct PanFrame {
    qint64 paintEndNs;
    double paintMs;
    qint64 inputSinceNs;  // oldest input this frame was the first to show; -1 none
    qint64 updateNs = -1;    // the UpdateRequest that painted it; -1 if it did not wait for one
    qint64 flushedNs = -1;   // back in the event loop: swapped, any wait included
    int rasterPaints = 0;    // widgets repainted into the backing store with it
    int pending = 0;         // pages, tiles, layers in view shown as bare paper
    double panY = 0.0;
};

/// Notes when the window's updates begin and what else they repaint.
class UpdateWatch final : public QObject {
public:
    UpdateWatch(QWidget* window, QWidget* surface, QObject* ownWindow)
        : m_window(window), m_surface(surface), m_ownWindow(ownWindow)
    {
        qApp->installEventFilter(this);
    }
    qint64 updateNs = -1;
    int rasterPaints = 0;

protected:
    bool eventFilter(QObject* o, QEvent* e) override
    {
        // A GPU canvas paints just before the window's update (FramePacer), or
        // in one of its own window's (CanvasPacer).
        if (m_ownWindow ? e->type() == QEvent::UpdateRequest && o == m_ownWindow
            : m_surface ? e->type() == QEvent::Paint && o == m_surface
                      : e->type() == QEvent::UpdateRequest && o == m_window) {
            updateNs = monoNs();
            rasterPaints = 0;
        } else if (e->type() == QEvent::Paint && o != m_surface && o->isWidgetType()) {
            ++rasterPaints;
        }
        return false;
    }

private:
    QWidget* m_window;
    QWidget* m_surface;
    QObject* m_ownWindow;
};

struct PanPhase {
    QString notebook;
    QString name;
    double zoom = 0.0;
    qint64 beginNs = 0;
    qint64 inputEndNs = 0;
    int inputEvents = 0;
    QVector<PanFrame> paints;  // index = feedback tag
    QVector<WaylandPresentation::Result> feedback;
    QVector<QPair<qint64, double>> lifts;  // flings: when the finger left, and the pan then
    double appCpuMs = -1.0;         // active window only
    double guiCpuMs = -1.0;
    double compositorCpuMs = -1.0;
};

struct PanContext {
    std::unique_ptr<WaylandPresentation> presentation;
    PanPhase* phase = nullptr;
    qint64 inputSinceNs = -1;
    bool idle = false;  // this input has nothing to show: the pen is up
    int inputHz = 120;
    qint64 compositorPid = -1;
    DocumentViewport* beside = nullptr;  // the other pane, if there are two
    bool glides = false;                 // and a finger moves it all the time
    double besideAt = 0.0;               // seconds of that so far
    int besidePending = 0;               // frames in which it wasn't complete
    qint64 gpuBytes = 0;                 // most that both had
};

/**
 * One measured gesture. Input arrives like a finger on a digitizer: a timer at
 * inputHz, and each event moves by what the elapsed time says (step(t) gets the
 * time since the start), so a slow renderer shows fewer, larger steps instead
 * of a slower gesture. Then settles and collects presentation feedback.
 */
PanPhase runGesture(DocumentViewport& vp, PanContext& ctx, const QString& notebook,
                    const QString& name, double zoom, double seconds,
                    const std::function<void(double)>& step,
                    const std::function<void()>& begin, const std::function<void()>& end)
{
    PanPhase phase;
    phase.notebook = notebook;
    phase.name = name;
    phase.zoom = zoom;
    ctx.phase = &phase;
    ctx.inputSinceNs = -1;

    const double compositorStart = processCpuMs(ctx.compositorPid);
    const qint64 appStart = cpuNs(false);
    const qint64 guiStart = cpuNs(true);
    phase.beginNs = monoNs();
    begin();
    ctx.besideAt = 0.0;
    if (ctx.beside && ctx.glides) {
        ctx.beside->beginPanGesture();
    }

    QEventLoop loop;
    QTimer timer;
    timer.setTimerType(Qt::PreciseTimer);
    timer.setInterval(std::max(1, 1000 / ctx.inputHz));
    const qint64 start = monoNs();
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
        const qint64 now = monoNs();
        const double t = std::min(seconds, (now - start) / 1.0e9);
        step(t);
        if (ctx.beside && ctx.glides) {
            // 1,000 px/s, two seconds down and two up
            const double by = std::exchange(ctx.besideAt, t);
            const bool down = std::fmod(t, 4.0) < 2.0;
            ctx.beside->updatePanGesture(QPointF(0.0, (down ? -1000.0 : 1000.0) * (t - by) / ctx.beside->zoomLevel()));
        }
        ++phase.inputEvents;
        if (ctx.inputSinceNs < 0 && !ctx.idle) {
            ctx.inputSinceNs = now;
        }
        if (t >= seconds) {
            loop.quit();
        }
    });
    timer.start();
    loop.exec();
    timer.stop();
    end();
    if (ctx.beside && ctx.glides) {
        ctx.beside->endPanGesture();
    }
    phase.inputEndNs = monoNs();
    if (appStart >= 0) {
        phase.appCpuMs = (cpuNs(false) - appStart) / 1.0e6;
        phase.guiCpuMs = (cpuNs(true) - guiStart) / 1.0e6;
    }
    if (compositorStart >= 0) {
        phase.compositorCpuMs = processCpuMs(ctx.compositorPid) - compositorStart;
    }

    // Settle: final content, then 200 ms without painting.
    waitReady(vp, 5000);
    QElapsedTimer quiet;
    quiet.start();
    int seen = phase.paints.size();
    while (quiet.elapsed() < 200) {
        pump(5);
        if (phase.paints.size() != seen) {
            seen = phase.paints.size();
            quiet.restart();
        }
    }
    // Every requested feedback answered (or 1 s).
    if (ctx.presentation) {
        QElapsedTimer wait;
        wait.start();
        while (ctx.presentation->pending() > 0 && wait.elapsed() < 1000) {
            ctx.presentation->dispatch();
            pump(5);
        }
        phase.feedback = ctx.presentation->take();
    }
    ctx.phase = nullptr;
    return phase;
}

/// One line per frame of the active window; times in ms from its start.
QString frameCsv(const PanPhase& p)
{
    QHash<qint64, qint64> shown;
    for (const WaylandPresentation::Result& r : p.feedback) {
        if (r.presented) {
            shown.insert(r.tag, r.presentNs);
        }
    }
    const auto ms = [&](qint64 ns) {
        return ns < 0 ? QString() : QString::number((ns - p.beginNs) / 1.0e6, 'f', 2);
    };
    QString out;
    for (int i = 0; i < p.paints.size(); ++i) {
        const PanFrame& f = p.paints[i];
        if (f.paintEndNs > p.inputEndNs) {
            break;
        }
        out += QStringLiteral("%1,%2,%3,%4,").arg(p.notebook).arg(p.zoom).arg(p.name).arg(i)
            + ms(f.inputSinceNs) + ',' + ms(f.updateNs) + ',' + ms(f.paintEndNs) + ','
            + QString::number(f.paintMs, 'f', 2) + ',' + ms(f.flushedNs) + ','
            + ms(shown.value(i, -1)) + ',' + QString::number(f.rasterPaints) + ','
            + QString::number(f.pending) + ',' + QString::number(f.panY, 'f', 3) + '\n';
    }
    return out;
}

/// How evenly pages coasted. The friction is known, so the pan a frame showed tells
/// what moment of the movement it is of. How much later it was on the screen should
/// be the same for every frame; what differs is seen as judder.
void addCoasting(QJsonObject& o, const PanPhase& p, double refreshMs)
{
    constexpr double kTau = 191.89, kReach = 184.0;  // PanMomentum: ms, and ms at full speed
    QHash<int, qint64> presented;
    for (const WaylandPresentation::Result& r : p.feedback) {
        if (r.presented && r.tag >= 0) {
            presented.insert(int(r.tag), r.presentNs);
        }
    }
    QVector<double> offMs, offPx, reach, durations;
    int frames = 0, missed = 0, paints = 0;
    for (int i = 0; i < p.lifts.size(); ++i) {
        const auto [liftNs, from] = p.lifts[i];
        // Until the finger is down again
        const qint64 untilNs = liftNs + qint64((kFlingSeconds - kFlingTouch - 0.03) * 1e9);
        QVector<QPair<qint64, double>> shown;
        double rest = from;
        qint64 lastMoveNs = liftNs;
        for (int k = 0; k < p.paints.size(); ++k) {
            const PanFrame& f = p.paints[k];
            if (f.paintEndNs <= liftNs || f.paintEndNs >= untilNs) {
                continue;
            }
            if (f.panY != rest) {
                lastMoveNs = f.paintEndNs;
                ++paints;
            }
            rest = f.panY;
            if (p.feedback.isEmpty() || presented.contains(k)) {
                shown.append({presented.value(k, f.paintEndNs), f.panY});
            }
        }
        const double way = std::abs(rest - from) + kReach * 0.05;  // what is left at the end
        reach.append(std::abs(rest - from) * p.zoom);
        durations.append((lastMoveNs - liftNs) / 1e6);
        QVector<QPair<double, double>> late;  // ms, and px per ms at that moment
        qint64 before = 0;
        for (const auto& [atNs, pan] : shown) {
            const double done = std::abs(pan - from) / way;
            if (done <= 0.0 || done > 0.97 || pan == rest) {
                continue;
            }
            const double t = -kTau * std::log(1.0 - done);
            late.append({(atNs - liftNs) / 1e6 - t, way * p.zoom / kTau * std::exp(-t / kTau)});
            if (before) {
                missed += std::max(0, int(std::lround((atNs - before) / 1e6 / refreshMs)) - 1);
            }
            before = atNs;
            ++frames;
        }
        QVector<double> sorted;
        for (const auto& l : late) {
            sorted.append(l.first);
        }
        const double middle = percentile(sorted, 0.5);
        for (const auto& l : late) {
            offMs.append(std::abs(l.first - middle));
            offPx.append(std::abs(l.first - middle) * l.second);
        }
    }
    o["coast_frames"] = frames;
    o["coast_paints"] = paints;
    o["coast_missed_vsyncs"] = missed;
    o["coast_off_p50_ms"] = percentile(offMs, 0.5);
    o["coast_off_p95_ms"] = percentile(offMs, 0.95);
    o["coast_off_p95_px"] = percentile(offPx, 0.95);
    o["coast_way_px"] = percentile(reach, 0.5);
    o["coast_way_min_px"] = percentile(reach, 0.0);
    o["coast_way_max_px"] = percentile(reach, 1.0);
    o["coast_ms"] = percentile(durations, 0.5);
}

QJsonObject panPhaseJson(const PanPhase& p, double fallbackRefreshMs, bool havePresentation)
{
    const double activeMs = (p.inputEndNs - p.beginNs) / 1.0e6;
    QVector<double> paintMs;
    int incomplete = 0;
    for (const PanFrame& f : p.paints) {
        if (f.paintEndNs <= p.inputEndNs) {
            paintMs.append(f.paintMs);
            incomplete += f.pending > 0 ? 1 : 0;
        }
    }

    // Shown frames: presented commits of frames painted in the active window.
    // Without wp_presentation, paint ends stand in (and say so).
    QVector<qint64> shown;
    QVector<double> latency;
    QVector<double> refresh;
    int discarded = 0;
    if (havePresentation) {
        // Input whose frame was discarded shows with the next one that is not. A
        // renderer that paints more often than the screen shows has many of those.
        QVector<WaylandPresentation::Result> results = p.feedback;
        std::sort(results.begin(), results.end(),
                  [](const auto& a, const auto& b) { return a.tag < b.tag; });
        qint64 waitingNs = -1;  // the oldest input not shown yet
        for (const WaylandPresentation::Result& r : std::as_const(results)) {
            if (r.tag < 0 || r.tag >= p.paints.size()) {
                continue;
            }
            const PanFrame& f = p.paints[r.tag];
            if (f.paintEndNs > p.inputEndNs) {
                continue;
            }
            if (waitingNs < 0) {
                waitingNs = f.inputSinceNs;
            }
            if (!r.presented) {
                ++discarded;
                continue;
            }
            shown.append(r.presentNs);
            if (r.refreshNs > 0) {
                refresh.append(r.refreshNs / 1.0e6);
            }
            if (waitingNs >= 0) {
                latency.append((r.presentNs - waitingNs) / 1.0e6);
                waitingNs = -1;
            }
        }
    } else {
        for (const PanFrame& f : p.paints) {
            if (f.paintEndNs <= p.inputEndNs) {
                shown.append(f.paintEndNs);
            }
        }
    }
    std::sort(shown.begin(), shown.end());
    const double period = refresh.isEmpty() ? fallbackRefreshMs : percentile(refresh, 0.5);
    QVector<double> intervals;
    int missed = 0;
    for (int i = 1; i < shown.size(); ++i) {
        const double ms = (shown[i] - shown[i - 1]) / 1.0e6;
        intervals.append(ms);
        if (period > 0) {
            missed += std::max(0, static_cast<int>(std::lround(ms / period)) - 1);
        }
    }
    const int frames = shown.size();
    auto perFrame = [&](double ms) { return (ms >= 0 && frames > 0) ? ms / frames : -1.0; };

    QJsonObject o;
    o["notebook"] = p.notebook;
    o["phase"] = p.name;
    o["zoom"] = p.zoom;
    o["begin_ms"] = p.beginNs / 1.0e6;  // monotonic clock: 0 in frames.csv
    o["active_ms"] = activeMs;
    o["input_events"] = p.inputEvents;
    o["paints"] = paintMs.size();
    o["paints_per_s"] = activeMs > 0 ? paintMs.size() * 1000.0 / activeMs : 0.0;
    o["paint_p50_ms"] = percentile(paintMs, 0.5);
    o["paint_p95_ms"] = percentile(paintMs, 0.95);
    o["shown"] = frames;
    o["shown_fps"] = activeMs > 0 ? frames * 1000.0 / activeMs : 0.0;
    o["interval_p50_ms"] = percentile(intervals, 0.5);
    o["interval_p95_ms"] = percentile(intervals, 0.95);
    o["interval_p99_ms"] = percentile(intervals, 0.99);
    o["refresh_ms"] = period;
    o["interval_max_ms"] = percentile(intervals, 1.0);
    o["incomplete_frames"] = incomplete;
    o["missed_vsyncs"] = missed;
    o["discarded"] = discarded;
    o["latency_p50_ms"] = percentile(latency, 0.5);
    o["latency_p95_ms"] = percentile(latency, 0.95);
    o["app_cpu_ms_per_frame"] = perFrame(p.appCpuMs);
    o["gui_cpu_ms_per_frame"] = perFrame(p.guiCpuMs);
    o["compositor_cpu_ms_per_frame"] = perFrame(p.compositorCpuMs);
    o["compositor_cpu_pct"] = (p.compositorCpuMs >= 0 && activeMs > 0) ? 100.0 * p.compositorCpuMs / activeMs : -1.0;
    if (!p.lifts.isEmpty()) {
        addCoasting(o, p, period);
    }
    return o;
}

/// How long a jump of a page that moves under a finger takes to reach the screen.
void measureLag(BenchStage& stage, const QString& name, double zoom, QJsonArray& lags,
                QTextStream& out)
{
    DocumentViewport& vp = stage.viewport();
    constexpr double kSeconds = 12.0, kJumpPx = 260.0, kFingerPx = 12.0;
    // A red block in the middle, by the pen
    const QPointF centre = QRectF(vp.rect()).center();
    const ToolType tool = vp.currentTool();
    const QColor colour = vp.penColor();
    const qreal thickness = vp.penThickness();
    vp.setCurrentTool(ToolType::Pen);
    vp.setPenColor(QColor(255, 0, 0));
    vp.setPenThickness(90.0 / zoom);
    vp.benchmarkPointer(scalingPointer(vp, PointerEvent::Press, centre + QPointF(-70, -80)));
    for (int row = 0; row <= 8; ++row) {
        const double y = -80 + row * 20;
        for (int step = 0; step <= 7; ++step) {
            const double x = (row % 2 ? 1 : -1) * (70 - step * 20);
            vp.benchmarkPointer(scalingPointer(vp, PointerEvent::Move, centre + QPointF(x, y)));
        }
    }
    vp.benchmarkPointer(scalingPointer(vp, PointerEvent::Release, centre + QPointF(-70, 80)));
    vp.setPenColor(colour);
    vp.setPenThickness(thickness);
    vp.setCurrentTool(tool);
    waitReady(vp);
    pump(600);

    const QPointF at = stage.window()->mapToGlobal(centre) - stage.window()->screen()->geometry().topLeft();
    auto watch = ScreenWatch::start(stage.window()->screen()->geometry().topLeft()
                                    + (at * vp.devicePixelRatioF()).toPoint());
    if (!watch) {
        out << "lag: the screen can't be watched here" << Qt::endl;
        return;
    }
    struct Jump {
        qint64 ns;
        bool away;
    };
    QVector<Jump> jumps;  // the input thread's until it has ended
    double shown = 0.0;   // where the finger has moved the page, px
    vp.beginPanGesture();
    {
        // Input comes from a thread of its own, as from the system: it waits its
        // turn while the GUI thread is busy, and that counts.
        QThread thread;
        QObject source;
        source.moveToThread(&thread);
        QEventLoop loop;
        QObject::connect(&thread, &QThread::finished, &loop, &QEventLoop::quit);
        QObject::connect(&thread, &QThread::started, &source, [&] {
            auto* timer = new QTimer(&source);
            timer->setTimerType(Qt::PreciseTimer);
            auto random = std::make_shared<QRandomGenerator>(7);
            auto next = std::make_shared<double>(1.0);
            QElapsedTimer t;
            t.start();
            QObject::connect(timer, &QTimer::timeout, &source, [&, t, timer, random, next] {
                const double now = t.nsecsElapsed() / 1.0e9;
                if (now > kSeconds) {
                    delete timer;
                    thread.quit();
                    return;
                }
                if (now >= *next) {
                    jumps.append({ScreenWatch::nowNs(), jumps.size() % 2 == 0});
                    *next = now + 0.25 + 0.15 * random->generateDouble();
                }
                const bool away = !jumps.isEmpty() && jumps.last().away;
                const double to = kFingerPx * std::sin(now * 9.0) + (away ? kJumpPx : 0.0);
                QMetaObject::invokeMethod(&loop, [&vp, &shown, to, zoom] {
                    vp.updatePanGesture(QPointF((to - shown) / zoom, 0.0));
                    shown = to;
                }, Qt::QueuedConnection);
            });
            timer->start(8);
        });
        thread.start();
        loop.exec();
        thread.wait();
    }
    vp.endPanGesture();
    pump(200);
    vp.undo();  // the block

    const QVector<ScreenWatch::Sample> seen = watch->stop();
    QVector<double> ms;
    int at2 = 0;
    for (int i = 0; i < jumps.size(); ++i) {
        const qint64 until = i + 1 < jumps.size() ? jumps[i + 1].ns : jumps[i].ns + 200000000;
        while (at2 < seen.size() && seen[at2].shownNs <= jumps[i].ns) {
            ++at2;
        }
        for (int j = at2; j < seen.size() && seen[j].shownNs < until; ++j) {
            const QColor& c = seen[j].colour;
            const bool red = c.red() > 180 && c.green() < 80 && c.blue() < 80;
            if (red != jumps[i].away) {
                ms.append((seen[j].shownNs - jumps[i].ns) / 1.0e6);
                break;
            }
        }
    }
    QJsonObject o;
    o["notebook"] = name;
    o["zoom"] = zoom;
    o["jumps"] = jumps.size();
    o["seen"] = ms.size();
    o["screens"] = seen.size();
    if (!ms.isEmpty()) {
        o["min_ms"] = percentile(ms, 0.0);
        o["p50_ms"] = percentile(ms, 0.5);
        o["p95_ms"] = percentile(ms, 0.95);
    }
    lags.append(o);
    out << "lag: " << name << " " << qRound(zoom * 100) << "%: " << ms.size() << " of "
        << jumps.size() << " jumps seen after min " << fmt(o["min_ms"].toDouble()) << " / p50 "
        << fmt(o["p50_ms"].toDouble()) << " / p95 " << fmt(o["p95_ms"].toDouble()) << " ms; "
        << seen.size() << " pictures of the screen" << Qt::endl;
}

/// Three kinds of UI in Qt Quick, see BenchUi.qml.
void measureUi(DocumentViewport& vp, BenchStage& stage, PanContext& ctx, const QString& notebook,
               const QStringList& wanted, const std::function<void(const PanPhase&)>& record)
{
    constexpr double kSeconds = 5.0;
    if (wanted.contains(QLatin1String("launcher"))) {
        stage.showLauncher(true);
        pump(1500);
        ctx.idle = true;  // what an input shows isn't known here
        int flicks = 0;
        record(runGesture(vp, ctx, notebook, QStringLiteral("launcher"), 1.0, kSeconds, [&](double t) {
            if (t >= flicks) {
                stage.flickLauncher(flicks < 3 ? -4500.0 : 4500.0);
                ++flicks;
            }
        }, [] {}, [] {}));
        ctx.idle = false;
        stage.showLauncher(false);
        pump(500);
    }
    if (wanted.contains(QLatin1String("settings"))) {
        stage.showSettings(true);
        pump(1500);
        ctx.idle = true;
        int flicks = 0;
        record(runGesture(vp, ctx, notebook, QStringLiteral("settings"), 1.0, kSeconds, [&](double t) {
            if (t >= flicks) {
                stage.flickSettings(flicks % 2 ? 3000.0 : -3000.0);
                ++flicks;
            }
        }, [] {}, [] {}));
        ctx.idle = false;
        stage.showSettings(false);
        pump(500);
    }
    if (wanted.contains(QLatin1String("sidebar"))) {
        ctx.idle = true;
        int toggles = 0;
        record(runGesture(vp, ctx, notebook, QStringLiteral("sidebar"), 1.0, kSeconds, [&](double t) {
            if (t >= toggles * 0.2) {  // before it is there: it moves all the time
                stage.openSidebar(toggles % 2 == 0);
                ++toggles;
            }
        }, [] {}, [] {}));
        ctx.idle = false;
        stage.openSidebar(false);
        pump(500);
    }
    if (wanted.contains(QLatin1String("sheet"))) {
        double panned = 0.0;
        stage.pullSheet(0.7);
        pump(800);
        record(runGesture(vp, ctx, notebook, QStringLiteral("sheet"), 1.0, kSeconds, [&](double t) {
            stage.pullSheet(0.5 - 0.45 * std::cos(t * 3.0));
            const double y = 500.0 * std::sin(t * 1.5);
            vp.updatePanGesture(QPointF(0.0, y - panned));
            panned = y;
        }, [&] { vp.beginPanGesture(); }, [&] { vp.endPanGesture(); }));
        stage.pullSheet(0.0);
        pump(400);
    }
    if (wanted.contains(QLatin1String("tray"))) {
        const ToolType tool = vp.currentTool();
        vp.setCurrentTool(ToolType::Pen);
        for (const bool moving : {false, true}) {
            QPointF last;
            bool down = false;
            int toggles = 0;
            const auto pen = [&](PointerEvent::Type type, const QPointF& at) {
                vp.benchmarkPointer(scalingPointer(vp, type, at));
                last = at;
            };
            record(runGesture(vp, ctx, notebook, moving ? QStringLiteral("tray") : QStringLiteral("no tray"),
                              1.0, kSeconds, [&](double t) {
                const double width = vp.width() * 0.6, line = t * 160.0 / width;
                const QPointF at(vp.width() * 0.2 + width * (line - std::floor(line)) + 10 * std::sin(t * 25),
                                 vp.height() * 0.4 + 60 * std::floor(line) + 18 * std::cos(t * 25));
                pen(down ? PointerEvent::Move : PointerEvent::Press, at);
                down = true;
                if (moving && t >= toggles * 0.4) {
                    stage.openTray(toggles % 2 == 0);
                    ++toggles;
                }
            }, [] {}, [&] { pen(PointerEvent::Release, last); }));
        }
        stage.openTray(false);
        vp.setCurrentTool(tool);
        pump(500);
    }
}

} // namespace

int runPan(const QString& specs, const QString& outDir, const QString& label)
{
    QTextStream out(stdout);
    const QString dirPath = outDir.isEmpty() ? QStringLiteral("bench-pan") : outDir;
    QDir().mkpath(dirPath);
    const QDir dir(dirPath);
    const QString work = dir.filePath(QStringLiteral("notebooks"));
    QDir().mkpath(work);

    PanContext ctx;
    ctx.inputHz = qEnvironmentVariableIntValue("SPEEDYNOTE_BENCH_INPUT_HZ");
    if (ctx.inputHz <= 0) {
        ctx.inputHz = 120;
    }
    QString compositor;
    ctx.compositorPid = findCompositorPid(&compositor);

    QJsonArray lags;
    QJsonArray phases;
    QString frameRows;
    QJsonObject env;
    bool havePresentation = false;

    for (const QString& spec : specs.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        // ----- Open the notebook -----
        std::unique_ptr<Document> doc;
        QString name = spec;
        PageBackground::testTemplate = spec == QLatin1String("template") ? dotPaper : nullptr;
        const bool synthetic = spec == QLatin1String("ink") || spec == QLatin1String("layers")
            || spec == QLatin1String("template") || spec == QLatin1String("objects")
            || spec == QLatin1String("edgeless") || spec == QLatin1String("overview")
            || spec == QLatin1String("blank") || spec == QLatin1String("boxes") || spec == QLatin1String("formulas")
            || spec == QLatin1String("cards");
        // As far out as the canvas goes; a bundle built before has the name, too
        const bool overview = name.contains(QLatin1String("overview"));
        if (synthetic) {
            QElapsedTimer t;
            t.start();
            const QString bundle = buildPanNotebook(work, spec);
            out << "pan: built " << spec << " in " << t.elapsed() << " ms" << Qt::endl;
            doc = bundle.isEmpty() ? nullptr : Document::loadBundle(bundle);
        } else if (spec.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)) {
            const QFileInfo info(spec);
            name = info.completeBaseName();
            doc = Document::createForPdf(name, info.absoluteFilePath());
        } else {
            name = QFileInfo(spec).completeBaseName();
            doc = Document::loadBundle(spec);
        }
        if (!doc) {
            out << "pan: could not open " << spec << Qt::endl;
            return 3;
        }

        const std::unique_ptr<BenchStage> stage =
            BenchStage::create(QStringLiteral("SpeedyNote pan benchmark"));
        if (!stage) {
            return 4;
        }
        DocumentViewport& vp = stage->viewport();
        vp.setDocument(doc.get());
        // An ordinary widget over the canvas that repaints with every frame, as
        // when MainWindow's scroll bar is dragged.
        std::unique_ptr<ViewportScrollBar> bar;
        QTimer barTimer;
        if (stage->widget() && qEnvironmentVariableIntValue("SPEEDYNOTE_BENCH_SCROLLBAR") != 0) {
            bar = std::make_unique<ViewportScrollBar>(Qt::Vertical,
                                                      ViewportScrollBar::DockEdge::Right, stage->widget());
            const QSize size = stage->widget()->screen()->size();
            bar->setGeometry(size.width() - 28, 0, 24, size.height());
            QObject::connect(&barTimer, &QTimer::timeout, bar.get(), [&bar, &ctx] {
                if (ctx.phase && ctx.phase->inputEndNs == 0) {  // then the canvas can come to rest
                    bar->setFraction(std::fmod(bar->fraction() + 0.002, 1.0));
                }
            });
            barTimer.start(8);
        }
        stage->show();
        waitReady(vp);
        pump(500);
        // SPEEDYNOTE_BENCH_BESIDE: a second pane, with the notebook once more ("still"), which a
        // finger moves all the time ("glide"), or both are views of one ("same", also "glide,same").
        // "half": only the room for it
        const QStringList second = qEnvironmentVariable("SPEEDYNOTE_BENCH_BESIDE").split(QLatin1Char(','), Qt::SkipEmptyParts);
        std::unique_ptr<Document> besideDoc;
        ctx.beside = nullptr;
        ctx.glides = second.contains(QLatin1String("glide"));
        ctx.besidePending = 0;
        ctx.gpuBytes = 0;
        if (!second.isEmpty()) {
            DocumentViewport* const beside = stage->split();
            if (!beside) {
                return 4;
            }
            if (!second.contains(QLatin1String("half"))) {
                ctx.beside = beside;
                if (!second.contains(QLatin1String("same"))) {
                    besideDoc = spec.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)
                        ? Document::createForPdf(name, QFileInfo(spec).absoluteFilePath())
                        : Document::loadBundle(synthetic ? QDir(work).filePath(QStringLiteral("pan-%1.snb").arg(spec)) : spec);
                }
                beside->setDocument(besideDoc ? besideDoc.get() : doc.get());
                waitReady(*beside);
            }
            pump(500);
        }

        QWidget* const surface = stage->widget()
            ? stage->widget()->findChild<QWidget*>(QStringLiteral("canvasSurface")) : nullptr;
        QWindow* const shows = stage->frameWindow();
        const bool own = !stage->widget() || shows != stage->window();
        const double refreshMs = 1000.0 / std::max(1.0, stage->window()->screen()->refreshRate());
        ctx.presentation = WaylandPresentation::create(shows);
        havePresentation = ctx.presentation != nullptr;
        UpdateWatch watch(stage->widget(), surface, own ? shows : nullptr);
        bool uiFrames = false;  // count the window's frames, not the canvas's
        stage->onFrame([&ctx, &uiFrames] {
            if (!ctx.phase || !uiFrames) {
                return;
            }
            const qint64 tag = ctx.phase->paints.size();
            ctx.phase->paints.append({monoNs(), 0.0, ctx.inputSinceNs});
            ctx.inputSinceNs = -1;
            if (ctx.presentation) {
                ctx.presentation->request(tag);
            }
        });
        vp.setPerfFrameSink([&ctx, &watch, &vp, &uiFrames, own](const ViewportPerfMonitor::FrameRecord& r) {
            if (!ctx.phase || uiFrames) {
                return;
            }
            const qint64 tag = ctx.phase->paints.size();
            const int pending = vp.benchmarkPending();
            if (ctx.beside) {
                ctx.besidePending += ctx.beside->benchmarkPending() > 0;
            }
            ctx.gpuBytes = std::max(ctx.gpuBytes, vp.benchmarkGpuBytes() + (ctx.beside ? ctx.beside->benchmarkGpuBytes() : 0));
            ctx.phase->paints.append({monoNs(), r.durationNs / 1.0e6, ctx.inputSinceNs,
                                      watch.updateNs, -1, watch.rasterPaints, pending,
                                      vp.benchmarkShownPan().y()});
            if (own) {
                watch.updateNs = -1;
            }
            QMetaObject::invokeMethod(&watch, [&ctx, &watch, phase = ctx.phase, tag] {
                if (ctx.phase == phase) {
                    phase->paints[tag].flushedNs = monoNs();
                    phase->paints[tag].rasterPaints = watch.rasterPaints;
                }
            }, Qt::QueuedConnection);
            ctx.inputSinceNs = -1;
            if (ctx.presentation) {
                ctx.presentation->request(tag);  // Qt commits right after paintEvent
            }
        });
        vp.startBenchmark();

        // Where to measure: body text for PDFs, a written page, the tile grid.
        QPointF anchor;
        if (doc->isEdgeless()) {
            anchor = overview ? QPointF(4.0, 3.0) * Document::EDGELESS_TILE_SIZE
                              : QPointF(1.5 * Document::EDGELESS_TILE_SIZE, 900.0);
        } else if (synthetic) {
            anchor = vp.pageRect(1).center();
        } else {
            const int startPage = pickStartPage(*doc);
            vp.scrollToPage(startPage);
            waitReady(vp);
            anchor = contentAnchor(*doc, vp, startPage);
        }

        PanPhase lastPhase;
        const auto record = [&](const PanPhase& phase) {
            lastPhase = phase;
            frameRows += frameCsv(phase);
            phases.append(panPhaseJson(phase, refreshMs,
                                       havePresentation));
        };
        const QPointF centre = QRectF(vp.rect()).center();
        const QStringList wanted = qEnvironmentVariable("SPEEDYNOTE_BENCH_PHASES",
                                                        QStringLiteral("pan,pinch"))
                                       .split(QLatin1Char(','));
        vp.setZoomLevel(0.01);
        QVector<double> zooms{1.0, 3.0};
        if (overview) {
            zooms = {vp.zoomLevel()};
        } else if (qEnvironmentVariableIsSet("SPEEDYNOTE_BENCH_ZOOMS")) {
            zooms.clear();  // "3,3,3": as often as listed
            const QStringList listed =
                qEnvironmentVariable("SPEEDYNOTE_BENCH_ZOOMS").split(QLatin1Char(','));
            for (const QString& z : listed) {
                zooms.append(z.toDouble());
            }
        }
        vp.setZoomLevel(1.0);
        if (stage->hasUi()) {
            uiFrames = true;
            measureUi(vp, *stage, ctx, name, wanted, record);
            uiFrames = false;
        }
        for (const double zoom : zooms) {
            auto prepare = [&] {
                centreOn(vp, anchor);
                vp.benchmarkZoomAt(zoom, centre);
                waitReady(vp);
                pump(400);
            };

            // Words, and one long stroke, by a pen that moves some 400 px/s. The same
            // words with the laser pointer, as many of them glowing as there can be.
            for (const char* what : {"write", "stroke", "laser"}) {
                if (!wanted.contains(QLatin1String(what))) {
                    continue;
                }
                const bool words = std::strcmp(what, "stroke") != 0;
                const bool laser = !std::strcmp(what, "laser");
                prepare();
                if (qEnvironmentVariableIntValue("SPEEDYNOTE_BENCH_SOFT_START")) {
                    // The setting reaches views that follow the tools; the pen stays as it was
                    const qreal width = vp.penThickness();
                    const QColor color = vp.penColor();
                    Settings::set(Option::softStart, true);
                    vp.followTools();
                    vp.setPenThickness(width);
                    vp.setPenColor(color);
                }
                vp.setCurrentTool(laser ? ToolType::Laser : ToolType::Pen);
                bool down = false;
                QPointF last;
                const auto pen = [&](PointerEvent::Type type, const QPointF& at) {
                    PointerEvent pe;
                    pe.type = type;
                    pe.source = PointerEvent::Stylus;
                    pe.viewportPos = at;
                    pe.button = Qt::LeftButton;
                    pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
                    pe.pressure = 0.7;
                    pe.pageHit = vp.viewportToPage(at);
                    vp.benchmarkPointer(pe);
                    last = at;
                };
                for (int i = 0; laser && i < 3000; ++i) {
                    const QPointF at(vp.width() * (0.5 + 0.4 * std::sin(i * 0.031)),
                                     vp.height() * (0.5 + 0.4 * std::cos(i * 0.047)));
                    pen(i % 50 == 0 ? PointerEvent::Press : i % 50 == 49 ? PointerEvent::Release
                                                                        : PointerEvent::Move, at);
                }
                record(runGesture(
                    vp, ctx, name, QLatin1String(what), zoom,
                    kWriteSeconds,
                    [&](double t) {
                        const double width = vp.width() * 0.6, line = t * 160.0 / width;
                        const QPointF at(vp.width() * 0.2 + width * (line - std::floor(line))
                                             + 10 * std::sin(t * 25),
                                         vp.height() * 0.3 + 60 * std::floor(line)
                                             + 18 * std::cos(t * 25));
                        const bool writes =
                            !words || std::fmod(t, 1.2 * kWordSeconds) < kWordSeconds;
                        if (writes != down) {
                            pen(writes ? PointerEvent::Press : PointerEvent::Release,
                                writes ? at : last);
                            down = writes;
                        } else if (writes) {
                            pen(PointerEvent::Move, at);
                        } else {
                            ctx.idle = true;
                            return;
                        }
                        ctx.idle = false;
                    },
                    [] {},
                    [&] {
                        if (down) {
                            pen(PointerEvent::Release, last);
                        }
                    }));
                ctx.idle = false;
                vp.setCurrentTool(ToolType::Pan);
            }

            // An object or a lasso selection taken in circles by the pen, some 500
            // px/s, and the right edge of the first text box moved to and fro
            for (const char* what : {"object", "resize", "select"}) {
                if (!wanted.contains(QLatin1String(what)) || doc->isEdgeless()) {
                    continue;
                }
                prepare();
                const bool lasso = !std::strcmp(what, "select");
                const bool resize = !std::strcmp(what, "resize");
                const auto pen = [&](PointerEvent::Type type, const QPointF& at) {
                    vp.benchmarkPointer(scalingPointer(vp, type, at));
                };
                const int pageIndex = 1;
                const InsertedObject* object = nullptr;
                for (const auto& o : doc->page(pageIndex)->objects) {
                    if (!object && o->type() == QLatin1String(resize ? "textbox" : "image")) {
                        object = o.get();
                    }
                }
                if (!lasso && !object) {
                    continue;
                }
                const QPointF grab = centre;
                QPointF beside;
                if (lasso) {
                    // Around most of the page that is in view
                    vp.setCurrentTool(ToolType::Lasso);
                    const QRectF page = vp.pageRect(pageIndex);
                    const QRectF seen = QRectF(vp.documentToViewport(page.topLeft()),
                                               vp.documentToViewport(page.bottomRight()))
                                            .intersected(QRectF(vp.rect()));
                    const qreal in = seen.width() * 0.03;
                    const QRectF ring = seen.adjusted(in, in, -in, -in);
                    beside = seen.topLeft() + QPointF(in, in) / 4.0;
                    pen(PointerEvent::Press, ring.topLeft());
                    for (const QPointF& corner : {ring.topRight(), ring.bottomRight(),
                                                  ring.bottomLeft(), ring.topLeft()}) {
                        pen(PointerEvent::Move, corner);
                    }
                    pen(PointerEvent::Release, ring.topLeft());
                } else {
                    vp.setCurrentTool(ToolType::ObjectSelect);
                    const QRectF at(object->position, object->size);
                    const QPointF inside = vp.pagePosition(pageIndex) + at.center();
                    // Its middle, or that of its right edge, to the middle of the view
                    centreOn(vp, resize ? inside + QPointF(at.width() / 2, 0) : inside);
                    waitReady(vp);
                    if (resize) {
                        const QPointF tap = centre - QPointF(60, 0);  // selects it
                        pen(PointerEvent::Press, tap);
                        pen(PointerEvent::Release, tap);
                    }
                }
                pump(500);  // so that the next press is no double click
                if (lasso && !vp.hasLassoSelection()) {
                    out << "pan: nothing selected" << Qt::endl;
                }
                if (lasso) {
                    // Moved before: then its strokes are not where they were meshed
                    pen(PointerEvent::Press, grab);
                    pen(PointerEvent::Move, grab + QPointF(20, 20));
                    pen(PointerEvent::Release, grab + QPointF(20, 20));
                    pump(200);
                }
                double grabMs = 0.0, dropMs = 0.0;
                const auto timed = [](double* ms, const std::function<void()>& f) {
                    QElapsedTimer timer;
                    timer.start();
                    f();
                    *ms = timer.nsecsElapsed() / 1.0e6;
                };
                QPointF last = grab;
                record(runGesture(
                    vp, ctx, name, QString::fromLatin1(what), zoom, kWriteSeconds,
                    [&](double t) {
                        const double r = std::min(vp.width(), vp.height()) * 0.12;
                        last = resize ? grab - QPointF(r * (1 - std::cos(4 * t)), 0)
                                      : grab + QPointF(r * std::sin(4 * t), r * (1 - std::cos(4 * t)));
                        pen(PointerEvent::Move, last);
                    },
                    [&] { timed(&grabMs, [&] { pen(PointerEvent::Press, grab); }); },
                    [&] {
                        pen(PointerEvent::Release, last);
                        if (lasso) {  // a tap on the paper beside it puts it down
                            timed(&dropMs, [&] { pen(PointerEvent::Press, beside); });
                            pen(PointerEvent::Release, beside);
                        }
                    }));
                double most = 0.0;
                const PanPhase& done = lastPhase;
                for (const PanFrame& f : done.paints) {
                    most = std::max(most, f.paintMs);
                }
                out << "pan: " << name << " " << what << " " << qRound(zoom * 100) << "%: taken in "
                    << fmt(grabMs) << " ms, put down in " << fmt(dropMs) << " ms, longest paints: first "
                    << fmt(done.paints.isEmpty() ? 0.0 : done.paints.first().paintMs) << ", last "
                    << fmt(done.paints.isEmpty() ? 0.0 : done.paints.last().paintMs) << ", any "
                    << fmt(most) << Qt::endl;
                vp.setCurrentTool(ToolType::Pan);
                pump(200);
            }
            // A finger that flicks the page, which then coasts to a stop
            if (wanted.contains(QLatin1String("fling"))) {
                static const QPointingDevice* screen = QTest::createTouchDevice();
                prepare();
                vp.setTouchGestureMode(TouchGestureMode::Full);
                int touching = -1;  // which fling the finger is down for
                double lastY = 0.0;
                const auto finger = [&](QEventPoint::State state, double y) {
                    const QPointF at(centre.x(), y);
                    qt_handleTouchEventv2(stage->window(), screen,
                                          {QEventPoint(1, state, at, stage->window()->mapToGlobal(at))},
                                          Qt::NoModifier);
                    lastY = y;
                };
                QVector<QPair<qint64, double>> lifts;
                record(runGesture(
                    vp, ctx, name, QStringLiteral("fling"), zoom, kFlings * kFlingSeconds,
                    [&](double t) {
                        const int i = std::min(int(t / kFlingSeconds), int(kFlings) - 1);
                        const double in = t - i * kFlingSeconds, side = i % 2 ? 1.0 : -1.0;
                        const double y = centre.y() + side * kFlingSpeedPx * (in - kFlingTouch / 2);
                        ctx.idle = in >= kFlingTouch;
                        if (!ctx.idle) {
                            finger(touching == i ? QEventPoint::Updated : QEventPoint::Pressed, y);
                            touching = i;
                        } else if (lifts.size() == i) {
                            lifts.append({monoNs(), vp.benchmarkShownPan().y()});
                            finger(QEventPoint::Released, lastY);
                        }
                    },
                    [] {}, [] {}));
                ctx.idle = false;
                lastPhase.lifts = lifts;
                phases.removeLast();
                phases.append(panPhaseJson(lastPhase, refreshMs,
                                           havePresentation));
                const QJsonObject o = phases.last().toObject();
                out << "fling: " << name << " " << qRound(zoom * 100) << "%: coasted "
                    << fmt(o["coast_way_px"].toDouble()) << " px (" << fmt(o["coast_way_min_px"].toDouble())
                    << "-" << fmt(o["coast_way_max_px"].toDouble()) << ") in " << fmt(o["coast_ms"].toDouble())
                    << " ms; " << o["coast_frames"].toInt() << " frames shown of "
                    << o["coast_paints"].toInt() << " painted, " << o["coast_missed_vsyncs"].toInt()
                    << " refreshes missed; off by p50 " << fmt(o["coast_off_p50_ms"].toDouble(), 2)
                    << " / p95 " << fmt(o["coast_off_p95_ms"].toDouble(), 2) << " ms, p95 "
                    << fmt(o["coast_off_p95_px"].toDouble(), 2) << " px" << Qt::endl;
                vp.setTouchGestureMode(TouchGestureMode::Disabled);
            }
            // A page that a finger moves to and fro, and that now and then jumps: how
            // long until the screen shows a jump. Sees what paint times can't: frames
            // waiting to be shown.
            if (wanted.contains(QLatin1String("lag"))) {
                prepare();
                measureLag(*stage, name, zoom, lags, out);
            }
            if (!wanted.contains(QLatin1String("pan"))) {
                continue;
            }

            prepare();
            double prevT = 0.0;
            record(runGesture(
                vp, ctx, name, QStringLiteral("pan"), zoom, kPanSeconds,
                [&](double t) {
                    vp.updatePanGesture(QPointF(0.0, kPanSpeedPx * (t - prevT) / zoom));
                    prevT = t;
                },
                [&] { vp.beginPanGesture(); }, [&] { vp.endPanGesture(); }));

            prepare();
            double prevScale = 1.0;
            record(runGesture(
                vp, ctx, name, QStringLiteral("pinch"), zoom, kPinchSeconds,
                [&](double t) {
                    const double half = kPinchSeconds / 2.0;
                    const double s = std::pow(kPinchScale, (t < half ? t : kPinchSeconds - t) / half);
                    vp.updateZoomGesture(s / prevScale, centre);
                    prevScale = s;
                },
                [&] { vp.beginZoomGesture(centre); }, [&] { vp.endZoomGesture(); }));
            out << "pan: " << name << " " << qRound(zoom * 100) << "% done" << Qt::endl;
        }

        if (env.isEmpty()) {
            QScreen* screen = stage->window()->screen();
            const qreal dpr = vp.devicePixelRatioF();
            env["screen_px"] = screen ? QStringLiteral("%1x%2").arg(qRound(screen->size().width() * dpr))
                                            .arg(qRound(screen->size().height() * dpr)) : QString();
            env["dpr"] = dpr;
            env["refresh_hz"] = screen ? screen->refreshRate() : 0.0;
            env["canvas"] = vp.canvasRendererName();  // the CPU if the GPU failed
        }
        vp.setPerfFrameSink({});
        out << "pan: " << name << ": at most " << fmt(ctx.gpuBytes / 1048576.0) << " MB on the GPU, peak of the process "
            << fmt(procStatusKb("VmHWM:") / 1024.0) << " MB, now " << fmt(procStatusKb("VmRSS:") / 1024.0) << " MB";
        if (ctx.beside) {
            out << "; the other pane was incomplete in " << ctx.besidePending << " frames";
            ctx.beside->setDocument(nullptr);
            ctx.beside = nullptr;
        }
        out << Qt::endl;
        vp.stopBenchmark();
        stage->onFrame({});
        ctx.presentation.reset();
        stage->hide();
        pump(200);
    }

    env["label"] = label;
    env["qt"] = QString::fromLatin1(qVersion());
    env["platform"] = QGuiApplication::platformName();
    env["renderer"] = qEnvironmentVariable("SPEEDYNOTE_RENDERER", QStringLiteral("cpu"));
    env["shown_source"] = havePresentation ? QStringLiteral("wp_presentation") : QStringLiteral("paint end (no wp_presentation)");
    env["input_hz"] = ctx.inputHz;
    env["compositor"] = compositor;
    env["os"] = QSysInfo::prettyProductName();
    env["cpus"] = QThread::idealThreadCount();
    env["date"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    env["peak_rss_mb"] = procStatusKb("VmHWM:") / 1024.0;

    QJsonObject root;
    root["env"] = env;
    root["phases"] = phases;
    if (!lags.isEmpty()) {
        root["lags"] = lags;
    }
    QFile csv(dir.filePath(QStringLiteral("frames.csv")));
    if (csv.open(QIODevice::WriteOnly)) {
        csv.write("notebook,zoom,phase,frame,input_ms,update_ms,paint_end_ms,paint_ms,flushed_ms,"
                  "shown_ms,raster_paints,pending,pan_y\n");
        csv.write(frameRows.toUtf8());
    }
    QFile json(dir.filePath(QStringLiteral("pan.json")));
    if (json.open(QIODevice::WriteOnly)) {
        json.write(QJsonDocument(root).toJson());
    }

    QString md;
    QTextStream s(&md);
    s << "## " << label << ": --bench-pan\n\n"
      << "Qt " << qVersion() << " · " << QGuiApplication::platformName() << " · renderer "
      << env["canvas"].toString() << " · " << env["screen_px"].toString() << " @ DPR "
      << fmt(env["dpr"].toDouble(), 2) << " · " << fmt(env["refresh_hz"].toDouble(), 0) << " Hz · input "
      << ctx.inputHz << " Hz · shown frames from " << env["shown_source"].toString() << "\n\n"
      << "| Notebook | Zoom | Phase | Shown fps | Interval p50 / p95 / p99 / max (ms) | Missed vsyncs | Incomplete frames | Discarded | Paints/s | Paint p50 / p95 (ms) | Latency p50 / p95 (ms) | CPU ms/frame app / GUI / " << (compositor.isEmpty() ? QStringLiteral("compositor") : compositor) << " | Compositor CPU % |\n"
      << "|---|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    for (const QJsonValue& v : phases) {
        const QJsonObject o = v.toObject();
        auto ms = [&](const char* k) { const double x = o[k].toDouble(); return x < 0 ? QStringLiteral("—") : fmt(x); };
        s << "| " << o["notebook"].toString() << " | " << qRound(o["zoom"].toDouble() * 100) << "% | "
          << o["phase"].toString() << " | " << fmt(o["shown_fps"].toDouble()) << " | "
          << fmt(o["interval_p50_ms"].toDouble()) << " / " << fmt(o["interval_p95_ms"].toDouble()) << " / "
          << fmt(o["interval_p99_ms"].toDouble()) << " / " << fmt(o["interval_max_ms"].toDouble()) << " | "
          << o["missed_vsyncs"].toInt() << " | " << o["incomplete_frames"].toInt() << " | "
          << o["discarded"].toInt() << " | " << fmt(o["paints_per_s"].toDouble()) << " | "
          << fmt(o["paint_p50_ms"].toDouble()) << " / " << fmt(o["paint_p95_ms"].toDouble()) << " | "
          << fmt(o["latency_p50_ms"].toDouble()) << " / " << fmt(o["latency_p95_ms"].toDouble()) << " | "
          << ms("app_cpu_ms_per_frame") << " / " << ms("gui_cpu_ms_per_frame") << " / "
          << ms("compositor_cpu_ms_per_frame") << " | " << ms("compositor_cpu_pct") << " |\n";
    }
    QFile summary(dir.filePath(QStringLiteral("summary.md")));
    if (summary.open(QIODevice::WriteOnly)) {
        summary.write(md.toUtf8());
    }
    out << md << Qt::endl;
    QDir(work).removeRecursively();
    return 0;
}

int runLive()
{
    QTemporaryDir work;
    const QString bundle = buildPanNotebook(work.path(), QStringLiteral("ink"));
    const qint64 builtNs = monoNs();
    // For screenshots that are to show how far the canvas is behind a finger
    const int blockAt = qEnvironmentVariableIntValue("SPEEDYNOTE_BENCH_BLOCK");
    const std::unique_ptr<Document> doc = blockAt > 0
        ? Document::createNew(QStringLiteral("block"), Document::Mode::Edgeless)
        : Document::loadBundle(bundle);
    const std::unique_ptr<BenchStage> stage = BenchStage::create(QStringLiteral("SpeedyNote canvas"));
    if (!doc || !stage) {
        return 3;
    }
    DocumentViewport& vp = stage->viewport();
    qint64 firstNs = -1;
    vp.setPerfFrameSink([&firstNs](const ViewportPerfMonitor::FrameRecord&) {
        if (firstNs < 0) {
            firstNs = monoNs();
        }
    });
    vp.startBenchmark();
    vp.setDocument(doc.get());
    vp.setTouchGestureMode(TouchGestureMode::Full);
    vp.setCurrentTool(ToolType::Pen);
    stage->show();
    if (blockAt > 0) {
        pump(800);
        const QColor colour = vp.penColor();
        const qreal thickness = vp.penThickness(), dpr = vp.devicePixelRatioF();
        vp.setPenColor(QColor(255, 0, 0));
        vp.setPenThickness(12.0 / dpr);
        for (int row = 0; row < 5; ++row) {
            const double y = blockAt + row * 8;
            vp.benchmarkPointer(scalingPointer(vp, PointerEvent::Press, QPointF(60, y) / dpr));
            vp.benchmarkPointer(scalingPointer(vp, PointerEvent::Move, QPointF(105, y) / dpr));
            vp.benchmarkPointer(scalingPointer(vp, PointerEvent::Move, QPointF(150, y) / dpr));
            vp.benchmarkPointer(scalingPointer(vp, PointerEvent::Release, QPointF(150, y) / dpr));
        }
        vp.setPenColor(colour);
        vp.setPenThickness(thickness);
    } else {
        vp.scrollToPage(1);
    }
    waitReady(vp);
    pump(1500);
    vp.setPerfFrameSink({});
    vp.stopBenchmark();
    QTextStream(stdout) << "live: " << vp.canvasRendererName() << "; first frame "
                        << qRound((firstNs - builtNs) / 1.0e6) << " ms after opening began; "
                        << fmt(procStatusKb("VmRSS:") / 1024.0) << " MB, of it its own "
                        << fmt(procStatusKb("RssAnon:") / 1024.0) << Qt::endl;

    // Not a loop of its own: only in this one Qt says that the last window was closed
    if (const int seconds = qEnvironmentVariableIntValue("SPEEDYNOTE_BENCH_SECONDS")) {
        QTimer::singleShot(seconds * 1000, qGuiApp, &QCoreApplication::quit);
    }
    return QCoreApplication::exec();
}

} // namespace ViewportBenchmark
