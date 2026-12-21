#pragma once

// ============================================================================
// GpuGoldenTests - GPU frames against the CPU renderer's (R3 Task 4.4)
// ============================================================================
//
//   speedynote --test-gpu-golden
//
// Renders each scene twice from the same viewport: with QPainterCanvasRenderer
// (whose own frames --test-viewport-golden pins to the byte) and with every GPU
// renderer in the build, offscreen, and compares the two with GpuGoldenCompare.
// Then it repeats some scenes with deliberately broken renderers, which must
// fail: a check that cannot fail proves nothing.
//
// The scenes of ViewportGoldenTests run too, reduced to what the renderers draw
// so far: paper, patterns, PDF, ink and the lasso path (ContentRenderer). The
// whole frame is compared as well, for information only until R4.
//   SPEEDYNOTE_GPU_TEST_API=gl|vulkan|d3d11|metal   the graphics API
//   SPEEDYNOTE_GPU_TEST_VALIDATE=1                  Vulkan validation / D3D debug layer
//   SPEEDYNOTE_GPU_GOLDEN_OUT=<dir>                 frames of failures; with
//   SPEEDYNOTE_GPU_GOLDEN_KEEP=1                    of every scene
//   SPEEDYNOTE_GPU_GOLDEN_ONLY=rhi|painter          one renderer (to run them side by side)
//   QT_SCALE_FACTOR=2                               another device pixel ratio
//
// ============================================================================

#include "../../core/Document.h"
#include "../../core/DocumentViewport.h"
#include "../../core/Page.h"
#include "../../core/ViewportGoldenTests.h"
#include "../QPainterCanvasRenderer.h"
#include "GpuGoldenCompare.h"
#include "OffscreenCanvas.h"
#include "RhiMeshRenderer.h"
#ifdef SPEEDYNOTE_CANVAS_PAINTER
#include "CanvasPainterRenderer.h"
#endif

#include <QCoreApplication>
#include <QDir>
#include <QRandomGenerator>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

class GpuGoldenTests {
public:
    static bool runAllTests()
    {
        printf("\n=== GPU golden frames (R3) ===\n");
        // The reference views must paint themselves.
        qunsetenv("SPEEDYNOTE_RENDERER");

        const std::unique_ptr<OffscreenCanvas> canvas = OffscreenCanvas::create();
        if (!canvas) {
            printf("=== GPU golden frames: FAILED (no graphics API) ===\n");
            return false;
        }
        printf("  %s\n", qPrintable(canvas->deviceName()));

        std::vector<Candidate> candidates;
        candidates.push_back({"rhi", CanvasBackend::Rhi, std::make_unique<RhiMeshRenderer>()});
#ifdef SPEEDYNOTE_CANVAS_PAINTER
        candidates.push_back({"painter", CanvasBackend::Painter,
                              std::make_unique<CanvasPainterRenderer>(), true});
#endif

        const QByteArray only = qgetenv("SPEEDYNOTE_GPU_GOLDEN_ONLY");
        if (!only.isEmpty()) {
            candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                            [&](const Candidate& c) { return only != c.name; }),
                             candidates.end());
            if (candidates.empty()) {
                printf("=== GPU golden frames: FAILED (no renderer %s) ===\n", only.constData());
                return false;
            }
        }

        std::vector<Scene> scenes;
        scenes.push_back(emptyScene());
        scenes.push_back(paperScene("paper", 1.0, QPointF(-20, -20)));
        // Fractional edges: exercises the antialiasing of page borders.
        scenes.push_back(paperScene("paper_zoomed_out", 0.37, QPointF(-133.3, -41.7),
                                    LayoutMode::TwoColumn));
        scenes.push_back(edgelessPaperScene());
        const size_t firstInk = scenes.size();
        scenes.push_back(inkScene("ink", 1.0));
        // One document at several zooms, in the order a user might get there:
        // geometry cached at one zoom is reused at the next.
        for (const auto& [name, zoom] : {std::pair{"ink_125", 1.25}, std::pair{"ink_30", 0.3},
                                         std::pair{"ink_900", 9.0}}) {
            scenes.push_back(inkScene(name, zoom));
        }
        scenes.push_back(markerScene("marker_loops", 1.0, false));
        scenes.push_back(markerScene("marker_loops_250", 2.5, false));

        bool ok = true;
        // One renderer per backend for all scenes, as in the app: cached
        // resources must survive changing content.
        for (Candidate& c : candidates) {
            for (const Scene& scene : scenes) {
                const GpuGoldenResult r = check(*canvas, c.backend, *c.renderer, scene, c.name);
                const QLatin1String v(verdict(c, scene.name, r));
                printf("  %s %-8s %-18s %s\n", v.data(), c.name, scene.name,
                       qPrintable(r.summary()));
                ok &= v != QLatin1String("FAIL");
            }
            const Scene& paper = scenes[1];
            const Scene& ink = scenes[firstInk];
            // Each fault must fail the check that is there to catch it.
            struct Broken {
                Fault fault;
                const char* name;
                const Scene& scene;
                bool GpuGoldenResult::*caughtBy;
            };
            for (const Broken& b :
                 {Broken{Fault::Shifted, "shifted", paper, &GpuGoldenResult::shapeOk},
                  Broken{Fault::NoPaper, "no_paper", paper, &GpuGoldenResult::shapeOk},
                  Broken{Fault::Tinted, "tinted", paper, &GpuGoldenResult::colourOk},
                  Broken{Fault::Shifted, "shifted ink", ink, &GpuGoldenResult::shapeOk},
                  Broken{Fault::NoInk, "no_ink", ink, &GpuGoldenResult::shapeOk}}) {
                BrokenRenderer broken(*c.renderer, b.fault);
                const GpuGoldenResult r = check(*canvas, c.backend, broken, b.scene, nullptr);
                const bool caught = !(r.*b.caughtBy);
                printf("  %s %-8s broken: %-10s %s\n", caught ? "PASS" : "FAIL (not caught)",
                       c.name, b.name, qPrintable(r.summary()));
                ok &= caught;
            }
        }
        ok &= sharedScenes(*canvas, candidates);
        for (Candidate& c : candidates) {
            c.renderer->releaseResources();
        }
        ok &= comparisonTests();
        ok &= compoundingTest();
        printf("%s\n", ok ? "=== GPU golden frames: PASSED ===" : "=== GPU golden frames: FAILED ===");
        return ok;
    }

private:
    struct Candidate {
        const char* name;
        CanvasBackend backend;
        std::unique_ptr<CanvasRenderer> renderer;
        /// Strokes near a pixel wide come out harder-edged than they should
        /// (CanvasPainterRenderer, thinStrokeOpacity()): scenes full of them
        /// may miss the tolerance by a little.
        bool thinInkLimit = false;
    };

    /// PASS, FAIL, or KNOWN for the one accepted deviation.
    static const char* verdict(const Candidate& c, const char* scene, const GpuGoldenResult& r)
    {
        if (r.ok()) {
            return "PASS";
        }
        const QLatin1String name(scene);
        const bool thinInk = name == QLatin1String("ink") || name == QLatin1String("ink_30")
            || name == QLatin1String("two_column_zoomed_out");
        const bool close = r.colourPercent >= 98.8
            && r.missing + r.extra <= 60 * std::max(1.0, r.diff.devicePixelRatio());
        return c.thinInkLimit && thinInk && close ? "KNOWN" : "FAIL";
    }

    struct Scene {
        const char* name;
        std::unique_ptr<Document> doc;  // outlives the view
        std::unique_ptr<DocumentViewport> view;
        QVector<QColor> paper;          // flat colours besides the canvas
        bool exactReference = false;    // see exactFrame()
    };

    // ----- Broken on purpose -----

    enum class Fault { Shifted, NoPaper, Tinted, NoInk };

    /// Hands the wrapped renderer a damaged scene.
    class BrokenRenderer final : public CanvasRenderer {
    public:
        BrokenRenderer(CanvasRenderer& inner, Fault fault) : m_inner(inner), m_fault(fault) {}
        void beginFrame(const CanvasScene& scene, const RenderTarget& target) override
        {
            m_scene = scene;
            switch (m_fault) {
            case Fault::Shifted: m_scene.pan += QPointF(3, 3) / m_scene.zoom; break;
            case Fault::NoPaper: m_scene.containers.clear(); break;
            case Fault::Tinted:
                for (SceneContainer& sc : m_scene.containers) {
                    sc.paperColor = sc.paperColor.darker(106);
                }
                break;
            case Fault::NoInk:
                for (SceneContainer& sc : m_scene.containers) {
                    sc.lassoLayer = 0;
                    for (const VectorStroke& s : sc.container.content->layer(0)->strokes()) {
                        m_scene.lassoExcludedIds.insert(s.id);
                    }
                }
                break;
            }
            m_inner.beginFrame(m_scene, target);
        }
        void drawContainers(const CanvasScene&) override { m_inner.drawContainers(m_scene); }
        void drawLiveStroke(const LiveStroke& s) override { m_inner.drawLiveStroke(s); }
        void drawOverlays(const OverlayList& o) override { m_inner.drawOverlays(o); }
        void endFrame() override { m_inner.endFrame(); }
        bool supportsSnapshots() const override { return m_inner.supportsSnapshots(); }
        void drawCachedFrame(const SnapshotFrame& f) override { m_inner.drawCachedFrame(f); }

    private:
        CanvasRenderer& m_inner;
        Fault m_fault;
        CanvasScene m_scene;
    };

    // ----- The shared scenes, reduced to what is drawn so far -----

    /// Passes on a scene without its objects and overlays, except the lasso
    /// path. Applied to both sides, so the pictures show the same things.
    class ContentRenderer final : public CanvasRenderer {
    public:
        explicit ContentRenderer(CanvasRenderer& inner) : m_inner(inner) {}
        void beginFrame(const CanvasScene& scene, const RenderTarget& target) override
        {
            m_scene = scene;
            m_scene.containerOverlays.clear();
            m_scene.documentOverlays.clear();
            m_scene.excludeSelectedObjects = true;
            for (SceneContainer& sc : m_scene.containers) {
                sc.overlayBegin = sc.overlayEnd = 0;
                if (!sc.container.content) {
                    continue;
                }
                for (const auto& object : sc.container.content->objects) {
                    m_scene.excludedObjectIds.insert(object->id);
                    m_scene.excludedObjects.append(object.get());
                }
                const QColor paper = scene.mode == CanvasScene::Mode::Paged
                    ? sc.paperColor : sc.container.content->backgroundColor;
                if (!papers.contains(paper)) {
                    papers.append(paper);
                }
            }
            if (scene.mode == CanvasScene::Mode::Edgeless
                && !papers.contains(scene.edgeless.defaultBackgroundColor)) {
                papers.append(scene.edgeless.defaultBackgroundColor);
            }
            m_inner.beginFrame(m_scene, target);
        }
        void drawContainers(const CanvasScene&) override { m_inner.drawContainers(m_scene); }
        void drawLiveStroke(const LiveStroke&) override {}
        void drawOverlays(const OverlayList& overlays) override
        {
            OverlayList kept;
            for (const OverlayItem& item : overlays) {
                if (item.path) {
                    kept.append(item);
                }
            }
            m_inner.drawOverlays(kept);
        }
        void endFrame() override { m_inner.endFrame(); }
        bool supportsSnapshots() const override { return false; }
        void drawCachedFrame(const SnapshotFrame&) override {}

        QVector<QColor> papers;  ///< The flat colours seen

    private:
        CanvasRenderer& m_inner;
        CanvasScene m_scene;
    };

    static bool sharedScenes(OffscreenCanvas& canvas, std::vector<Candidate>& candidates)
    {
        QTemporaryDir fixtures;
        const QString shapesPdf = fixtures.filePath(QStringLiteral("shapes.pdf"));
        const QString textPdf = fixtures.filePath(QStringLiteral("text.pdf"));
        if (!PdfTileTests::writeSyntheticPdf(shapesPdf)
            || !PdfSearchEngineTests::writeTextPdf(textPdf)) {
            printf("  FAIL could not write the fixture PDFs\n");
            return false;
        }
        bool ok = true;
        const char* name = nullptr;
        int compared = 0;
        ViewportGoldenTests::s_shot = [&](DocumentViewport& view) {
            const QImage whole = view.grab().toImage();
            // Without snapshots every frame is drawn from the content, at the
            // view a gesture shows.
            view.m_gesture.cachedFrame = QPixmap();
            view.m_lassoTool->m_selectionBackgroundSnapshot = QPixmap();
            view.m_objectTool->m_objectDragBackgroundSnapshot = QPixmap();

            QImage reference(whole.size(), QImage::Format_ARGB32_Premultiplied);
            reference.setDevicePixelRatio(whole.devicePixelRatio());
            QPainterCanvasRenderer cpu;
            ContentRenderer content(cpu);
            view.renderFrame(content, RenderTarget::forPaintDevice(&reference), view.rect());

            for (Candidate& c : candidates) {
                ContentRenderer gpuContent(*c.renderer);
                const auto render = [&](CanvasRenderer& renderer) {
                    return canvas.render(c.backend, whole.size(), whole.devicePixelRatio(),
                                         view.m_backgroundColor, [&](const RenderTarget& target) {
                                             view.renderFrame(renderer, target, view.rect());
                                         });
                };
                const QImage frame = render(gpuContent);
                QVector<QColor> flat = content.papers;
                flat.append(view.m_backgroundColor);
                const GpuGoldenResult r = GpuGolden::compare(reference, frame, flat);
                const GpuGoldenResult all = GpuGolden::compare(whole, render(*c.renderer), flat);
                const QLatin1String v(verdict(c, name, r));
                printf("  %s %-8s %-22s %s [whole frame %.2f%%]\n", v.data(), c.name, name,
                       qPrintable(r.summary()), all.colourPercent);
                keepFrames(reference, frame, r, name, c.name);
                ok &= v != QLatin1String("FAIL");
                ++compared;
            }
            return reference;
        };
        for (const ViewportGoldenTests::Scene& scene :
             ViewportGoldenTests::allScenes(shapesPdf, textPdf)) {
            name = scene.name;
            const int before = compared;
            if (scene.render().isNull() || compared == before) {
                printf("  FAIL %s: could not render the scene\n", scene.name);
                ok = false;
            }
        }
        ViewportGoldenTests::s_shot = nullptr;
        return ok;
    }

    // ----- Scenes -----

    /// A page of handwriting with crossing colours (their order shows), dots
    /// and hairlines, on lined paper.
    static Scene inkScene(const char* name, qreal zoom)
    {
        Scene s{name, Document::createNew(QStringLiteral("GpuGoldenInk")), nullptr,
                {QColor(Qt::white)}};
        Page* page = s.doc->page(0);
        page->backgroundType = Page::BackgroundType::Lines;
        page->backgroundColor = Qt::white;
        QRandomGenerator rng(20261221);
        const QColor colours[] = {QColor(20, 30, 70), QColor(190, 30, 30), QColor(0, 110, 60)};
        for (int i = 0; i < 260; ++i) {
            VectorStroke stroke;
            stroke.color = colours[i % 20 < 16 ? 0 : i % 3];
            stroke.baseThickness = i % 13 == 0 ? 0.8 : (i % 17 == 0 ? 9.0 : 2.2);
            const QPointF from(40 + rng.bounded(620.0), 50 + (i % 26) * 32.0);
            const int points = i % 11 == 0 ? 1 : 24;
            for (int k = 0; k < points; ++k) {
                StrokePoint pt;
                pt.pos = from + QPointF(3.2 * k, 9.0 * std::sin(k * 0.9 + i));
                pt.pressure = 0.5 + 0.5 * std::sin(k * 0.13);
                stroke.points.append(pt);
            }
            stroke.updateBoundingBox();
            page->activeLayer()->addStroke(stroke);
        }
        s.view = makeView(s.doc.get());
        s.view->setZoomLevel(zoom);
        // Multiples of 40 logical pixels are whole at every scale tested
        s.view->setPanOffset((zoom > 2 ? QPointF(1840, 2280) : QPointF(-40, -40)) / zoom);
        s.exactReference = true;
        return s;
    }

    /// Thick translucent strokes that cross themselves. @p split cuts each in
    /// two, which darkens the crossings: what a renderer without per-stroke
    /// blending would show.
    static Scene markerScene(const char* name, qreal zoom, bool split)
    {
        Scene s{name, Document::createNew(QStringLiteral("GpuGoldenMarker")), nullptr,
                {QColor(Qt::white)}};
        Page* page = s.doc->page(0);
        page->backgroundType = Page::BackgroundType::None;
        page->backgroundColor = Qt::white;
        for (int i = 0; i < 4; ++i) {
            VectorStroke stroke;
            stroke.color = i % 2 ? QColor(255, 120, 0, 110) : QColor(255, 210, 0, 128);
            stroke.baseThickness = 44.0;
            const QPointF centre(180 + (i % 2) * 330.0, 160 + (i / 2) * 260.0);
            const int points = 64;
            for (int k = 0; k <= points; ++k) {
                if (split && k == points / 2) {
                    stroke.updateBoundingBox();
                    page->activeLayer()->addStroke(stroke);
                    stroke.points.remove(0, stroke.points.size() - 1);
                    stroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                }
                const qreal t = 0.3 + 2 * M_PI * k / points;  // a figure of eight
                StrokePoint pt;
                pt.pos = centre + QPointF(130 * std::sin(t), 90 * std::sin(2 * t));
                pt.pressure = 0.8;
                stroke.points.append(pt);
            }
            stroke.updateBoundingBox();
            page->activeLayer()->addStroke(stroke);
        }
        s.view = makeView(s.doc.get());
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(QPointF(-40, -40) / zoom);
        s.exactReference = true;
        return s;
    }

    /// The marker scenes must be able to fail on a darkened crossing.
    static bool compoundingTest()
    {
        const Scene once = markerScene("once", 1.0, false);
        const Scene twice = markerScene("twice", 1.0, true);
        const GpuGoldenResult r = GpuGolden::compare(
            once.view->grab().toImage(), twice.view->grab().toImage(),
            {QColor(Qt::white), once.view->m_backgroundColor});
        const bool caught = !r.colourOk;
        printf("  %s compare: darkened crossings  %s\n", caught ? "PASS" : "FAIL (not caught)",
               qPrintable(r.summary()));
        return caught;
    }

    static std::unique_ptr<DocumentViewport> makeView(Document* doc)
    {
        auto view = std::make_unique<DocumentViewport>();
        view->resize(800, 600);
        view->setDarkMode(false);
        view->setDocument(doc);
        view->m_showTileBoundaries = false;
        view->grab();  // applies the initial fit-to-width zoom
        QCoreApplication::processEvents();
        return view;
    }

    static Scene emptyScene()
    {
        Scene s{"empty", nullptr, nullptr, {}};
        s.view = makeView(nullptr);
        return s;
    }

    static Scene paperScene(const char* name, qreal zoom, QPointF pan,
                            LayoutMode layout = LayoutMode::SingleColumn)
    {
        Scene s{name, Document::createNew(QStringLiteral("GpuGolden")), nullptr, {}};
        while (s.doc->pageCount() < 6) {
            s.doc->addPage();
        }
        for (int i = 0; i < s.doc->pageCount(); ++i) {
            Page* page = s.doc->page(i);
            page->backgroundType = Page::BackgroundType::None;
            page->backgroundColor = (i % 2) ? QColor(255, 244, 214) : QColor(Qt::white);
        }
        s.paper = {QColor(Qt::white), QColor(255, 244, 214)};
        s.view = makeView(s.doc.get());
        s.view->setLayoutMode(layout);
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(pan);
        return s;
    }

    static Scene edgelessPaperScene()
    {
        Scene s{"paper_edgeless",
                Document::createNew(QStringLiteral("GpuGoldenEdgeless"), Document::Mode::Edgeless),
                nullptr, {QColor(250, 249, 244), QColor(214, 232, 255)}};
        s.doc->defaultBackgroundType = Page::BackgroundType::None;
        s.doc->defaultBackgroundColor = s.paper[0];
        Page* tile = s.doc->getOrCreateTile(0, 0);
        tile->backgroundType = Page::BackgroundType::None;
        tile->backgroundColor = s.paper[1];
        s.view = makeView(s.doc.get());
        s.view->setZoomLevel(0.63);
        s.view->setPanOffset(QPointF(-301.3, -207.9));
        return s;
    }

    // ----- Comparison -----

    /// @p label null: don't write images (an expected failure).
    static GpuGoldenResult check(OffscreenCanvas& canvas, CanvasBackend backend,
                                 CanvasRenderer& renderer, const Scene& scene, const char* label)
    {
        DocumentViewport& view = *scene.view;
        const QImage reference =
            scene.exactReference ? exactFrame(view) : view.grab().toImage();
        const QImage frame = canvas.render(
            backend, reference.size(), reference.devicePixelRatio(), view.m_backgroundColor,
            [&](const RenderTarget& target) { view.renderFrame(renderer, target, view.rect()); });
        QVector<QColor> flat = scene.paper;
        flat.append(view.m_backgroundColor);
        const GpuGoldenResult r = GpuGolden::compare(reference, frame, flat);
        if (label) {
            keepFrames(reference, frame, r, scene.name, label);
        }
        return r;
    }

    /// The CPU renderer's picture without its caches: vectors drawn at four
    /// times the resolution and averaged. In normal frames it puts translucent
    /// strokes and the high-zoom cache up to half a pixel off, which shows
    /// against a renderer that does not. Needs a view on whole device pixels.
    static QImage exactFrame(DocumentViewport& view)
    {
        class DirectRenderer final : public CanvasRenderer {
        public:
            void beginFrame(const CanvasScene& scene, const RenderTarget& target) override
            {
                m_scene = scene;
                m_scene.devicePixelRatio = target.paintDevice->devicePixelRatio();
                for (SceneContainer& sc : m_scene.containers) {
                    sc.tier = VectorLayer::RenderTier::Direct;
                    sc.focusRect = QRectF(-1e5, -1e5, 2e5, 2e5);
                }
                m_cpu.beginFrame(m_scene, target);
            }
            void drawContainers(const CanvasScene&) override { m_cpu.drawContainers(m_scene); }
            void drawLiveStroke(const LiveStroke&) override {}
            void drawOverlays(const OverlayList&) override {}
            void endFrame() override { m_cpu.endFrame(); }
            bool supportsSnapshots() const override { return false; }
            void drawCachedFrame(const SnapshotFrame&) override {}

        private:
            QPainterCanvasRenderer m_cpu;
            CanvasScene m_scene;
        };
        const qreal dpr = view.devicePixelRatioF();
        // Less on dense screens: past 10,000 px the CPU renderer gives up on
        // blending a translucent stroke as one.
        const int scale = dpr >= 2.0 ? 2 : 4;
        const QSize pixels = view.grab().size();
        QImage large(pixels * scale, QImage::Format_RGB32);
        large.setDevicePixelRatio(dpr * scale);
        DirectRenderer direct;
        view.renderFrame(direct, RenderTarget::forPaintDevice(&large), view.rect());

        QImage frame(pixels, QImage::Format_RGB32);
        frame.setDevicePixelRatio(dpr);
        for (int y = 0; y < pixels.height(); ++y) {
            auto* to = reinterpret_cast<QRgb*>(frame.scanLine(y));
            for (int x = 0; x < pixels.width(); ++x) {
                int r = 0, g = 0, b = 0;
                for (int j = 0; j < scale; ++j) {
                    const auto* from =
                        reinterpret_cast<const QRgb*>(large.constScanLine(y * scale + j))
                        + x * scale;
                    for (int i = 0; i < scale; ++i) {
                        r += qRed(from[i]);
                        g += qGreen(from[i]);
                        b += qBlue(from[i]);
                    }
                }
                const int n = scale * scale;
                to[x] = qRgb((r + n / 2) / n, (g + n / 2) / n, (b + n / 2) / n);
            }
        }
        return frame;
    }

    /// Writes the pictures of a failed comparison, or of all if asked to.
    static void keepFrames(const QImage& reference, const QImage& frame, const GpuGoldenResult& r,
                           const char* scene, const char* label)
    {
        if (r.ok() && qEnvironmentVariableIntValue("SPEEDYNOTE_GPU_GOLDEN_KEEP") == 0) {
            return;
        }
        QString out = qEnvironmentVariable("SPEEDYNOTE_GPU_GOLDEN_OUT");
        if (out.isEmpty()) {
            out = QDir::temp().filePath(QStringLiteral("speedynote-gpu-golden"));
        }
        QDir().mkpath(out);
        const QString base = QDir(out).filePath(
            QStringLiteral("%1.%2").arg(QLatin1String(scene), QLatin1String(label)));
        reference.save(base + QStringLiteral(".cpu.png"));
        frame.save(base + QStringLiteral(".gpu.png"));
        r.diff.save(base + QStringLiteral(".diff.png"));
        printf("  frames in %s\n", qPrintable(out));
    }

    /// The comparison itself, on drawn-up images: what it lets pass and what
    /// it catches.
    static bool comparisonTests()
    {
        const QColor paper(Qt::white);
        const auto line = [&](qreal x, qreal width, bool antialiased = true) {
            QImage image(200, 200, QImage::Format_RGB32);
            image.fill(paper);
            QPainter p(&image);
            p.setRenderHint(QPainter::Antialiasing, antialiased);
            p.setPen(QPen(Qt::black, width));
            p.drawLine(QPointF(x, 20), QPointF(x + 7, 180));
            return image;
        };
        const QImage base = line(100, 1.5);
        QImage blank(base.size(), QImage::Format_RGB32);
        blank.fill(paper);
        struct Case {
            const char* name;
            QImage frame;
            bool shapeOk;
        };
        const Case cases[] = {
            {"identical", base, true},
            {"other antialiasing", line(100, 1.5, false), true},
            {"half a pixel off", line(100.5, 1.5), true},
            {"thin line missing", blank, false},
            {"3 px off", line(103, 1.5), false},
            {"twice too thick", line(100, 6.0), false},
        };
        bool ok = true;
        for (const Case& c : cases) {
            const GpuGoldenResult r = GpuGolden::compare(base, c.frame, {paper});
            const bool pass = r.shapeOk == c.shapeOk;
            printf("  %s compare: %-20s %s\n", pass ? "PASS" : "FAIL", c.name,
                   qPrintable(r.summary()));
            ok &= pass;
        }
        return ok;
    }
};
