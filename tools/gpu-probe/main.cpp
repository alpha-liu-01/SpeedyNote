// ============================================================================
// sn-gpu-probe - ceiling probe for the GPU canvas (R3 Task 2.3). Not shipped.
// ============================================================================
// "Can this device show 60 fps through Qt at all, and with how much ink?"
// Pans a full-screen scene at 1000 logical px/s and reports the frames the
// compositor actually showed (Wayland wp_presentation; elsewhere the render
// callbacks stand in).
//
//   sn-gpu-probe --mode <raster|quad|ink|painter|painter-nocache|painter-stroke|
//                        painter-empty|painter-fill|painter-brush|painter-layers>
//                [--seconds 6] [--strokes 1500]   (strokes per screen)
//
//   raster           QWidget + QPainter blitting a full-screen image (today's
//                    gesture path: a CPU copy per frame, shm to the compositor)
//   quad             QRhiWidget drawing that image as one textured quad
//   ink              quad + N handwriting strokes per screen as raw QRhi ribbon
//                    meshes (static vertex buffer, analytic 1 px fringe AA)
//   painter          QCanvasPainterWidget: image + the same strokes as filled
//                    paths, one cached path group per band
//
// Strokes sit in bands a quarter screen tall (the stand-in for pages/tiles);
// bands off screen are skipped, as a real renderer culls pages.
//   painter-nocache  the same, re-tessellated every frame (pure immediate mode)
//   painter-stroke   diagnostic: the centrelines stroked at a constant width
//                    (convex strips, no stencil fill), cached
//
// Where Canvas Painter's fixed cost per frame comes from (R3.5), no strokes:
//   painter-empty    clears the screen, draws nothing
//   painter-fill     one full-screen fillRect: its shader without a texture
//   painter-brush    the same fill with a minimal custom brush shader
//   painter          with --strokes 0: the full-screen image as well
//   painter-layers   four full-screen fills: the cost per covered pixel
//
// Prints one result line and a JSON object to stdout.
// ============================================================================

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMatrix4x4>
#include <QPainter>
#include <QRandomGenerator>
#include <QRhiWidget>
#include <QScreen>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <rhi/qrhi.h>

#ifdef PROBE_HAVE_CANVAS_PAINTER
#include <QCanvasPainter>
#include <QCanvasCustomBrush>
#include <QCanvasPainterWidget>
#include <QVector4D>
#include <QCanvasPath>
#endif

#include "WaylandPresentation.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <memory>

#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

namespace {

constexpr double kSpeedPx = 1000.0;  // logical px per second

qint64 monoNs()
{
#ifdef Q_OS_LINUX
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
#else
    static QElapsedTimer t = [] { QElapsedTimer e; e.start(); return e; }();
    return t.nsecsElapsed();
#endif
}

double appCpuMs()
{
#ifdef Q_OS_LINUX
    timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1.0e6;
#else
    return -1.0;
#endif
}

qint64 compositorPid()
{
#ifdef Q_OS_LINUX
    const QStringList pids = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs);
    for (const QString& p : pids) {
        bool ok = false;
        const qint64 n = p.toLongLong(&ok);
        if (!ok) {
            continue;
        }
        QFile comm(QStringLiteral("/proc/%1/comm").arg(p));
        if (!comm.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray c = comm.readAll().trimmed();
        if (c == "kwin_wayland" || c == "gnome-shell" || c == "sway" || c == "weston"
            || c == "Hyprland" || c == "phoc") {
            return n;
        }
    }
#endif
    return -1;
}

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
    const QList<QByteArray> fields = s.mid(s.lastIndexOf(')') + 2).split(' ');
    if (fields.size() < 13) {
        return -1.0;
    }
    return (fields[11].toDouble() + fields[12].toDouble()) * 1000.0 / sysconf(_SC_CLK_TCK);
#else
    Q_UNUSED(pid)
    return -1.0;
#endif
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

// ----- Scene ------------------------------------------------------------------

/// Everything in physical pixels; the scene repeats every `period` vertically.
struct Scene {
    QSize screen;          // physical
    qreal dpr = 1.0;
    int period = 0;        // physical px; = 2 * screen height
    QImage paper;          // screen.width() x period, RGB32
    QVector<QPolygonF> outlines;  // stroke outlines (left edge + reversed right edge)
    QVector<QPolygonF> centrelines;
    struct Ribbon { QVector<QPointF> left, right; };
    QVector<Ribbon> ribbons;
    /// Strokes grouped into horizontal bands (like pages/tiles: the unit of
    /// caching and culling). Strokes [first, first + count) are in the band.
    struct Chunk { int first = 0; int count = 0; qreal yMin = 0, yMax = 0; };
    QVector<Chunk> chunks;

    void build(QSize physical, qreal ratio, int strokes)
    {
        screen = physical;
        dpr = ratio;
        period = 2 * physical.height();

        paper = QImage(physical.width(), period, QImage::Format_RGB32);
        paper.fill(QColor(250, 249, 244));
        QPainter p(&paper);
        QRandomGenerator rng(7);
        const int line = qRound(32 * dpr);
        for (int y = line * 3; y < period - line; y += line) {
            p.fillRect(0, y, physical.width(), qMax(1, qRound(dpr)), QColor(200, 210, 230));
            for (int x = qRound(60 * dpr); x < physical.width() - 60 * dpr;) {
                const int w = qRound((20 + rng.bounded(50)) * dpr);
                p.fillRect(x, y - qRound(14 * dpr), w, qRound(10 * dpr), QColor(90, 90, 90));
                x += w + qRound(10 * dpr);
            }
        }
        p.end();

        // Handwriting-like words, like --bench-pan's synthetic ink. `strokes` is
        // per screen; the scene is two screens tall. Generated band by band.
        QRandomGenerator srng(20261221);
        const qreal hwBase = 1.1 * dpr;
        const int bands = 8;  // per period: a band is a quarter screen
        const qreal bandH = qreal(period) / bands;
        const int perBand = (2 * strokes) / bands;
        for (int b = 0; b < bands; ++b) {
          Chunk chunk;
          chunk.first = ribbons.size();
          chunk.yMin = 1e9;
          chunk.yMax = -1e9;
          for (int i = 0; i < perBand; ++i) {
            const QPointF origin(srng.bounded(physical.width() - 120 * dpr) + 30 * dpr,
                                 b * bandH + srng.bounded(bandH));
            const qreal width = (36 + srng.bounded(60.0)) * dpr;
            const int n = 24 + srng.bounded(24);
            const qreal amp = (5.0 + srng.bounded(7.0)) * dpr;
            const qreal freq = 0.25 + srng.bounded(0.2);
            QVector<QPointF> pts;
            QVector<qreal> hw;
            for (int k = 0; k < n; ++k) {
                pts.append(QPointF(origin.x() + width * k / (n - 1),
                                   origin.y() + amp * std::sin(k * freq * M_PI)));
                hw.append(hwBase * (0.55 + 0.45 * std::sin(k * M_PI / (n - 1))));
            }
            centrelines.append(QPolygonF(pts));
            Ribbon r;
            for (int k = 0; k < n; ++k) {
                const QPointF a = pts[qMax(0, k - 1)];
                const QPointF b = pts[qMin(n - 1, k + 1)];
                QPointF d = b - a;
                const qreal len = std::hypot(d.x(), d.y());
                d = len > 0 ? d / len : QPointF(1, 0);
                const QPointF nrm(-d.y(), d.x());
                r.left.append(pts[k] + nrm * hw[k]);
                r.right.append(pts[k] - nrm * hw[k]);
            }
            QPolygonF outline;
            for (const QPointF& q : r.left) outline << q;
            for (int k = r.right.size() - 1; k >= 0; --k) outline << r.right[k];
            const QRectF br = outline.boundingRect();
            chunk.yMin = std::min(chunk.yMin, br.top() - 2);
            chunk.yMax = std::max(chunk.yMax, br.bottom() + 2);
            outlines.append(outline);
            ribbons.append(r);
          }
          chunk.count = ribbons.size() - chunk.first;
          chunks.append(chunk);
        }
    }

    /// Whether band @p c, drawn shifted by @p dy, reaches the screen.
    bool visible(const Chunk& c, qreal dy) const
    {
        return c.yMax + dy >= 0 && c.yMin + dy <= screen.height();
    }
};

// ----- Measurement ------------------------------------------------------------

struct Probe {
    QString mode;
    double seconds = 6.0;
    Scene scene;
    QWidget* view = nullptr;
    std::unique_ptr<WaylandPresentation> presentation;
    qint64 startNs = -1;
    QVector<qint64> renderNs;
    double appCpuStart = 0.0;
    double compositorStart = 0.0;
    qint64 compositor = -1;
    QString rhiBackend, rhiDevice;  // filled by the GPU views
    bool started = false;   // set once presentation feedback is set up
    bool finished = false;

    /// Pan offset (physical px) for this frame; starts the clock on first use.
    double offset()
    {
        if (!started) {
            return 0.0;
        }
        if (startNs < 0) {
            startNs = monoNs();
            appCpuStart = appCpuMs();
            compositor = compositorPid();
            compositorStart = processCpuMs(compositor);
        }
        const double t = (monoNs() - startNs) / 1.0e9;
        return std::fmod(t * kSpeedPx * scene.dpr, scene.period);
    }

    /// Call once per rendered frame, right before it is committed.
    void frame()
    {
        if (!started || finished) {
            return;
        }
        if (presentation) {
            presentation->request(renderNs.size());
        }
        renderNs.append(monoNs());
        if ((renderNs.last() - startNs) / 1.0e9 >= seconds) {
            finish();
            return;
        }
        view->update();
    }

    void finish()
    {
        finished = true;
        const qint64 endNs = monoNs();
        const double appMs = appCpuMs() - appCpuStart;
        const double compMs = processCpuMs(compositor) - compositorStart;
        // Collect the outstanding feedback, then report.
        QElapsedTimer wait;
        wait.start();
        while (presentation && presentation->pending() > 0 && wait.elapsed() < 1500) {
            presentation->dispatch();
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        QVector<qint64> shown;
        QVector<double> refresh;
        int discarded = 0;
        if (presentation) {
            for (const auto& r : presentation->take()) {
                if (r.presented) {
                    shown.append(r.presentNs);
                    if (r.refreshNs) refresh.append(r.refreshNs / 1.0e6);
                } else {
                    ++discarded;
                }
            }
        } else {
            shown = renderNs;
        }
        std::sort(shown.begin(), shown.end());
        const double period = refresh.isEmpty()
            ? 1000.0 / std::max(1.0, view->screen()->refreshRate())
            : percentile(refresh, 0.5);
        QVector<double> iv;
        int missed = 0;
        for (int i = 1; i < shown.size(); ++i) {
            const double ms = (shown[i] - shown[i - 1]) / 1.0e6;
            iv.append(ms);
            missed += std::max(0, static_cast<int>(std::lround(ms / period)) - 1);
        }
        const double activeMs = (endNs - startNs) / 1.0e6;
        const int frames = shown.size();

        QJsonObject o;
        o["mode"] = mode;
        o["qt"] = QString::fromLatin1(qVersion());
        o["platform"] = QGuiApplication::platformName();
        o["screen_px"] = QStringLiteral("%1x%2").arg(scene.screen.width()).arg(scene.screen.height());
        o["strokes"] = scene.outlines.size();
        o["shown_source"] = presentation ? "wp_presentation" : "render callbacks";
        o["renders"] = renderNs.size();
        o["shown"] = frames;
        o["shown_fps"] = frames * 1000.0 / activeMs;
        o["renders_per_s"] = renderNs.size() * 1000.0 / activeMs;
        o["interval_p50_ms"] = percentile(iv, 0.5);
        o["interval_p95_ms"] = percentile(iv, 0.95);
        o["interval_p99_ms"] = percentile(iv, 0.99);
        o["refresh_ms"] = period;
        o["missed_vsyncs"] = missed;
        o["discarded"] = discarded;
        o["app_cpu_ms_per_frame"] = frames ? appMs / frames : -1.0;
        o["compositor_cpu_ms_per_frame"] = (compMs >= 0 && frames) ? compMs / frames : -1.0;
        o["compositor_cpu_pct"] = compMs >= 0 ? 100.0 * compMs / activeMs : -1.0;
        if (!rhiBackend.isEmpty()) {
            o["rhi_backend"] = rhiBackend;
            o["rhi_device"] = rhiDevice;
        }
        std::printf("%-16s shown %5.1f fps | interval p50 %5.1f p95 %5.1f p99 %5.1f ms | missed %d | "
                    "discarded %d | renders %5.1f/s | cpu/frame app %5.2f compositor %5.2f ms\n",
                    qPrintable(mode), o["shown_fps"].toDouble(), o["interval_p50_ms"].toDouble(),
                    o["interval_p95_ms"].toDouble(), o["interval_p99_ms"].toDouble(), missed,
                    discarded, o["renders_per_s"].toDouble(), o["app_cpu_ms_per_frame"].toDouble(),
                    o["compositor_cpu_ms_per_frame"].toDouble());
        std::printf("JSON %s\n", QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
        std::fflush(stdout);
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
    }
};

Probe* g_probe = nullptr;

// ----- Mode 1: raster ----------------------------------------------------------

class RasterView : public QWidget {
public:
    RasterView()
    {
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAttribute(Qt::WA_NoSystemBackground);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        Probe& pr = *g_probe;
        if (m_paper.isNull()) {
            m_paper = pr.scene.paper;
            m_paper.setDevicePixelRatio(pr.scene.dpr);
        }
        const double off = pr.offset() / pr.scene.dpr;
        const double periodL = pr.scene.period / pr.scene.dpr;
        QPainter p(this);
        p.drawImage(QPointF(0, -off), m_paper);
        p.drawImage(QPointF(0, -off + periodL), m_paper);
        p.end();
        pr.frame();
    }

private:
    QImage m_paper;
};

// ----- Modes 2 and 3: raw QRhi -------------------------------------------------

QShader loadShader(const QString& name)
{
    QFile f(name);
    return f.open(QIODevice::ReadOnly) ? QShader::fromSerialized(f.readAll()) : QShader();
}

class RhiView : public QRhiWidget {
public:
    explicit RhiView(bool ink) : m_ink(ink) {}

protected:
    void initialize(QRhiCommandBuffer*) override
    {
        if (m_rhi == rhi()) {
            return;
        }
        m_rhi = rhi();
        Probe& pr = *g_probe;
        pr.rhiBackend = QString::fromLatin1(m_rhi->backendName());
        pr.rhiDevice = QString::fromUtf8(m_rhi->driverInfo().deviceName);
        const Scene& sc = pr.scene;
        QRhiResourceUpdateBatch* u = m_rhi->nextResourceUpdateBatch();

        // Paper: one quad over the screen, uv repeating vertically.
        const float quad[] = {0, 0, 1, 0, 0, 1, 1, 1};
        m_quadVbuf.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(quad)));
        m_quadVbuf->create();
        u->uploadStaticBuffer(m_quadVbuf.get(), quad);
        m_quadUbuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 80));
        m_quadUbuf->create();
        m_tex.reset(m_rhi->newTexture(QRhiTexture::RGBA8, sc.paper.size()));
        m_tex->create();
        u->uploadTexture(m_tex.get(), sc.paper.convertToFormat(QImage::Format_RGBA8888));
        m_sampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                          QRhiSampler::ClampToEdge, QRhiSampler::Repeat));
        m_sampler->create();
        m_quadSrb.reset(m_rhi->newShaderResourceBindings());
        m_quadSrb->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage, m_quadUbuf.get()),
            QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_tex.get(), m_sampler.get())});
        m_quadSrb->create();
        m_quadPipe.reset(m_rhi->newGraphicsPipeline());
        m_quadPipe->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral(":/quad.vert.qsb"))},
                                     {QRhiShaderStage::Fragment, loadShader(QStringLiteral(":/quad.frag.qsb"))}});
        QRhiVertexInputLayout ql;
        ql.setBindings({{2 * sizeof(float)}});
        ql.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
        m_quadPipe->setVertexInputLayout(ql);
        m_quadPipe->setTopology(QRhiGraphicsPipeline::TriangleStrip);
        m_quadPipe->setShaderResourceBindings(m_quadSrb.get());
        m_quadPipe->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        m_quadPipe->create();

        if (m_ink) {
            // Per point 4 vertices: outer-left (a=0), left (1), right (1), outer-right (0);
            // per segment three quads (fringe, core, fringe). Fringe = 1 physical px.
            QVector<float> v;
            QVector<quint32> idx;
            for (int ri = 0; ri < sc.ribbons.size(); ++ri) {
                for (const Scene::Chunk& ch : sc.chunks) {
                    if (ri == ch.first) m_chunkFirstIndex.append(idx.size());
                }
                const Scene::Ribbon& r = sc.ribbons[ri];
                const quint32 base = v.size() / 3;
                for (int k = 0; k < r.left.size(); ++k) {
                    QPointF d = r.left[k] - r.right[k];
                    const qreal len = std::hypot(d.x(), d.y());
                    d = len > 0 ? d / len : QPointF(0, 1);
                    const QPointF ol = r.left[k] + d, orr = r.right[k] - d;
                    v << float(ol.x()) << float(ol.y()) << 0.f
                      << float(r.left[k].x()) << float(r.left[k].y()) << 1.f
                      << float(r.right[k].x()) << float(r.right[k].y()) << 1.f
                      << float(orr.x()) << float(orr.y()) << 0.f;
                }
                for (int k = 0; k + 1 < r.left.size(); ++k) {
                    const quint32 a = base + 4 * k, b = a + 4;
                    for (int s = 0; s < 3; ++s) {
                        idx << a + s << b + s << a + s + 1 << a + s + 1 << b + s << b + s + 1;
                    }
                }
            }
            m_inkIndexCount = idx.size();
            m_chunkFirstIndex.append(idx.size());  // end sentinel
            m_inkVbuf.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, v.size() * sizeof(float)));
            m_inkVbuf->create();
            u->uploadStaticBuffer(m_inkVbuf.get(), v.constData());
            m_inkIbuf.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, idx.size() * sizeof(quint32)));
            m_inkIbuf->create();
            u->uploadStaticBuffer(m_inkIbuf.get(), idx.constData());
            for (int c = 0; c < 2; ++c) {  // two copies: the scene repeats
                m_inkUbuf[c].reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 80));
                m_inkUbuf[c]->create();
                m_inkSrb[c].reset(m_rhi->newShaderResourceBindings());
                m_inkSrb[c]->setBindings({QRhiShaderResourceBinding::uniformBuffer(
                    0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                    m_inkUbuf[c].get())});
                m_inkSrb[c]->create();
            }
            m_inkPipe.reset(m_rhi->newGraphicsPipeline());
            m_inkPipe->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral(":/ink.vert.qsb"))},
                                        {QRhiShaderStage::Fragment, loadShader(QStringLiteral(":/ink.frag.qsb"))}});
            QRhiVertexInputLayout il;
            il.setBindings({{3 * sizeof(float)}});
            il.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0},
                              {0, 1, QRhiVertexInputAttribute::Float, 2 * sizeof(float)}});
            m_inkPipe->setVertexInputLayout(il);
            QRhiGraphicsPipeline::TargetBlend blend;
            blend.enable = true;
            blend.srcColor = QRhiGraphicsPipeline::One;
            blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            blend.srcAlpha = QRhiGraphicsPipeline::One;
            blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            m_inkPipe->setTargetBlends({blend});
            m_inkPipe->setShaderResourceBindings(m_inkSrb[0].get());
            m_inkPipe->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
            m_inkPipe->create();
        }
        m_initial = u;
    }

    void render(QRhiCommandBuffer* cb) override
    {
        Probe& pr = *g_probe;
        const Scene& sc = pr.scene;
        const QSize px = renderTarget()->pixelSize();
        const float off = float(pr.offset());

        QRhiResourceUpdateBatch* u = m_initial ? m_initial : m_rhi->nextResourceUpdateBatch();
        m_initial = nullptr;
        QMatrix4x4 proj = m_rhi->clipSpaceCorrMatrix();
        proj.ortho(0, px.width(), px.height(), 0, -1, 1);
        QMatrix4x4 quadMvp = proj;
        quadMvp.scale(px.width(), px.height());
        const float uv[4] = {1.0f, float(px.height()) / sc.period, 0.0f, off / sc.period};
        u->updateDynamicBuffer(m_quadUbuf.get(), 0, 64, quadMvp.constData());
        u->updateDynamicBuffer(m_quadUbuf.get(), 64, 16, uv);
        if (m_ink) {
            const float color[4] = {20 / 255.f, 30 / 255.f, 70 / 255.f, 1.f};
            for (int c = 0; c < 2; ++c) {
                QMatrix4x4 m = proj;
                m.translate(0, -off + c * sc.period);
                u->updateDynamicBuffer(m_inkUbuf[c].get(), 0, 64, m.constData());
                u->updateDynamicBuffer(m_inkUbuf[c].get(), 64, 16, color);
            }
        }

        cb->beginPass(renderTarget(), Qt::white, {1.0f, 0}, u);
        cb->setViewport({0, 0, float(px.width()), float(px.height())});
        cb->setGraphicsPipeline(m_quadPipe.get());
        cb->setShaderResources();
        const QRhiCommandBuffer::VertexInput qv(m_quadVbuf.get(), 0);
        cb->setVertexInput(0, 1, &qv);
        cb->draw(4);
        if (m_ink) {
            cb->setGraphicsPipeline(m_inkPipe.get());
            const QRhiCommandBuffer::VertexInput iv(m_inkVbuf.get(), 0);
            for (int c = 0; c < 2; ++c) {
                const qreal dy = -off + c * sc.period;
                cb->setShaderResources(m_inkSrb[c].get());
                cb->setVertexInput(0, 1, &iv, m_inkIbuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
                for (int k = 0; k < sc.chunks.size(); ++k) {
                    if (sc.visible(sc.chunks[k], dy)) {
                        const quint32 first = m_chunkFirstIndex[k];
                        cb->drawIndexed(m_chunkFirstIndex[k + 1] - first, 1, first);
                    }
                }
            }
        }
        cb->endPass();
        pr.frame();
    }

private:
    bool m_ink;
    QRhi* m_rhi = nullptr;
    QRhiResourceUpdateBatch* m_initial = nullptr;
    std::unique_ptr<QRhiBuffer> m_quadVbuf, m_quadUbuf, m_inkVbuf, m_inkIbuf, m_inkUbuf[2];
    std::unique_ptr<QRhiTexture> m_tex;
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_quadSrb, m_inkSrb[2];
    std::unique_ptr<QRhiGraphicsPipeline> m_quadPipe, m_inkPipe;
    int m_inkIndexCount = 0;
    QVector<quint32> m_chunkFirstIndex;
};

// ----- Mode 4: Canvas Painter -----------------------------------------------------

#ifdef PROBE_HAVE_CANVAS_PAINTER
class PainterView : public QCanvasPainterWidget {
public:
    PainterView(bool cached, bool strokeMode) : m_cached(cached), m_strokeMode(strokeMode) {}
    /// Diagnostic modes: @p fills full-screen fills instead of the scene.
    PainterView(int fills, bool customBrush) : m_fills(fills), m_customBrush(customBrush) {}

protected:
    void initializeResources(QCanvasPainter* p) override
    {
        const Scene& sc = g_probe->scene;
        if (QRhi* r = rhi()) {
            g_probe->rhiBackend = QString::fromLatin1(r->backendName());
            g_probe->rhiDevice = QString::fromUtf8(r->driverInfo().deviceName);
        }
        if (m_fills >= 0) {
            if (m_customBrush) {
                m_brush.setFragmentShader(QStringLiteral(":/flat.frag.qsb"));
            }
            return;
        }
        m_paper = p->addImage(sc.paper);
        // One path per band, like a cached (page, layer): one group each.
        const qreal inv = 1.0 / sc.dpr;
        for (const Scene::Chunk& ch : sc.chunks) {
            QCanvasPath path;
            for (int k = ch.first; k < ch.first + ch.count; ++k) {
                const QPolygonF& o = m_strokeMode ? sc.centrelines[k] : sc.outlines[k];
                path.moveTo(o[0] * inv);
                for (int j = 1; j < o.size(); ++j) {
                    path.lineTo(o[j] * inv);
                }
                if (!m_strokeMode) {
                    path.closePath();
                }
            }
            m_paths.append(path);
        }
    }

    void paint(QCanvasPainter* p) override
    {
        Probe& pr = *g_probe;
        const Scene& sc = pr.scene;
        const qreal inv = 1.0 / sc.dpr;
        const qreal off = pr.offset() * inv;
        const qreal periodL = sc.period * inv;
        const qreal w = sc.screen.width() * inv;
        if (m_fills >= 0) {
            // The colour moves, so no frame can be skipped as unchanged
            const int c = int(off) % 64;
            for (int i = 0; i < m_fills; ++i) {
                if (m_customBrush) {
                    m_brush.setData1(QVector4D(0.95f, 0.95f, c / 255.0f + 0.7f, 1.0f));
                    p->setFillStyle(m_brush);
                } else {
                    p->setFillStyle(QColor(240, 240, 180 + c, i ? 128 : 255));
                }
                p->fillRect(0, 0, w, sc.screen.height() * inv);
            }
            pr.frame();
            return;
        }
        p->drawImage(m_paper, 0, -off, w, periodL);
        p->drawImage(m_paper, 0, -off + periodL, w, periodL);
        p->setFillStyle(QColor(20, 30, 70));
        p->setStrokeStyle(QColor(20, 30, 70));
        p->setLineWidth(2.2);
        p->setLineCap(QCanvasPainter::LineCap::Round);
        p->setLineJoin(QCanvasPainter::LineJoin::Round);
        for (int c = 0; c < 2; ++c) {
            const qreal dyPx = (-off + c * periodL) * sc.dpr;
            p->save();
            p->translate(0, -off + c * periodL);
            for (int i = 0; i < m_paths.size(); ++i) {
                if (sc.visible(sc.chunks[i], dyPx)) {
                    if (m_strokeMode) {
                        p->stroke(m_paths[i], m_cached ? i : -1);
                    } else {
                        p->fill(m_paths[i], m_cached ? i : -1);
                    }
                }
            }
            p->restore();
        }
        pr.frame();
    }

private:
    bool m_cached = false;
    bool m_strokeMode = false;
    int m_fills = -1;
    bool m_customBrush = false;
    QCanvasCustomBrush m_brush;
    QCanvasImage m_paper;
    QVector<QCanvasPath> m_paths;
};
#endif

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    Probe probe;
    g_probe = &probe;
    probe.mode = QStringLiteral("quad");
    int strokes = 1500;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == QLatin1String("--mode") && i + 1 < args.size()) probe.mode = args[++i];
        else if (args[i] == QLatin1String("--seconds") && i + 1 < args.size()) probe.seconds = args[++i].toDouble();
        else if (args[i] == QLatin1String("--strokes") && i + 1 < args.size()) strokes = args[++i].toInt();
    }

    QWidget* view = nullptr;
    if (probe.mode == QLatin1String("raster")) view = new RasterView;
    else if (probe.mode == QLatin1String("quad")) view = new RhiView(false);
    else if (probe.mode == QLatin1String("ink")) view = new RhiView(true);
#ifdef PROBE_HAVE_CANVAS_PAINTER
    else if (probe.mode == QLatin1String("painter")) view = new PainterView(true, false);
    else if (probe.mode == QLatin1String("painter-nocache")) view = new PainterView(false, false);
    else if (probe.mode == QLatin1String("painter-stroke")) view = new PainterView(true, true);
    else if (probe.mode == QLatin1String("painter-empty")) view = new PainterView(0, false);
    else if (probe.mode == QLatin1String("painter-fill")) view = new PainterView(1, false);
    else if (probe.mode == QLatin1String("painter-brush")) view = new PainterView(1, true);
    else if (probe.mode == QLatin1String("painter-layers")) view = new PainterView(4, false);
#endif
    if (!view) {
        std::fprintf(stderr, "unknown or unavailable mode: %s\n", qPrintable(probe.mode));
        return 2;
    }
    probe.view = view;
    // With fractional scaling the screen reports the next whole ratio; only a
    // window on it knows the real one. So size the scene after showing one.
    QWidget plain;
    plain.showFullScreen();
    for (QElapsedTimer t = [] { QElapsedTimer e; e.start(); return e; }(); t.elapsed() < 800;) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    const qreal dpr = plain.devicePixelRatioF();
    probe.scene.build((QSizeF(plain.size()) * dpr).toSize(), dpr, strokes);
    view->showFullScreen();
    plain.hide();

    // Presentation feedback once the window has a surface; then start drawing.
    QTimer::singleShot(800, view, [&] {
        probe.presentation = WaylandPresentation::create(view->windowHandle());
        probe.started = true;
        view->update();
    });
    return app.exec();
}
