// ============================================================================
// GpuInkBench - --bench-ink: what ink costs each renderer (R3.5)
// ============================================================================
// See ViewportBenchmark.h. Frames go to a texture and are timed until the GPU
// has finished them, CPU and GPU one after the other: a cost to compare, not a
// frame rate.
// ============================================================================

#include "ViewportBenchmark.h"

#include "SyntheticInk.h"

#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../viewport/QPainterCanvasRenderer.h"
#include "../viewport/gpu/OffscreenCanvas.h"
#include "../viewport/gpu/RhiMeshRenderer.h"
#ifdef SPEEDYNOTE_CANVAS_PAINTER
#include "../viewport/gpu/CanvasPainterRenderer.h"
#endif

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTextStream>

#include <algorithm>
#include <ctime>
#include <functional>
#include <memory>
#include <vector>

class GpuInkBench {
public:
    static int run(const QString& outDir, const QString& label)
    {
        GpuInkBench bench;
        bench.m_canvas = OffscreenCanvas::create();
        if (!bench.m_canvas) {
            return 2;
        }
        const QDir dir(outDir.isEmpty() ? QStringLiteral("bench-ink") : outDir);
        dir.mkpath(QStringLiteral("."));

        bench.rebuild();
        bench.zoomLevels();
        bench.overview();
        bench.lassoPath();
        return bench.report(dir, label) ? 0 : 3;
    }

private:
    static constexpr QSize kPixels{2048, 1536};  // the Acer's screen
    static constexpr int kWarmUp = 4;

    struct Renderer {
        QString name;
        CanvasBackend backend;
        std::unique_ptr<CanvasRenderer> renderer;
    };

    /// New renderers each time: no cache left over from the last case.
    static std::vector<Renderer> renderers(bool withCpu)
    {
        std::vector<Renderer> all;
        if (withCpu) {
            all.push_back({QStringLiteral("cpu"), CanvasBackend::Cpu,
                           std::make_unique<QPainterCanvasRenderer>()});
        }
        all.push_back({QStringLiteral("rhi"), CanvasBackend::Rhi,
                       std::make_unique<RhiMeshRenderer>()});
#ifdef SPEEDYNOTE_CANVAS_PAINTER
        for (const bool cached : {true, false}) {
            auto painter = std::make_unique<CanvasPainterRenderer>();
            painter->setInkCached(cached);
            all.push_back({cached ? QStringLiteral("painter") : QStringLiteral("painter-nocache"),
                           CanvasBackend::Painter, std::move(painter)});
        }
#endif
        return all;
    }

    struct Cost {
        double frameMs = 0.0;
        double cpuMs = 0.0;  ///< Of this thread
    };

    static double threadCpuMs()
    {
#ifdef Q_OS_LINUX
        timespec ts;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
        return ts.tv_sec * 1000.0 + ts.tv_nsec / 1.0e6;
#else
        return 0.0;
#endif
    }

    Cost drawFrame(DocumentViewport& view, CanvasBackend backend, CanvasRenderer& renderer)
    {
        const qreal dpr = view.devicePixelRatioF();
        QElapsedTimer timer;
        const double cpu = threadCpuMs();
        timer.start();
        if (backend == CanvasBackend::Cpu) {
            if (m_image.isNull()) {
                m_image = QImage(kPixels, QImage::Format_RGB32);
                m_image.setDevicePixelRatio(dpr);
            }
            view.renderFrame(renderer, RenderTarget::forPaintDevice(&m_image), view.rect());
        } else {
            m_canvas->renderOnly(backend, kPixels, dpr, view.m_backgroundColor,
                                 [&](const RenderTarget& target) {
                                     view.renderFrame(renderer, target, view.rect());
                                 });
        }
        return {timer.nsecsElapsed() / 1.0e6, threadCpuMs() - cpu};
    }

    static Cost median(QVector<Cost> costs)
    {
        const auto middle = [&](double Cost::*field) {
            std::sort(costs.begin(), costs.end(),
                      [field](const Cost& a, const Cost& b) { return a.*field < b.*field; });
            return costs.at(costs.size() / 2).*field;
        };
        return {middle(&Cost::frameMs), middle(&Cost::cpuMs)};
    }

    /// Frames of a slow pan, or fewer if they take very long.
    Cost panCost(DocumentViewport& view, const Renderer& r, int frames = 24)
    {
        const QPointF start = view.m_camera.pan();
        QVector<Cost> costs;
        QElapsedTimer total;
        total.start();
        for (int i = 0; i < kWarmUp + frames; ++i) {
            view.m_camera.setPan(start + QPointF(0, i % 8) / view.m_camera.zoom());
            const Cost cost = drawFrame(view, r.backend, *r.renderer);
            if (i >= kWarmUp) {
                costs.append(cost);
            }
            if (costs.size() >= 5 && total.elapsed() > 2500) {
                break;
            }
        }
        view.m_camera.setPan(start);
        return median(costs);
    }

    static std::unique_ptr<DocumentViewport> makeView(Document* doc, qreal zoom, QPointF pan)
    {
        auto view = std::make_unique<DocumentViewport>();
        view->resize((QSizeF(kPixels) / view->devicePixelRatioF()).toSize());
        view->setDarkMode(false);
        view->setDocument(doc);
        view->m_showTileBoundaries = false;
        view->grab();  // applies the initial zoom
        view->m_camera.setZoom(zoom);
        view->m_camera.setPan(pan);
        return view;
    }

    void add(const char* test, const QString& renderer, const QString& what, int strokes,
             const Cost& cost, double extraMs = -1.0, double megabytes = -1.0)
    {
        QJsonObject o;
        o["test"] = QLatin1String(test);
        o["renderer"] = renderer;
        o["case"] = what;
        o["strokes"] = strokes;
        o["frame_ms"] = cost.frameMs;
        o["cpu_ms"] = cost.cpuMs;
        o["extra_ms"] = extraMs;
        o["ink_mb"] = megabytes;
        m_rows.append(o);
        QTextStream(stdout) << test << " | " << renderer << " | " << what << " | " << strokes
                            << " strokes | frame " << QString::number(cost.frameMs, 'f', 2)
                            << " ms, cpu " << QString::number(cost.cpuMs, 'f', 2) << " | extra "
                            << QString::number(extraMs, 'f', 2) << " | "
                            << QString::number(megabytes, 'f', 1) << " MB" << Qt::endl;
    }

    static double inkMegabytes(const Renderer& r)
    {
        const auto* rhi = dynamic_cast<const RhiMeshRenderer*>(r.renderer.get());
        return rhi ? rhi->inkBytes() / 1048576.0 : -1.0;
    }

    /// @p count words that cover an area of @p size, which a screen shows at
    /// @p zoom: they look the same whatever the zoom.
    static void addWords(VectorLayer* layer, QRandomGenerator& rng, QSizeF size, qreal zoom,
                         int count)
    {
        for (int i = 0; i < count; ++i) {
            const qreal width = 36 + rng.bounded(60.0);
            VectorStroke s = SyntheticInk::word(
                rng, QPointF(rng.bounded(size.width() * zoom - width),
                             10 + rng.bounded(size.height() * zoom - 20)), width);
            for (StrokePoint& p : s.points) {
                p.pos /= zoom;
            }
            s.baseThickness /= zoom;
            s.updateBoundingBox();
            layer->addStroke(s);
        }
    }

    // ----- Cases -----

    /// extra_ms: what the frame after a change to the layer takes longer.
    void rebuild()
    {
        for (const int strokes : {300, 1500}) {
            auto doc = Document::createNew(QStringLiteral("InkBench"));
            Page* page = doc->page(0);
            QRandomGenerator rng(1);
            addWords(page->activeLayer(), rng, page->size, 1.0, strokes);
            auto view = makeView(doc.get(), 1.0, QPointF(-20, 0));
            for (const Renderer& r : renderers(true)) {
                const Cost steady = panCost(*view, r);
                QVector<Cost> after;
                for (int i = 0; i < 12; ++i) {
                    page->activeLayer()->invalidateStrokeCache();
                    after.append(drawFrame(*view, r.backend, *r.renderer));
                    drawFrame(*view, r.backend, *r.renderer);
                }
                add("rebuild", r.name, QStringLiteral("one page"), strokes, steady,
                    median(after).frameMs - steady.frameMs, inkMegabytes(r));
            }
        }
    }

    /// extra_ms: microseconds per stroke, against the same view without ink.
    void zoomLevels()
    {
        for (const qreal zoom : {0.2, 1.0, 10.0}) {
            std::vector<double> empty;
            for (const int strokes : {0, 300, 1500}) {
                auto doc = Document::createNew(QStringLiteral("InkBench"),
                                               Document::Mode::Edgeless);
                doc->defaultBackgroundType = Page::BackgroundType::None;
                Page* tile = doc->getOrCreateTile(0, 0);
                tile->backgroundType = Page::BackgroundType::None;
                auto view = makeView(doc.get(), zoom, QPointF(0, 0));
                const QSizeF shown = QSizeF(view->size()) / zoom;
                QRandomGenerator rng(2);
                addWords(tile->activeLayer(), rng, shown, zoom, strokes);
                int k = 0;
                for (const Renderer& r : renderers(false)) {
                    const Cost cost = panCost(*view, r);
                    if (strokes == 0) {
                        empty.push_back(cost.frameMs);
                    }
                    add("zoom", r.name, QStringLiteral("%1%").arg(qRound(zoom * 100)), strokes,
                        cost, strokes ? (cost.frameMs - empty[k]) * 1000.0 / strokes : 0.0,
                        inkMegabytes(r));
                    ++k;
                }
            }
        }
    }

    /// extra_ms: the first frame, which builds everything.
    void overview()
    {
        for (const int side : {4, 8}) {
            auto doc = Document::createNew(QStringLiteral("InkBench"), Document::Mode::Edgeless);
            const qreal t = Document::EDGELESS_TILE_SIZE;
            QRandomGenerator rng(3);
            int strokes = 0;
            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    Page* tile = doc->getOrCreateTile(x, y);
                    SyntheticInk::fill(tile, rng, QSizeF(t, t));
                    strokes += tile->activeLayer()->strokeCount();
                }
            }
            auto view = makeView(doc.get(), 0.1, QPointF(-1000, -1000));
            for (const Renderer& r : renderers(false)) {
                const Cost first = drawFrame(*view, r.backend, *r.renderer);
                add("overview", r.name, QStringLiteral("%1 x %1 tiles at 10%").arg(side), strokes,
                    panCost(*view, r, 12), first.frameMs, inkMegabytes(r));
            }
        }
    }

    /// extra_ms: what the growing lasso path adds to a frame.
    void lassoPath()
    {
        auto doc = Document::createNew(QStringLiteral("InkBench"));
        auto view = makeView(doc.get(), 1.0, QPointF(-20, 0));

        /// Adds the overlay LassoController would.
        class WithLasso final : public CanvasRenderer {
        public:
            CanvasRenderer* inner = nullptr;
            OverlayItem item;
            void beginFrame(const CanvasScene& s, const RenderTarget& t) override
            {
                inner->beginFrame(s, t);
            }
            void drawContainers(const CanvasScene& s) override { inner->drawContainers(s); }
            void drawLiveStroke(const LiveStroke&) override {}
            void drawOverlays(const OverlayList&) override { inner->drawOverlays({item}); }
            void endFrame() override { inner->endFrame(); }
            bool supportsSnapshots() const override { return false; }
            void drawCachedFrame(const SnapshotFrame&) override {}
        };
        for (const Renderer& r : renderers(false)) {
            const Cost without = panCost(*view, r);
            LassoPathCache cache;
            QPolygonF path;
            const auto point = [&](int i) {
                const qreal a = i * 0.02;
                path << QPointF(view->width() * (0.5 + 0.4 * std::cos(a)),
                                view->height() * (0.5 + 0.4 * std::sin(a)));
            };
            for (int i = 0; i < 200; ++i) {
                point(i);
            }
            cache.reset(kPixels, view->devicePixelRatioF(), 1.0, QPointF());
            WithLasso lasso;
            lasso.inner = r.renderer.get();
            QVector<Cost> costs;
            for (int i = 0; i < kWarmUp + 24; ++i) {
                point(200 + i);
                cache.update(path, [](const QPointF& p) { return p; });
                lasso.item = Overlay::pixmapAt(&cache.pixmap(), QPointF(0, 0), true, false);
                lasso.item.path = &path;
                lasso.item.pen = LassoPathCache::pen();
                const Cost cost = drawFrame(*view, r.backend, lasso);
                if (i >= kWarmUp) {
                    costs.append(cost);
                }
            }
            const Cost with = median(costs);
            add("lasso", r.name, QStringLiteral("path of 200 points"), 0, with,
                with.frameMs - without.frameMs);
        }
    }

    // ----- Report -----

    bool report(const QDir& dir, const QString& label) const
    {
        QJsonObject root;
        root["label"] = label;
        root["device"] = m_canvas->deviceName();
        root["qt"] = QLatin1String(qVersion());
        root["rows"] = m_rows;
        QFile json(dir.filePath(QStringLiteral("ink.json")));
        if (!json.open(QIODevice::WriteOnly)) {
            return false;
        }
        json.write(QJsonDocument(root).toJson());

        QString text;
        QTextStream md(&text);
        md << "# --bench-ink " << label << "\n\n" << m_canvas->deviceName() << ", Qt " << qVersion()
           << ", " << kPixels.width() << " x " << kPixels.height() << " px\n\n"
           << "extra: rebuild = ms after an edit; zoom = us per stroke; overview = first frame ms; "
              "lasso = ms added\n\n"
           << "| Test | Case | Strokes | Renderer | Frame ms | CPU ms | Extra | Ink MB |\n"
           << "|---|---|---|---|---|---|---|---|\n";
        const auto number = [](const QJsonValue& v, int digits) {
            return v.toDouble() == -1.0 ? QStringLiteral("-")
                                        : QString::number(v.toDouble(), 'f', digits);
        };
        for (const QJsonValue& v : m_rows) {
            const QJsonObject o = v.toObject();
            md << "| " << o["test"].toString() << " | " << o["case"].toString() << " | "
               << o["strokes"].toInt() << " | " << o["renderer"].toString() << " | "
               << number(o["frame_ms"], 2) << " | " << number(o["cpu_ms"], 2) << " | "
               << number(o["extra_ms"], 2) << " | " << number(o["ink_mb"], 1) << " |\n";
        }
        md.flush();
        QFile file(dir.filePath(QStringLiteral("ink.md")));
        return file.open(QIODevice::WriteOnly) && file.write(text.toUtf8()) > 0;
    }

    std::unique_ptr<OffscreenCanvas> m_canvas;
    QImage m_image;
    QJsonArray m_rows;
};

int ViewportBenchmark::runInk(const QString& outDir, const QString& label)
{
    return GpuInkBench::run(outDir, label);
}
