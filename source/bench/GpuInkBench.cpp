// ============================================================================
// GpuInkBench - --bench-ink: what ink costs (R3.5)
// ============================================================================
// See ViewportBenchmark.h. Frames go to a texture and are timed until the GPU
// has finished them, CPU and GPU one after the other: a cost to compare, not a
// frame rate.
// ============================================================================

#include "ViewportBenchmark.h"

#include "SyntheticInk.h"

#include "../viewport/CanvasWidget.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../viewport/QPainterCanvasRenderer.h"
#include "../viewport/gpu/OffscreenCanvas.h"
#include "../viewport/gpu/GpuCanvasRenderer.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTextStream>

#include <algorithm>
#include <cmath>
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

        const QString only = qEnvironmentVariable("SPEEDYNOTE_BENCH_INK");
        if (only.isEmpty()) {
            bench.rebuild();
            bench.zoomLevels();
        }
        if (only != QLatin1String("overlays")) {
            bench.overview();
        }
        if (only != QLatin1String("overview")) {
            bench.overlays();
        }
        return bench.report(dir, label) ? 0 : 3;
    }

private:
    static constexpr QSize kPixels{2048, 1536};  // the Acer's screen
    static constexpr int kWarmUp = 4;

    struct Renderer {
        QString name;
        bool gpu;
        std::unique_ptr<CanvasRenderer> renderer;
    };

    /// New renderers each time: no cache left over from the last case.
    static std::vector<Renderer> renderers(bool withCpu)
    {
        std::vector<Renderer> all;
        if (withCpu) {
            all.push_back({QStringLiteral("cpu"), false,
                           std::make_unique<QPainterCanvasRenderer>()});
        }
        all.push_back({QStringLiteral("gpu"), true,
                       std::make_unique<GpuCanvasRenderer>()});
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

    Cost drawFrame(DocumentViewport& view, bool gpu, CanvasRenderer& renderer)
    {
        const qreal dpr = view.devicePixelRatioF();
        QElapsedTimer timer;
        const double cpu = threadCpuMs();
        timer.start();
        if (!gpu) {
            if (m_image.isNull()) {
                m_image = QImage(kPixels, QImage::Format_RGB32);
                m_image.setDevicePixelRatio(dpr);
            }
            view.renderFrame(renderer, RenderTarget::forPaintDevice(&m_image), view.rect());
        } else {
            m_canvas->renderOnly(kPixels, dpr, [&](const RenderTarget& target) {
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
            const Cost cost = drawFrame(view, r.gpu, *r.renderer);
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

    static CanvasWidget::Owned makeView(Document* doc, qreal zoom, QPointF pan)
    {
        auto view = CanvasWidget::createOwned();
        CanvasWidget::of(view)->resize((QSizeF(kPixels) / view->devicePixelRatioF()).toSize());
        view->setDarkMode(false);
        view->setDocument(doc);
        view->m_showTileBoundaries = false;
        CanvasWidget::of(view)->grab();  // applies the initial zoom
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
        const auto* gpu = dynamic_cast<const GpuCanvasRenderer*>(r.renderer.get());
        return gpu ? gpu->inkBytes() / 1048576.0 : -1.0;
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
                    after.append(drawFrame(*view, r.gpu, *r.renderer));
                    drawFrame(*view, r.gpu, *r.renderer);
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
        for (const int side : {4, 6, 8}) {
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
            // Six across is what five of them can touch: the GPU canvas's limit
            const qreal zoom = side == 6 ? 0.2 : 0.1;
            auto view = makeView(doc.get(), zoom,
                                 side == 6 ? QPointF(512, 512) : QPointF(-1000, -1000));
            for (const Renderer& r : renderers(false)) {
                const Cost first = drawFrame(*view, r.gpu, *r.renderer);
                const Cost cost = panCost(*view, r, 12);
                add("overview", r.name,
                    QStringLiteral("%1 x %1 tiles at %2%, %3k vertices").arg(side)
                        .arg(qRound(zoom * 100)).arg(r.renderer->inkVertices() / 1000),
                    strokes, cost, first.frameMs, inkMegabytes(r));
            }
        }
    }

    /// Hands the wrapped renderer overlays of its own.
    class WithOverlays final : public CanvasRenderer {
    public:
        CanvasRenderer* inner = nullptr;
        OverlayList items;
        LiveStroke live;
        void beginFrame(const CanvasScene& s, const RenderTarget& t) override
        {
            inner->beginFrame(s, t);
        }
        void drawContainers(const CanvasScene& s) override
        {
            CanvasScene scene = s;
            for (const OverlayItem& item : std::as_const(items)) {
                if (item.kind == OverlayItem::Kind::Strokes) {
                    scene.lassoExcludedIds.insert(QStringLiteral("selected"));
                }
            }
            inner->drawContainers(scene);
        }
        void drawLiveStroke(const LiveStroke&) override {}
        void drawOverlays(const OverlayList&) override
        {
            if (live.active()) {
                inner->drawLiveStroke(live);
            }
            inner->drawOverlays(items);
        }
        void endFrame() override { inner->endFrame(); }
        bool supportsSnapshots() const override { return false; }
        bool wantsOverlayPixmaps() const override { return false; }
        void drawCachedFrame(const SnapshotFrame&) override {}
    };

    /// extra_ms: what overlays that change with every frame add to it.
    void overlays()
    {
        auto doc = Document::createNew(QStringLiteral("InkBench"));
        auto view = makeView(doc.get(), 1.0, QPointF(-20, 0));
        const QSizeF size = view->size();

        // As LassoController makes them
        QPolygonF path;
        const auto lasso = [&](int frame, int points) {
            while (path.size() < points + frame) {
                const qreal a = path.size() * 0.02;
                const qreal r = 0.4 - 0.00005 * path.size();
                path << QPointF(size.width() * (0.5 + r * std::cos(a)),
                                size.height() * (0.5 + r * std::sin(a)));
            }
            return OverlayList{Overlay::path(&path, QTransform(), LassoPathCache::pen())};
        };
        VectorLayer layer;
        QRandomGenerator rng(5);
        addWords(&layer, rng, size, 1.0, 500);
        const auto selection = [&](qreal angle) {
            OverlayItem strokes;
            strokes.kind = OverlayItem::Kind::Strokes;
            strokes.strokes = layer.strokes();
            strokes.strokesTransform.translate(size.width() / 2, size.height() / 2);
            strokes.strokesTransform.rotate(angle);
            strokes.strokesTransform.translate(-size.width() / 2, -size.height() / 2);
            const QPolygonF box = strokes.strokesTransform.map(
                QPolygonF({{40, 40}, {size.width() - 40, 40},
                           {size.width() - 40, size.height() - 40}, {40, size.height() - 40}}));
            return OverlayList{strokes,
                               Overlay::polygon(box, QPen(Qt::white, 1, Qt::DashLine), Qt::NoBrush),
                               Overlay::polygon(box, QPen(Qt::black, 1, Qt::DashLine), Qt::NoBrush)};
        };
        const auto highlights = [&](int frame) {
            OverlayList items;
            for (int i = 0; i < 60; ++i) {
                items << Overlay::rect(QRectF(60, 20 + frame % 8 + i * size.height() / 62,
                                              size.width() - 120, size.height() / 90),
                                       Qt::NoPen, QColor(0, 120, 215, 100));
            }
            return items;
        };
        struct Case {
            const char* what;
            int strokes;
            std::function<OverlayList(int)> items;
            int live = 0;  ///< Points of a stroke being drawn
            QColor colour = Qt::black;
        };
        const Case cases[] = {
            {"lasso path of 200 points", 0, [&](int i) { return lasso(i, 200); }},
            {"lasso path of 3000 points", 0, [&](int i) { return lasso(i, 3000); }},
            {"eraser circle", 0,
             [&](int i) {
                 return OverlayList{Overlay::ellipse(QPointF(300 + i, 300), 40, 40,
                                                     QPen(Qt::gray, 1, Qt::DashLine), Qt::NoBrush)};
             }},
            {"text selected on the whole page", 0, highlights},
            {"selection at rest", 500, [&](int) { return selection(0); }},
            {"selection being turned", 500, [&](int i) { return selection(i); }},
            {"writing, 100 points", 1, [](int) { return OverlayList(); }, 100},
            {"writing, 3000 points", 1, [](int) { return OverlayList(); }, 3000},
            {"marker, 3000 points", 1, [](int) { return OverlayList(); }, 3000,
             QColor(255, 200, 0, 128)},
        };
        for (const Renderer& r : renderers(false)) {
            panCost(*view, r);  // until the GPU's clock has settled
            const Cost without = panCost(*view, r);
            for (const Case& c : cases) {
                path.clear();
                WithOverlays with;
                with.inner = r.renderer.get();
                VectorStroke stroke;
                stroke.id = QLatin1String(c.what);
                stroke.color = c.colour;
                stroke.baseThickness = c.colour.alpha() < 255 ? 24.0 : 3.0;
                QVector<Cost> costs;
                for (int i = 0; i < kWarmUp + 24; ++i) {
                    with.items = c.items(i);
                    while (c.live && stroke.points.size() < c.live + 4 * i) {  // at 240 Hz
                        const qreal at = stroke.points.size();
                        StrokePoint p;
                        p.pos = QPointF(100 + std::fmod(at * 0.6, size.width() - 200)
                                            + 20 * std::sin(at * 0.15),
                                        120 + 90 * std::floor(at * 0.6 / (size.width() - 200))
                                            + 30 * std::cos(at * 0.15));
                        p.pressure = 0.7 + 0.3 * std::sin(at * 0.05);
                        stroke.points.append(p);
                    }
                    with.live.stroke = c.live ? &stroke : nullptr;
                    const Cost cost = drawFrame(*view, r.gpu, with);
                    if (i >= kWarmUp) {
                        costs.append(cost);
                    }
                }
                const Cost cost = median(costs);
                add("overlays", r.name, QLatin1String(c.what), c.strokes, cost,
                    cost.frameMs - without.frameMs, inkMegabytes(r));
            }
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
              "overlays = ms added\n\n"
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
