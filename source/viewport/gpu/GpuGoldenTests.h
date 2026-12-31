#pragma once

// ============================================================================
// GpuGoldenTests - GPU frames against the CPU renderer's (R3 Task 4.4)
// ============================================================================
//
//   speedynote --test-gpu-golden
//
// Renders each scene twice from the same viewport: with QPainterCanvasRenderer
// (whose own frames --test-viewport-golden pins to the byte) and offscreen with
// GpuCanvasRenderer, and compares the two with GpuGoldenCompare. Then it repeats
// some scenes with a deliberately broken renderer, which must fail: a check that
// cannot fail proves nothing.
//
// The scenes of ViewportGoldenTests run too, with everything drawn from geometry
// on both sides (ContentRenderer). The frame that the viewport paints itself, from
// snapshots and cached pictures, is compared as well, for information only.
//   SPEEDYNOTE_GPU_TEST_API=gl|vulkan|d3d11|d3d12|metal   the graphics API
//   SPEEDYNOTE_GPU_TEST_VALIDATE=1                  Vulkan validation / D3D debug layer
//   SPEEDYNOTE_GPU_GOLDEN_OUT=<dir>                 frames of failures; with
//   SPEEDYNOTE_GPU_GOLDEN_KEEP=1                    of every scene
//   SPEEDYNOTE_GPU_GOLDEN_PART=own|live|shared      a part of the suite, to run
//                                                   them side by side
//   SPEEDYNOTE_GPU_TEST_PART=1                      each frame as a part of a larger
//                                                   one, as in Qt Quick
//   SPEEDYNOTE_GEN_GOLDEN=1                         record the GPU's frames, which
//                                                   GpuFrameRecord compares later
//                                                   ones with
//   QT_SCALE_FACTOR=2                               another device pixel ratio
//
// ============================================================================

#include "../TestCanvas.h"
#include "../ContentLoader.h"
#include "../../core/Document.h"
#include "../../core/DocumentViewport.h"
#include "../../core/Page.h"
#include "../../core/PageBackgroundTests.h"
#include "../../core/ViewportGoldenTests.h"
#include "../../objects/ObjectPictureTests.h"
#include "../QPainterCanvasRenderer.h"
#include "../tools/StrokeTiles.h"
#include "GpuFrameRecord.h"
#include "GpuGoldenCompare.h"
#include "OffscreenCanvas.h"
#include "GpuCanvasRenderer.h"

#include <QCoreApplication>
#include <QDir>
#include <QHash>
#include <QMap>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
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
        GpuFrameRecord record(canvas->deviceName());
        s_record = &record;

        const QString part = qEnvironmentVariable("SPEEDYNOTE_GPU_GOLDEN_PART");
        bool ok = true;
        if (part.isEmpty() || part == QLatin1String("own")) {
            ok &= ownScenes(*canvas);
        }
        if (part.isEmpty() || part == QLatin1String("live")) {
            ok &= liveMeshTest();
            ok &= liveStrokeTest(*canvas);
        }
        if (part.isEmpty() || part == QLatin1String("shared")) {
            GpuCanvasRenderer renderer;
            ok &= sharedScenes(*canvas, renderer);
            renderer.releaseResources();
        }
        s_record = nullptr;
        ok &= record.finish();
        printf("%s\n", ok ? "=== GPU golden frames: PASSED ===" : "=== GPU golden frames: FAILED ===");
        return ok;
    }

private:
    static inline GpuFrameRecord* s_record = nullptr;

    struct Scene {
        const char* name;
        std::unique_ptr<Document> doc;  // outlives the view
        TestCanvas::Owned view;
        QVector<QColor> paper;          // flat colours besides the canvas
        bool exactReference = false;    // see exactFrame()
        QImage reference;               // if not of the same document
    };

    static bool ownScenes(OffscreenCanvas& canvas)
    {
        std::vector<Scene> scenes;
        scenes.push_back(emptyScene());
        scenes.push_back(paperScene("paper", 1.0, QPointF(-20, -20)));
        // Fractional edges: exercises the antialiasing of page borders.
        scenes.push_back(paperScene("paper_zoomed_out", 0.37, QPointF(-133.3, -41.7),
                                    PageLayout::twoColumns()));
        scenes.push_back(edgelessPaperScene());
        const size_t firstInk = scenes.size();
        scenes.push_back(inkScene("ink", 1.0));
        // One document at several zooms, in the order a user might get there:
        // geometry cached at one zoom is reused at the next.
        for (const auto& [name, zoom] : {std::pair{"ink_125", 1.25}, std::pair{"ink_30", 0.3},
                                         std::pair{"ink_900", 9.0}}) {
            scenes.push_back(inkScene(name, zoom));
        }
        // Another size: nothing may keep the projection of the frame before.
        scenes.push_back(inkScene("ink_other_size", 1.0, QSize(520, 680)));
        scenes.push_back(markerScene("marker_loops", 1.0, false));
        scenes.push_back(markerScene("marker_loops_250", 2.5, false));
        for (const auto& [name, zoom] : {std::pair{"template", 1.0}, std::pair{"template_40", 0.4},
                                         std::pair{"template_300", 3.0}}) {
            scenes.push_back(templateScene(name, zoom, false));
        }
        scenes.push_back(templateScene("template_tiles", 1.0, true));
        for (const auto& [name, zoom] : {std::pair{"template_text", 1.0},
                                         std::pair{"template_text_40", 0.4},
                                         std::pair{"template_text_300", 3.0}}) {
            scenes.push_back(templateScene(name, zoom, false, true));
        }
        const size_t firstLayers = scenes.size();
        scenes.push_back(layerScene("layers", 1.0, QPointF(-40, -40)));
        // Two pages next to each other, whose layers share a texture
        scenes.push_back(layerScene("layers_two_pages", 0.4, QPointF(-100, -100)));
        scenes.push_back(layerScene("layers_other_size", 1.0, QPointF(-40, -40), QSize(520, 680)));
        const size_t firstTiles = scenes.size();
        for (const auto& [name, zoom] : {std::pair{"tiles", 1.0}, std::pair{"tiles_150", 1.5}}) {
            scenes.push_back(tileScene(name, zoom, false));
        }
        scenes.push_back(tileScene("tiles_layer", 1.0, true));
        scenes.push_back(overviewScene());
        for (const auto& [name, zoom] : {std::pair{"objects", 1.0}, std::pair{"objects_40", 0.4},
                                         std::pair{"objects_160", 1.6},
                                         std::pair{"objects_300", 3.0}}) {
            scenes.push_back(objectScene(name, zoom, false));
        }
        scenes.push_back(objectScene("objects_tiles", 1.0, true));
        scenes.push_back(turnedScene("objects_turned", 1.0));
        scenes.push_back(turnedScene("objects_turned_250", 2.5));
        scenes.push_back(largeScene("objects_large", 0.4));
        scenes.push_back(largeScene("objects_large_400", 4.0));

        bool ok = true;
        // One renderer for all scenes, as in the app: cached resources must
        // survive changing content.
        GpuCanvasRenderer renderer;
        for (const Scene& scene : scenes) {
            const GpuGoldenResult r = check(canvas, renderer, scene, true);
            printf("  %s %-18s %s\n", r.ok() ? "PASS" : "FAIL", scene.name,
                   qPrintable(r.summary()));
            ok &= r.ok();
        }
        const Scene& paper = scenes[1];
        const Scene& ink = scenes[firstInk];
        const Scene& layers = scenes[firstLayers];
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
              Broken{Fault::NoInk, "no_ink", ink, &GpuGoldenResult::shapeOk},
              Broken{Fault::NoOpacity, "no_opacity", layers, &GpuGoldenResult::colourOk}}) {
            BrokenRenderer broken(renderer, b.fault);
            const GpuGoldenResult r = check(canvas, broken, b.scene, false);
            const bool caught = !(r.*b.caughtBy);
            printf("  %s broken: %-10s %s\n", caught ? "PASS" : "FAIL (not caught)", b.name,
                   qPrintable(r.summary()));
            ok &= caught;
        }
        ok &= refinementTest(canvas);
        ok &= editTest(canvas);
        ok &= sameAddressTest(canvas);
        ok &= layerTest(canvas);
        ok &= objectEditTest(canvas);
        ok &= objectLoadingTest(canvas);
        ok &= objectLayoutTest(canvas);
        renderer.releaseResources();  // all of them share one limit
        ok &= objectBudgetTest(canvas);
        ok &= liftedTest(canvas);
        ok &= tileEdgeTest(canvas);
        ok &= selectionTest(canvas);
        ok &= floatInkTest(canvas);
        ok &= overlayTest(canvas);
        renderer.releaseResources();
        PageBackground::testTemplate = nullptr;
        ok &= comparisonTests();
        ok &= compoundingTest();
        ok &= tileOverlapTest(scenes[firstTiles]);
        return ok;
    }

    // ----- Broken on purpose -----

    enum class Fault { Shifted, NoPaper, Tinted, NoInk, NoOpacity };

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
            case Fault::NoOpacity: setOpacities(1.0); break;
            }
            m_inner.beginFrame(m_scene, target);
        }
        void drawContainers(const CanvasScene&) override { m_inner.drawContainers(m_scene); }
        void drawLiveStroke(const LiveStroke& s) override { m_inner.drawLiveStroke(s); }
        void drawOverlays(const OverlayList& o) override { m_inner.drawOverlays(o); }
        void endFrame() override
        {
            m_inner.endFrame();
            if (m_fault == Fault::NoOpacity) {
                setOpacities(-1.0);
            }
        }
        bool supportsSnapshots() const override { return m_inner.supportsSnapshots(); }
        void drawCachedFrame(const SnapshotFrame& f) override { m_inner.drawCachedFrame(f); }

    private:
        /// Of every layer; below 0 puts back what it was.
        void setOpacities(qreal opacity)
        {
            for (const SceneContainer& sc : std::as_const(m_scene.containers)) {
                for (int i = 0; i < sc.container.content->layerCount(); ++i) {
                    VectorLayer* layer = sc.container.content->layer(i);
                    if (opacity >= 0.0) {
                        m_opacities.insert(layer, layer->opacity);
                    }
                    layer->opacity = opacity >= 0.0 ? opacity : m_opacities.value(layer);
                }
            }
        }

        CanvasRenderer& m_inner;
        Fault m_fault;
        CanvasScene m_scene;
        QHash<VectorLayer*, qreal> m_opacities;
    };

    // ----- The shared scenes -----

    /// Passes on a scene, pages on whole pixels, overlays and the stroke being
    /// drawn as geometry, for both sides alike. @p overlays: whether to draw any.
    class ContentRenderer final : public CanvasRenderer {
    public:
        explicit ContentRenderer(CanvasRenderer& inner, bool overlays = true)
            : m_inner(inner), m_overlays(overlays) {}
        void beginFrame(const CanvasScene& scene, const RenderTarget& target) override
        {
            m_scene = scene;
            if (!m_overlays) {
                m_scene.documentOverlays.clear();
            }
            for (SceneContainer& sc : m_scene.containers) {
                sc.overlayEnd = m_overlays ? sc.overlayEnd : sc.overlayBegin;
                if (scene.mode == CanvasScene::Mode::Paged) {
                    // The GPU puts pages on whole pixels (SceneBackground::originPx).
                    // The reference too, or small text would differ between them.
                    sc.container.originDoc = scene.pan + SceneBackground::originPx(scene, sc)
                        / (scene.zoom * scene.devicePixelRatio);
                }
                if (!sc.container.content) {
                    continue;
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
        void drawLiveStroke(const LiveStroke& stroke) override
        {
            if (m_overlays) {
                m_inner.drawLiveStroke(stroke);
            }
        }
        void drawOverlays(const OverlayList& overlays) override
        {
            OverlayList items = m_overlays ? overlays : OverlayList();
            if (changeOverlays) {
                changeOverlays(items);
            }
            for (OverlayItem& item : items) {
                item.antialias = true;  // the CPU saves that for the eraser's circle
            }
            m_inner.drawOverlays(items);
        }
        void endFrame() override { m_inner.endFrame(); }
        bool supportsSnapshots() const override { return false; }
        bool wantsOverlayPixmaps() const override { return false; }
        void drawCachedFrame(const SnapshotFrame&) override {}

        QVector<QColor> papers;  ///< The flat colours seen
        std::function<void(OverlayList&)> changeOverlays;  ///< Those of the view

    private:
        CanvasRenderer& m_inner;
        bool m_overlays;
        CanvasScene m_scene;
    };

    /// Into images of the format that windows have, Qt on Windows draws text with
    /// coloured edges (ClearType). Text in a texture can't have them: they need to
    /// know what is behind.
    static constexpr QImage::Format kReferenceFormat = QImage::Format_RGBA8888_Premultiplied;

    static bool sharedScenes(OffscreenCanvas& canvas, GpuCanvasRenderer& renderer)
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
            const QImage whole = TestCanvas::of(view).grab().toImage();
            // Without snapshots every frame is drawn from the content, at the
            // view a gesture shows.
            view.m_gesture.cachedFrame = QPixmap();
            view.m_lassoTool->m_selectionBackgroundSnapshot = QPixmap();
            view.m_objectTool->m_objectDragBackgroundSnapshot = QPixmap();

            QImage reference(whole.size(), kReferenceFormat);
            reference.setDevicePixelRatio(whole.devicePixelRatio());
            QPainterCanvasRenderer cpu;
            ContentRenderer content(cpu);
            view.renderFrame(content, RenderTarget::forPaintDevice(&reference), view.rect());

            ContentRenderer gpuContent(renderer);
            const auto render = [&](CanvasRenderer& r) {
                return canvas.render(whole.size(), whole.devicePixelRatio(),
                                     [&](const RenderTarget& target) {
                                         view.renderFrame(r, target, view.rect());
                                     });
            };
            const QImage frame = render(gpuContent);
            QVector<QColor> flat = content.papers;
            flat.append(view.m_backgroundColor);
            const GpuGoldenResult r = GpuGolden::compare(reference, frame, flat);
            const GpuGoldenResult all = GpuGolden::compare(whole, render(renderer), flat);
            printf("  %s %-22s %s [whole frame %.2f%%]\n", r.ok() ? "PASS" : "FAIL", name,
                   qPrintable(r.summary()), all.colourPercent);
            keepFrames(reference, frame, r, name);
            ok &= r.ok();
            ++compared;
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
        ok &= pdfStates(canvas, shapesPdf);
        ok &= pdfLifetimeTest(canvas, fixtures);
        ok &= pdfInPiecesTest(canvas, shapesPdf);
        return ok;
    }

    // ----- PDF pages, in every state their images can be in -----

    /// Passes on a scene with its PDF plans changed.
    class PlanRenderer final : public CanvasRenderer {
    public:
        using Change = std::function<void(const SceneContainer&, PdfTileCache::DrawPlan&)>;
        PlanRenderer(CanvasRenderer& inner, Change change)
            : m_inner(inner), m_change(std::move(change)) {}
        void beginFrame(const CanvasScene& scene, const RenderTarget& target) override
        {
            m_scene = scene;
            for (SceneContainer& sc : m_scene.containers) {
                plans += sc.hasPdfPlan ? 1 : 0;
                if (sc.hasPdfPlan && m_change) {
                    m_change(sc, sc.pdfPlan);
                }
            }
            // How often the PDF images paint each pixel of the view, on average
            QVector<SceneImage> images;
            SceneBackground::appendPdf(m_scene, images);
            const QRectF view(QPointF(0, 0),
                              QSizeF(scene.viewportRect.size()) * scene.devicePixelRatio);
            layers = 0.0;
            for (const SceneImage& image : std::as_const(images)) {
                const QRectF seen = image.target & view;
                layers += seen.width() * seen.height() / (view.width() * view.height());
            }
            m_inner.beginFrame(m_scene, target);
        }
        void drawContainers(const CanvasScene&) override { m_inner.drawContainers(m_scene); }
        void drawLiveStroke(const LiveStroke&) override {}
        void drawOverlays(const OverlayList&) override {}
        void endFrame() override { m_inner.endFrame(); }
        bool supportsSnapshots() const override { return false; }
        void drawCachedFrame(const SnapshotFrame&) override {}

        int plans = 0;
        qreal layers = 0.0;

    private:
        CanvasRenderer& m_inner;
        Change m_change;
        CanvasScene m_scene;
    };

    static QPixmap stretched(const QPixmap& pixmap, const QSize& size)
    {
        QPixmap out(size);
        QPainter p(&out);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawPixmap(QRectF(QPointF(0, 0), size), pixmap, QRectF(pixmap.rect()));
        return out;
    }

    /// The CPU renderer stretches what stands in for a sharp tile without
    /// smoothing, to save time; a GPU smooths it for free. So the reference gets
    /// it stretched already.
    static void smoothStandIns(const SceneContainer& sc, PdfTileCache::DrawPlan& plan)
    {
        const QSizeF page = sc.container.content->size * sc.pdfDeviceScale;
        if (!plan.base.isNull() && !plan.baseIsFinal) {
            plan.base = stretched(plan.base, QSize(qRound(page.width()), qRound(page.height())));
        }
        for (auto& [rect, pixmap] : plan.placeholders) {
            const QSize size(qRound(rect.width()), qRound(rect.height()));
            if (size != pixmap.size() && !size.isEmpty()) {
                pixmap = stretched(pixmap, size);
            }
        }
    }

    /// A PDF at a zoom, with what is in view rendered, and nothing else of it.
    static Scene pdfScene(const QString& path, qreal zoom, QPointF panPx, bool dark)
    {
        Scene s{"pdf", Document::createForPdf(QStringLiteral("GpuGoldenPdf"), path), nullptr, {}};
        if (!s.doc) {
            return s;
        }
        PdfTileCache::instance().dropPdf(path);
        s.view = makeView(s.doc.get());
        s.view->setPdfDarkModeEnabled(dark);
        s.view->setDarkMode(dark);
        if (dark) s.view->setAroundColor(QColor(0x4d, 0x4d, 0x4d));  // the frames were recorded with this
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(panPx / zoom);
        if (!ViewportGoldenTests::waitPdfComplete(*s.view)) {
            printf("  FAIL the PDF was not rendered\n");
            s.view.reset();
        }
        return s;
    }

    static QImage framed(OffscreenCanvas& canvas, CanvasRenderer& renderer, DocumentViewport& view)
    {
        const qreal dpr = view.devicePixelRatioF();
        return canvas.render(TestCanvas::of(view).grab().size(), dpr, [&](const RenderTarget& target) {
            view.renderFrame(renderer, target, view.rect());
        });
    }

    static bool pdfStates(OffscreenCanvas& canvas, const QString& path)
    {
        using Plan = PdfTileCache::DrawPlan;
        const auto nothing = [](const SceneContainer&, Plan&) {};
        const auto onlyBase = [](const SceneContainer&, Plan& plan) {
            for (const auto& tile : std::as_const(plan.exact)) {
                plan.missing.append(tile.first);
            }
            plan.exact.clear();
        };
        const auto half = [](const SceneContainer&, Plan& plan) {
            for (int i = int(plan.exact.size()) - 1; i >= 0; i -= 2) {
                plan.missing.append(plan.exact.takeAt(i).first);
            }
        };
        const auto noImages = [](const SceneContainer&, Plan& plan) { plan = Plan(); };
        struct State {
            const char* name;
            qreal zoom;
            std::function<void(const SceneContainer&, Plan&)> change;
            std::function<void(DocumentViewport&)> before;  ///< Without events: nothing arrives
        };
        // The first page, whose text fills the view. It and its images are whole
        // device pixels at these zooms, or the two would round differently.
        const QPointF panPx(120, 80);
        const State states[] = {
            {"complete", 1.5, nothing, {}},
            {"zoomed_out", 0.5, nothing, {}},
            {"zoomed_in", 4.0, nothing, {}},
            {"base_only", 1.5, onlyBase, {}},
            {"half_there", 1.5, half, {}},
            {"nothing_yet", 1.5, noImages, {}},
            {"after_zoom", 1.5, nothing, [&](DocumentViewport& v) {
                 v.setZoomLevel(3.0);
                 v.setPanOffset(panPx / 3.0);
             }},
            {"after_theme", 1.5, nothing, [](DocumentViewport& v) {
                 const bool dark = !v.m_isDarkMode;
                 v.setPdfDarkModeEnabled(dark);
                 v.setDarkMode(dark);
                 if (dark) v.setAroundColor(QColor(0x4d, 0x4d, 0x4d));
             }},
        };
        bool ok = true;
        GpuCanvasRenderer renderer;
        for (const bool dark : {false, true}) {
            for (const State& state : states) {
                const QByteArray name =
                    QByteArray("pdf_") + state.name + (dark ? "_dark" : "_light");
                // Zoomed out, only that page too
                const Scene s = pdfScene(path, state.zoom,
                                         state.zoom < 1.0 ? QPointF(120, -80) : panPx, dark);
                if (!s.view) {
                    return false;
                }
                if (state.before) {
                    state.before(*s.view);
                }
                QImage reference(TestCanvas::of(s.view)->grab().size(), kReferenceFormat);
                reference.setDevicePixelRatio(s.view->devicePixelRatioF());
                QPainterCanvasRenderer cpu;
                PlanRenderer reduced(cpu, [&](const SceneContainer& sc, Plan& plan) {
                    state.change(sc, plan);
                    smoothStandIns(sc, plan);
                });
                s.view->renderFrame(reduced, RenderTarget::forPaintDevice(&reference),
                                    s.view->rect());
                PlanRenderer shown(renderer, state.change);
                const QImage frame = framed(canvas, shown, *s.view);
                const QVector<QColor> flat{s.view->pdfPaperColor(), s.view->m_backgroundColor};
                const GpuGoldenResult r = GpuGolden::compare(reference, frame, flat);
                printf("  %s %-22s %s\n", r.ok() ? "PASS" : "FAIL", name.constData(),
                       qPrintable(r.summary()));
                keepFrames(reference, frame, r, name.constData());
                ok &= r.ok() && shown.plans > 0;
                if (shown.layers > 1.1) {
                    printf("  FAIL %s paints the view %.2f times\n", name.constData(), shown.layers);
                    ok = false;
                }

                if (qstrcmp(state.name, "half_there") == 0) {
                    PlanRenderer broken(renderer, [&](const SceneContainer& sc, Plan& plan) {
                        half(sc, plan);
                        plan.base = QPixmap();
                    });
                    const bool caught =
                        !GpuGolden::compare(reference, framed(canvas, broken, *s.view), flat).ok();
                    printf("  %s broken: %s without what stands in\n",
                           caught ? "PASS" : "FAIL (not caught)", name.constData());
                    ok &= caught;
                }
            }
        }
        renderer.releaseResources();
        return ok;
    }

    /// A texture goes when the tile cache lets its image go: for its budget, or
    /// because the file changed. And a missing file leaves the paper.
    static bool pdfLifetimeTest(OffscreenCanvas& canvas, const QTemporaryDir& dir)
    {
        const QString path = dir.filePath(QStringLiteral("changing.pdf"));
        if (!PdfTileTests::writeSyntheticPdf(path)) {
            return false;
        }
        bool ok = true;
        const auto check = [&ok](bool pass, const char* what) {
            printf("  %s pdf: %s\n", pass ? "PASS" : "FAIL", what);
            ok &= pass;
        };
        for (const bool dark : {false, true}) {
            PdfTileTests::writeSyntheticPdf(path);
            const Scene s = pdfScene(path, 1.5, QPointF(200, 300), dark);
            if (!s.view) {
                return false;
            }
            GpuCanvasRenderer renderer;
            const QImage before = framed(canvas, renderer, *s.view);
            const qint64 view = renderer.pdfBytes();
            // Zooming leaves tiles of many scales in the cache
            PdfTileCache& cache = PdfTileCache::instance();
            bool within = view > 0;
            qint64 most = 0;
            for (int i = 0; i < 12; ++i) {
                s.view->setZoomLevel(1.5 + 0.1 * i);
                s.view->setPanOffset(QPointF(200, 300) / s.view->m_camera.zoom());
                ViewportGoldenTests::waitPdfComplete(*s.view);
                (void)framed(canvas, renderer, *s.view);
                const PdfTileCache::Stats stats = cache.stats();
                within &= renderer.pdfBytes() <= stats.detailBytes + stats.baseBytes;
                most = std::max(most, renderer.pdfBytes());
            }
            check(within && most > view, "never more on the GPU than in the tile cache");
            QThread::msleep(PdfTileStore::kPinMs + 20);
            cache.trim();
            TestCanvas::of(s.view)->resize(120, 80);
            (void)framed(canvas, renderer, *s.view);
            const PdfTileCache::Stats stats = cache.stats();
            check(renderer.pdfBytes() <= stats.detailBytes + stats.baseBytes
                      && renderer.pdfBytes() < most,
                  "what the cache trims goes from the GPU");
            TestCanvas::of(s.view)->resize(800, 600);
            (void)TestCanvas::of(s.view)->grab();
            s.view->setZoomLevel(1.5);
            s.view->setPanOffset(QPointF(200, 300) / 1.5);

            // Another version of the file, in its place. Windows does not let go
            // of one that was open; there the notebook gets another path.
            s.doc->unloadPdf();
            s.view->notifyPdfChanged();
            const QString changed =
                QFile::remove(path) ? path : dir.filePath(QStringLiteral("changed.pdf"));
            check(PdfTileTests::writeSyntheticPdf(changed, 1) && s.doc->loadPdf(changed),
                  changed == path ? "another file in its place" : "another file instead");
            s.view->notifyPdfChanged();
            const QImage paper = framed(canvas, renderer, *s.view);
            const QColor middle = paper.pixelColor(paper.width() / 2, paper.height() / 2);
            check(renderer.pdfBytes() == 0 && middle.rgb() == s.view->pdfPaperColor().rgb(),
                  "a changed file shows nothing of the old one");
            ViewportGoldenTests::waitPdfComplete(*s.view);
            const QImage after = framed(canvas, renderer, *s.view);
            GpuCanvasRenderer fresh;
            check(after != before && after == framed(canvas, fresh, *s.view), "then the new one");
            fresh.releaseResources();

            // The file is gone
            s.doc->unloadPdf();
            s.view->notifyPdfChanged();
            QFile::remove(changed);
            (void)TestCanvas::of(s.view)->grab();
            QImage reference(after.size(), kReferenceFormat);
            reference.setDevicePixelRatio(s.view->devicePixelRatioF());
            QPainterCanvasRenderer cpu;
            s.view->renderFrame(cpu, RenderTarget::forPaintDevice(&reference), s.view->rect());
            PlanRenderer counted(renderer, {});
            const QImage frame = framed(canvas, counted, *s.view);
            const GpuGoldenResult r = GpuGolden::compare(
                reference, frame, {s.view->pdfPaperColor(), s.view->m_backgroundColor});
            keepFrames(reference, frame, r, dark ? "pdf_missing_dark" : "pdf_missing_light");
            check(counted.plans == 0 && r.ok() && renderer.pdfBytes() == 0
                      && frame.pixel(frame.width() / 2, frame.height() / 2)
                             == s.view->pdfPaperColor().rgb(),
                  "a missing file leaves the paper, as on the CPU");
            renderer.releaseResources();
        }
        return ok;
    }

    /// While the view moves, a frame uploads one piece and shows what it has.
    static bool pdfInPiecesTest(OffscreenCanvas& canvas, const QString& path)
    {
        const qint64 most = GpuCanvasRenderer::pdfPiece();
        const Scene s = pdfScene(path, 3.0, QPointF(200, 300), false);
        if (!s.view) {
            return false;
        }
        (void)TestCanvas::of(s.view)->grab();
        GpuCanvasRenderer renderer;
        renderer.setBackground([] {});
        renderer.setRestMs(60000);  // however slow the frames are
        // As they arrive: the page's image, then the sharp tiles
        bool sharp = true;
        PlanRenderer arriving(renderer, [&sharp](const SceneContainer&,
                                                 PdfTileCache::DrawPlan& plan) {
            while (!sharp && !plan.exact.isEmpty()) {
                plan.missing.append(plan.exact.takeLast().first);
            }
        });
        const auto at = [&](int step) {
            s.view->setPanOffset(QPointF(200, 300 + step) / 3.0);
            return framed(canvas, arriving, *s.view);
        };
        bool ok = true;
        const auto check = [&ok](bool pass, const char* what) {
            printf("  %s pdf in pieces: %s\n", pass ? "PASS" : "FAIL", what);
            ok &= pass;
        };
        const auto right = [&](const QImage& frame) {
            GpuCanvasRenderer fresh;
            const bool same = frame == framed(canvas, fresh, *s.view);
            fresh.releaseResources();
            return same;
        };
        (void)at(0);
        const bool whole = right(at(0));
        check(whole && renderer.pendingLayers() == 0 && !renderer.needsFrame(),
              "standing still, all of it is there");
        renderer.releaseResources();
        sharp = false;
        QImage frame = at(1);  // a jump, for all the renderer knows
        renderer.releaseResources();
        // A tile takes three frames, and more of them come into view on the way
        const qint64 pixels = qint64(frame.width()) * frame.height();
        const int enough = 30 + 6 * int(pixels / (PdfTileCache::kTileSize * PdfTileCache::kTileSize));
        const auto pan = [&](int step) {
            int frames = 0;
            bool small = true;
            do {
                frame = at(step + frames++);
                small &= renderer.pdfUploaded() <= most;
            } while (renderer.needsFrame() && frames < enough);
            return small ? frames : 0;
        };
        const int forBase = pan(2);
        const bool based = renderer.pendingLayers() == 0;
        sharp = true;
        const int forTiles = pan(60);
        printf("       %d frames for the page's image, %d for its tiles (at most %d)\n", forBase,
               forTiles, enough);
        check(forBase > 1 && based && forTiles > 1 && forTiles < enough,
              "moving, one piece per frame");
        check(right(frame), "and in the end the same picture");
        renderer.releaseResources();
        return ok;
    }

    // ----- Scenes -----

    /// A page of handwriting with crossing colours (their order shows), dots
    /// and hairlines, on lined paper.
    static Scene inkScene(const char* name, qreal zoom, QSize size = QSize())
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
        if (size.isValid()) {
            TestCanvas::of(s.view)->resize(size);
            (void)TestCanvas::of(s.view)->grab();  // tells it the size
        }
        s.view->setZoomLevel(zoom);
        // Multiples of 40 logical pixels are whole at every scale tested
        s.view->setPanOffset((zoom > 2 ? QPointF(1840, 2280) : QPointF(-40, -40)) / zoom);
        s.exactReference = true;
        return s;
    }

    /// Paper with every kind of item a template can have, under some ink.
    /// @p painted: only text and filled shapes, against the CPU renderer's frame,
    /// because the letters are not those of a larger picture made smaller.
    /// Otherwise all but the text, against the exact frame: QPainter's thin
    /// lines are paler where they are slanted.
    static Scene templateScene(const char* name, qreal zoom, bool edgeless, bool painted = false)
    {
        // Told apart by the size, because templates are kept by size
        constexpr qreal kPaintedWidth = 760;
        PageBackground::testTemplate = [](const QSizeF& size) {
            auto items = PageBackgroundTests::richTemplate(size);
            items.removeIf([&](const PageBackground::Item& item) {
                return size.width() == kPaintedWidth
                    ? !SceneBackground::isPainted(item)
                    : item.kind == PageBackground::Item::Kind::Text;
            });
            return items;
        };
        Scene s{name,
                Document::createNew(QStringLiteral("GpuGoldenTemplate"),
                                    edgeless ? Document::Mode::Edgeless : Document::Mode::Paged),
                nullptr, {QColor(Qt::white), QColor(255, 240, 200)}};
        s.doc->defaultBackgroundType = Page::BackgroundType::Custom;
        s.doc->defaultBackgroundColor = Qt::white;
        Page* page = edgeless ? s.doc->getOrCreateTile(0, 0) : s.doc->page(0);
        page->backgroundType = Page::BackgroundType::Custom;
        page->backgroundColor = Qt::white;
        page->activeLayer()->addStroke(wave({60, 60}, {600, 300}, 8, QColor(20, 30, 70)));
        if (!edgeless) {
            s.doc->addPage();
            for (int p = 0; p < 2; ++p) {  // as in layerScene()
                s.doc->setPageSize(p, QSizeF(painted ? kPaintedWidth : 780, 1060));
            }
        }
        s.view = makeView(s.doc.get());
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(zoom > 2 ? QPointF(200, painted ? 480 : 1200) / zoom
                             : edgeless ? QPointF(-240, -200) : QPointF(-40, -40) / zoom);
        s.exactReference = !painted;
        if (painted) {
            s.reference = contentFrame(*s.view);
        }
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

    static VectorStroke wave(QPointF from, QPointF to, qreal thickness, QColor colour,
                             qreal amplitude = 6.0)
    {
        VectorStroke s;
        s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        s.color = colour;
        s.baseThickness = thickness;
        const int points = 40;
        for (int i = 0; i <= points; ++i) {
            StrokePoint pt;
            pt.pos = from + (to - from) * i / points + QPointF(0, amplitude * std::sin(i * 0.7));
            pt.pressure = 1.0;
            s.points.append(pt);
        }
        s.updateBoundingBox();
        return s;
    }

    /// Two pages with layers of several opacities, one hidden, whose strokes
    /// cross within a layer and between layers, and run past the paper.
    static Scene layerScene(const char* name, qreal zoom, QPointF pan, QSize size = QSize())
    {
        Scene s{name, Document::createNew(QStringLiteral("GpuGoldenLayers")), nullptr,
                {QColor(Qt::white)}};
        s.doc->addPage();
        // With the gap of 20, whole device pixels at every scale tested
        for (int p = 0; p < 2; ++p) {
            s.doc->setPageSize(p, QSizeF(780, 1060));
        }
        const qreal opacities[] = {1.0, 0.5, 1.0, 0.3, 1.0};
        const QColor colours[] = {QColor(20, 30, 70), QColor(200, 20, 20), QColor(0, 110, 60),
                                  QColor(0, 60, 220), QColor(255, 160, 0)};
        for (int p = 0; p < 2; ++p) {
            Page* page = s.doc->page(p);
            page->backgroundType = Page::BackgroundType::None;
            page->backgroundColor = Qt::white;
            const qreal width = page->size.width();
            for (int i = 0; i < 5; ++i) {
                VectorLayer* layer = i < page->layerCount() ? page->layer(i)
                                                            : page->addLayer(QStringLiteral("L"));
                layer->opacity = opacities[(i + p) % 5];
                layer->visible = i != 4 || p == 1;
                for (int k = 0; k < 4; ++k) {
                    const qreal x = 60 + 90 * i + 40 * p;
                    layer->addStroke(wave({x, 40.0 + 130 * k}, {x + 260, 120.0 + 130 * k}, 26,
                                          colours[i]));
                    layer->addStroke(wave({x + 200, 30.0 + 130 * k}, {x + 30, 140.0 + 130 * k}, 14,
                                          colours[(i + 1) % 5]));
                }
                // A highlighter within the layer, and one off the paper
                layer->addStroke(wave({30, 90.0 + 100 * i}, {width - 40, 90.0 + 100 * i}, 24,
                                      QColor(255, 220, 0, 110)));
                layer->addStroke(wave({40, 560.0 + 12 * i}, {-60, 560.0 + 12 * i}, 8, colours[i]));
            }
        }
        s.view = makeView(s.doc.get());
        s.view->setPageLayout(PageLayout::twoColumns());
        if (size.isValid()) {
            TestCanvas::of(s.view)->resize(size);
            (void)TestCanvas::of(s.view)->grab();  // tells it the size
        }
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(pan);
        s.exactReference = true;
        return s;
    }

    /// Markers and pens across the corner of four edgeless tiles, stored as the
    /// tools store them, in pieces that overlap at the edges; or @p whole, which
    /// is what they should look like.
    static Scene tileScene(const char* name, qreal zoom, bool translucentLayer, bool whole = false)
    {
        Scene s{name, Document::createNew(QStringLiteral("GpuGoldenTiles"), Document::Mode::Edgeless),
                nullptr, {QColor(Qt::white)}};
        s.doc->defaultBackgroundType = Page::BackgroundType::None;
        s.doc->defaultBackgroundColor = Qt::white;
        s.doc->addEdgelessLayer(QStringLiteral("Second"));
        const qreal edge = Document::EDGELESS_TILE_SIZE;
        const auto add = [&](const VectorStroke& stroke, int layer) {
            if (whole) {
                s.doc->getOrCreateTile(0, 0)->layer(layer)->addStroke(stroke);
            } else {
                StrokeTiles::addToEdgelessTiles(s.doc.get(), stroke, layer);
            }
        };
        for (int i = 0; i < 8; ++i) {
            const qreal at = edge - 240 + 62 * i;  // number 4 runs along the edge
            add(wave({edge - 200, at}, {edge + 200, at}, 34, QColor(255, 200, 0, 120), 2), 0);
            // Of a width with sharp sides at most scales: opaque pieces are
            // not clipped, and soft sides get darker where two overlap.
            add(wave({at, edge - 150}, {at, edge + 150}, 8, QColor(20, 30, 70)), 1);
        }
        for (Page* tile : tilesOf(*s.doc)) {
            tile->backgroundType = Page::BackgroundType::None;
            tile->backgroundColor = Qt::white;
        }
        if (translucentLayer) {
            s.doc->setEdgelessLayerOpacity(0, 0.6);
            s.doc->setEdgelessLayerOpacity(1, 0.4);
        }
        s.view = makeView(s.doc.get());
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(QPointF(edge, edge) - QPointF(400, 280) / zoom);
        s.exactReference = true;
        if (!whole) {
            const Scene ideal = tileScene(name, zoom, translucentLayer, true);
            s.reference = layeredFrame(*ideal.view, *ideal.doc, false);
        }
        return s;
    }

    /// Written tiles with lined and other paper, zoomed out as far as the GPU canvas
    /// goes: five of them across.
    static Scene overviewScene()
    {
        Scene s{"tiles_overview",
                Document::createNew(QStringLiteral("GpuGoldenOverview"), Document::Mode::Edgeless),
                nullptr, {QColor(Qt::white), QColor(255, 244, 214)}};
        const qreal side = Document::EDGELESS_TILE_SIZE;
        QRandomGenerator rng(11);
        for (int y = 0; y < 6; ++y) {
            for (int x = 0; x < 7; ++x) {
                Page* tile = s.doc->getOrCreateTile(x, y);
                tile->backgroundType = (x + y) % 3 ? Page::BackgroundType::Lines
                                                   : Page::BackgroundType::None;
                tile->backgroundColor = (x + y) % 2 ? QColor(Qt::white) : QColor(255, 244, 214);
                for (int row = 0; row < 7; ++row) {
                    const qreal at = 90 + 130 * row, from = 60 + rng.bounded(80.0);
                    tile->activeLayer()->addStroke(wave({from, at}, {from + 700, at + 20}, 12,
                                                        QColor(20, 30, 70)));
                }
            }
        }
        s.view = makeView(s.doc.get());
        s.view->m_showTileBoundaries = false;
        const qreal zoom = s.view->width() / (5 * side);
        s.view->m_residency.setUsesStrokeCaches(false);  // with the CPU canvas's limit it would be a map
        s.view->m_camera.setZoom(zoom);
        s.view->m_camera.setPan(QPointF(0.4, 0.3) * side);
        return s;
    }

    // ----- Objects -----

    static InsertedObject* put(Page* page, std::unique_ptr<InsertedObject> object, QPointF at,
                               int affinity = -1)
    {
        InsertedObject* raw = object.get();
        if (auto* ocr = dynamic_cast<OcrTextObject*>(raw)) {
            for (auto& word : ocr->wordSegments) {
                word.boundingRect.translate(at - raw->position);
                for (QRectF& r : word.charBoundingBoxes) {
                    r.translate(at - raw->position);
                }
            }
        }
        raw->position = at;
        raw->setLayerAffinity(affinity);
        page->addObject(std::move(object));
        return raw;
    }

    static void plainPaper(Page* page)
    {
        page->backgroundType = Page::BackgroundType::None;
        page->backgroundColor = Qt::white;
    }

    /// The CPU renderer's frame, pages on whole pixels.
    static QImage contentFrame(DocumentViewport& view)
    {
        QImage frame(TestCanvas::of(view).grab().size(), kReferenceFormat);
        frame.setDevicePixelRatio(view.devicePixelRatioF());
        QPainterCanvasRenderer cpu;
        ContentRenderer content(cpu);
        view.renderFrame(content, RenderTarget::forPaintDevice(&frame), view.rect());
        return frame;
    }

    /// Every kind of object, below, between and above two layers of ink. At places
    /// that are whole pixels at every scale tested, where the CPU renderer does
    /// not round an image to one.
    static Scene objectScene(const char* name, qreal zoom, bool edgeless)
    {
        Scene s{name,
                Document::createNew(QStringLiteral("GpuGoldenObjects"),
                                    edgeless ? Document::Mode::Edgeless : Document::Mode::Paged),
                nullptr, {QColor(Qt::white)}};
        s.doc->defaultBackgroundType = Page::BackgroundType::None;
        s.doc->defaultBackgroundColor = Qt::white;
        if (edgeless) {
            s.doc->addEdgelessLayer(QStringLiteral("Second"));
        } else {
            s.doc->setPageSize(0, QSizeF(780, 1060));
            s.doc->page(0)->addLayer(QStringLiteral("Second"));
        }
        // On an edgeless canvas around the corner of four tiles
        const qreal edge = Document::EDGELESS_TILE_SIZE;
        const QPointF corner = edgeless ? QPointF(edge - 360, edge - 300) : QPointF(0, 0);
        int i = 0;
        for (auto& [what, object] : ObjectPictureTests::samples()) {
            if (auto* link = dynamic_cast<LinkObject*>(object.get()); link && zoom < 1.0) {
                // The CPU renderer makes the badge smaller without smoothing
                link->descriptionUserEdited = false;
                link->visible = !link->shouldShowIcon();
            }
            const QPointF at = corner + QPointF(40 + (i % 3) * 240, 20 + (i / 3) * 160);
            const QPoint tile(edgeless ? int(at.x() / edge) : 0, edgeless ? int(at.y() / edge) : 0);
            Page* page = edgeless ? s.doc->getOrCreateTile(tile.x(), tile.y()) : s.doc->page(0);
            put(page, std::move(object), at - QPointF(tile) * edge, i % 3 - 1);
            ++i;
        }
        Page* page = edgeless ? s.doc->getOrCreateTile(0, 0) : s.doc->page(0);
        for (int row = 0; row < (edgeless ? 2 : 6); ++row) {  // that is all of the tile
            const qreal y = 60 + 160 * row;
            page->layer(row % 2)->addStroke(
                wave(corner + QPointF(30, y), corner + QPointF(edgeless ? 330 : 750, y), 5,
                     row % 2 ? QColor(20, 110, 60) : QColor(20, 30, 70)));
        }
        // Over each other, added in another order than they are drawn in
        for (const int z : {3, 1, 2}) {
            auto image = std::make_unique<ImageObject>();
            QImage flat(20, 20, QImage::Format_RGB32);
            flat.fill(QColor::fromHsv(z * 90, 200, 220));
            image->setPixmap(QPixmap::fromImage(flat));
            image->size = QSizeF(60, 40);
            image->zOrder = z;
            put(page, std::move(image), corner + QPointF(540 + 20 * z, 780 + 15 * z), 1);
        }
        if (edgeless) {
            for (Page* tile : tilesOf(*s.doc)) {
                plainPaper(tile);
            }
        } else {
            plainPaper(page);
        }
        if (edgeless) {
            for (const Document::TileCoord& tile : s.doc->allLoadedTileCoords()) {
                s.doc->noteObjectsChanged(tile);
            }
        }
        s.view = makeView(s.doc.get());
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(edgeless ? corner + QPointF(-40, -40) + QPointF(0, 40)
                             : zoom > 2 ? QPointF(200, 1000) / zoom : QPointF(-40, -40) / zoom);
        s.reference = contentFrame(*s.view);
        return s;
    }

    /// The same kinds, turned.
    static Scene turnedScene(const char* name, qreal zoom)
    {
        Scene s{name, Document::createNew(QStringLiteral("GpuGoldenTurned")), nullptr,
                {QColor(Qt::white)}};
        s.doc->setPageSize(0, QSizeF(780, 1060));
        Page* page = s.doc->page(0);
        plainPaper(page);
        // Upside down, text is only comparable by eye: its glyphs are rounded to
        // whole pixels from the other side
        const qreal angles[] = {180, -40, 45, 90, -25, 10};
        int i = 0;
        for (auto& [what, object] : ObjectPictureTests::samples()) {
            if (i < 6) {
                InsertedObject* o =
                    put(page, std::move(object), QPointF(60 + (i % 3) * 240, 80 + (i / 3) * 220));
                o->rotation = angles[i++];
            }
        }
        s.view = makeView(s.doc.get());
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(zoom > 2 ? QPointF(80, 160) / zoom : QPointF(-40, -40));
        s.reference = contentFrame(*s.view);
        return s;
    }

    /// An image and a text too large for one texture when seen from close up.
    static Scene largeScene(const char* name, qreal zoom)
    {
        Scene s{name, Document::createNew(QStringLiteral("GpuGoldenLarge")), nullptr,
                {QColor(Qt::white)}};
        s.doc->setPageSize(0, QSizeF(1400, 1060));
        Page* page = s.doc->page(0);
        plainPaper(page);
        auto image = std::make_unique<ImageObject>();
        image->setPixmap(QPixmap::fromImage(
            ObjectPictureTests::picture(QSize(3601, 2700), true)));
        image->size = QSizeF(600, 450);
        put(page, std::move(image), QPointF(40, 20));
        auto text = std::make_unique<TextBoxObject>();
        for (int i = 0; i < 24; ++i) {
            text->text += QStringLiteral("%1. A line of a long text that fills the page, *word* by "
                                         "word, and goes on until the box ends.\n").arg(i);
        }
        text->fontSize = 15;
        text->textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
        text->reflowToWidth(700);
        put(page, std::move(text), QPointF(660, 20));
        s.view = makeView(s.doc.get());
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(zoom > 2 ? QPointF(2280, 400) / zoom : QPointF(-40, -40) / zoom);
        s.reference = contentFrame(*s.view);
        return s;
    }

    static QVector<Page*> tilesOf(Document& doc)
    {
        QVector<Page*> tiles;
        for (const Document::TileCoord& coord : doc.allLoadedTileCoords()) {
            tiles.append(doc.getTile(coord.first, coord.second));
        }
        return tiles;
    }

    static QImage gpuFrame(OffscreenCanvas& canvas, CanvasRenderer& renderer, DocumentViewport& view)
    {
        const qreal dpr = view.devicePixelRatioF();
        return canvas.render((QSizeF(view.size()) * dpr).toSize(), dpr,
                             [&](const RenderTarget& target) {
                                 view.renderFrame(renderer, target, view.rect());
                             });
    }

    // ----- Overlays -----

    /// Ink of every kind, on a page or around the corner of four tiles, with the
    /// strokes selected that the lasso would have taken. @p tile: which one is
    /// the first, on an edgeless canvas.
    static Scene selectionScene(const char* name, qreal zoom, bool edgeless, int tile = 0)
    {
        const qreal side = Document::EDGELESS_TILE_SIZE;
        Scene s{name,
                Document::createNew(QStringLiteral("GpuGoldenSelection"),
                                    edgeless ? Document::Mode::Edgeless : Document::Mode::Paged),
                nullptr, {QColor(Qt::white)}};
        s.doc->defaultBackgroundType = Page::BackgroundType::None;
        s.doc->defaultBackgroundColor = Qt::white;
        const QPointF corner = edgeless ? QPointF((tile + 1) * side - 300, (tile + 1) * side - 250)
                                        : QPointF();
        QVector<VectorStroke> strokes{
            wave(QPointF(90, 60), QPointF(420, 90), 3.0, QColor(20, 30, 70)),
            wave(QPointF(90, 140), QPointF(420, 150), 26.0, QColor(255, 200, 0, 128)),
            wave(QPointF(120, 210), QPointF(380, 260), 1.2, QColor(190, 30, 30), 14.0),
            wave(QPointF(60, 330), QPointF(500, 320), 5.0, QColor(0, 110, 60)),
            wave(QPointF(470, 60), QPointF(520, 400), 2.2, QColor(20, 30, 70))};
        for (VectorStroke& stroke : strokes) {
            for (StrokePoint& p : stroke.points) {
                p.pos += corner;
            }
            stroke.updateBoundingBox();
            if (edgeless) {
                // Selected, a translucent one is blended twice where it crosses
                // an edge: it is in both tiles
                stroke.color.setAlpha(255);
                StrokeTiles::addToEdgelessTiles(s.doc.get(), stroke, 0);
            } else {
                plainPaper(s.doc->page(0));
                s.doc->page(0)->activeLayer()->addStroke(stroke);
            }
        }
        s.view = makeView(s.doc.get());
        s.view->setZoomLevel(zoom);
        s.view->setPanOffset(corner - QPointF(13.3, 11.7) / zoom);
        return s;
    }

    /// The first three strokes, as finalizeLassoSelection() leaves them.
    static LassoController::LassoSelection& select(const Scene& s)
    {
        LassoController& lasso = *s.view->m_lassoTool;
        lasso.clearSelection();
        LassoController::LassoSelection& selection = lasso.m_lassoSelection;
        selection.sourcePageIndex = 0;
        if (s.doc->isEdgeless()) {
            const qreal side = Document::EDGELESS_TILE_SIZE;
            for (const Document::TileCoord& at : s.doc->allLoadedTileCoords()) {
                const VectorLayer* layer = s.doc->getTile(at.first, at.second)->layer(0);
                for (VectorStroke stroke : layer->strokes()) {
                    if (stroke.baseThickness == 5.0 || stroke.baseThickness == 2.2) {
                        continue;  // the last two of selectionScene()
                    }
                    for (StrokePoint& p : stroke.points) {
                        p.pos += QPointF(at.first, at.second) * side;
                    }
                    stroke.updateBoundingBox();
                    selection.selectedStrokes.append(stroke);
                }
            }
        } else {
            selection.selectedStrokes = s.doc->page(0)->layer(0)->strokes().mid(0, 3);
        }
        for (const VectorStroke& stroke : std::as_const(selection.selectedStrokes)) {
            selection.boundingBox |= stroke.boundingBox;
        }
        selection.transformOrigin = selection.boundingBox.center();
        return selection;
    }

    struct Turn {
        const char* name;
        qreal rotation, scaleX, scaleY;
        QPointF offset;
        int meshed;  ///< Strokes that are meshed for it, of three
    };

    /// Selected strokes: where they were, then moved and turned against the CPU
    /// renderer's, and how little is meshed for that.
    static bool selectionTest(OffscreenCanvas& canvas)
    {
        bool ok = true;
        const auto check = [&ok](bool pass, const QString& what) {
            printf("  %s selection: %s\n", pass ? "PASS" : "FAIL", qPrintable(what));
            ok &= pass;
        };
        const auto onlyStrokes = [](OverlayList& items) {
            items.removeIf([](const OverlayItem& item) {
                return item.kind != OverlayItem::Kind::Strokes;
            });
        };
        const Turn turns[] = {{"at rest", 0, 1, 1, {}, 3},
                              {"moved", 0, 1, 1, {31.4, 50.2}, 0},
                              {"turned", 37, 1, 1, {60, 70}, 0},
                              {"larger", -20, 1.3, 1.3, {60, 70}, 0},
                              {"smaller", 100, 0.4, 0.4, {60, 70}, 0},
                              {"upside down", 0, -1, -1, {60, 70}, 0},
                              {"stretched", 15, 1.5, 0.6, {60, 70}, 3},
                              {"stretched, moved", 15, 1.5, 0.6, {90, 40}, 0},
                              {"mirrored", 0, -1, 1, {60, 70}, 3}};

        for (const auto& [name, zoom, edgeless, tile] :
             {std::tuple{"select_page", 1.0, false, 0}, std::tuple{"select_page_160", 1.6, false, 0},
              std::tuple{"select_page_50", 0.5, false, 0}, std::tuple{"select_tiles", 1.0, true, 0},
              std::tuple{"select_far_out", 6.0, true, 977}}) {
            const Scene s = selectionScene(name, zoom, edgeless, tile);
            const QVector<QColor> flat{QColor(Qt::white), s.view->m_backgroundColor};
            GpuCanvasRenderer renderer;
            ContentRenderer strokes(renderer);
            strokes.changeOverlays = onlyStrokes;
            const QImage before = gpuFrame(canvas, strokes, *s.view);
            LassoController::LassoSelection& selection = select(s);
            // On top of the others now, but nothing is where they cross
            const QImage taken = gpuFrame(canvas, strokes, *s.view);
            check(near(before, taken, 3),
                  QStringLiteral("%1: nothing moves when it is taken").arg(QLatin1String(name)));
            keepFrames(before, taken, GpuGolden::compare(before, taken, flat),
                       qPrintable(QLatin1String(name) + QStringLiteral("_taken")));
            // The CPU does not put pages on whole pixels
            const auto whole = [&](qreal v) { return std::round(v * zoom / 40) * 40 / zoom; };
            const QPointF pan = s.view->m_camera.pan();
            s.view->setPanOffset(QPointF(whole(pan.x()), whole(pan.y())));
            // Boxes and handles are in other tests, and the CPU's translucent
            // strokes are not where the opaque ones are (see exactFrame)
            for (VectorStroke& stroke : selection.selectedStrokes) {
                stroke.color.setAlpha(255);
            }
            int right = 0;
            QString wrong;
            // All of them once; the other scenes are for the zoom and the place
            const bool all = zoom == 1.0 && !edgeless;
            int asked = 0;
            for (const Turn& t : turns) {
                if (!all && t.rotation != 37 && t.meshed == 0) {
                    continue;
                }
                ++asked;
                if (zoom > 2.0) {  // or it is out of view: it turns around its middle
                    const QPointF corner = selection.transformOrigin + t.offset
                        - QPointF(s.view->width(), s.view->height()) / 2.0 / zoom;
                    s.view->setPanOffset(QPointF(whole(corner.x()), whole(corner.y())));
                    gpuFrame(canvas, strokes, *s.view);  // what else is there isn't counted
                }
                selection.rotation = t.rotation;
                selection.scaleX = t.scaleX;
                selection.scaleY = t.scaleY;
                selection.offset = t.offset;
                const qint64 meshed = renderer.strokesMeshedInFrames();
                const QImage frame = gpuFrame(canvas, strokes, *s.view);
                const qint64 made = renderer.strokesMeshedInFrames() - meshed;
                const qint64 again = (gpuFrame(canvas, strokes, *s.view),
                                      renderer.strokesMeshedInFrames() - meshed - made);
                const QImage reference = overlayFrame(*s.view, onlyStrokes);
                const GpuGoldenResult r = GpuGolden::compare(reference, frame, flat);
                keepFrames(reference, frame, r,
                           qPrintable(QStringLiteral("%1_%2").arg(QLatin1String(name),
                                                                  QLatin1String(t.name))));
                // Taken from tiles, a stroke that crosses their edges is several
                const int most = int(selection.selectedStrokes.size()) * (t.meshed > 0 ? 1 : 0);
                if (r.ok() && made <= most && again == 0 && !GpuFrameRecord::isBlank(reference)) {
                    ++right;
                } else {
                    wrong += QStringLiteral(" [%1: %2, %3 meshed, then %4]")
                                 .arg(QLatin1String(t.name), r.summary()).arg(made).arg(again);
                }
            }
            check(right == asked,
                  QStringLiteral("%1: moved, turned, scaled%2").arg(QLatin1String(name), wrong));
            // Each step of this is meshed anew. What it replaces must not count on,
            // or the budget has no room left for the pages nearby.
            for (int step = 0; step < 40; ++step) {
                selection.scaleX = 1.5 + 0.01 * step;
                selection.scaleY = 0.6;
                gpuFrame(canvas, strokes, *s.view);
            }
            GpuCanvasRenderer fresh;
            ContentRenderer freshStrokes(fresh);
            freshStrokes.changeOverlays = onlyStrokes;
            gpuFrame(canvas, freshStrokes, *s.view);
            check(renderer.inkBytes() <= 3 * fresh.inkBytes(),
                  QStringLiteral("%1: %2 KB of ink after stretching, %3 KB made at once")
                      .arg(QLatin1String(name)).arg(renderer.inkBytes() / 1024)
                      .arg(fresh.inkBytes() / 1024));
            fresh.releaseResources();
            renderer.releaseResources();
        }

        // Putting it down leaves it as it was shown
        for (const Turn& t : turns) {
            const Scene s = selectionScene("select_put_down", 1.25, false);
            LassoController::LassoSelection& selection = select(s);
            selection.rotation = t.rotation;
            selection.scaleX = t.scaleX;
            selection.scaleY = t.scaleY;
            selection.offset = t.offset;
            GpuCanvasRenderer renderer;
            ContentRenderer strokes(renderer);
            strokes.changeOverlays = onlyStrokes;
            const QImage shown = gpuFrame(canvas, strokes, *s.view);
            s.view->m_lassoTool->applySelectionTransform();
            s.view->m_lassoTool->clearSelection();
            const QImage after = gpuFrame(canvas, renderer, *s.view);
            const GpuGoldenResult r = GpuGolden::compare(shown, after, {QColor(Qt::white)});
            if (!r.ok()) {
                keepFrames(shown, after, r, "select_put_down");
                check(false, QStringLiteral("put down %1: %2").arg(QLatin1String(t.name), r.summary()));
            }
            renderer.releaseResources();
        }

        // What is on screen stays, also when there is no memory for anything
        // else, and one that is recoloured or dropped shows at once
        const Scene s = selectionScene("select_life", 1.0, false);
        LassoController::LassoSelection& selection = select(s);
        GpuCanvasRenderer renderer;
        renderer.setBackground([] {});
        renderer.setInkBudget(1);
        gpuFrame(canvas, renderer, *s.view);
        const QImage first = gpuFrame(canvas, renderer, *s.view);
        const qint64 meshed = renderer.strokesMeshedInFrames();
        bool same = true;
        for (int i = 0; i < 5; ++i) {
            same &= gpuFrame(canvas, renderer, *s.view) == first;
        }
        check(same && renderer.strokesMeshedInFrames() == meshed, "stays without a budget");
        selection.selectedStrokes[0].color = Qt::red;
        const QImage red = gpuFrame(canvas, renderer, *s.view);
        check(red != first, "a new colour shows in the next frame");
        const qint64 bytes = renderer.inkBytes();
        s.view->m_lassoTool->clearSelection();
        gpuFrame(canvas, renderer, *s.view);
        gpuFrame(canvas, renderer, *s.view);
        check(renderer.inkBytes() < bytes, "dropped, it leaves the GPU");

        // Zoomed in, it gets a finer mesh, and is never gone meanwhile
        renderer.releaseResources();
        renderer.setInkBudget(64ll << 20);
        GpuCanvasRenderer still;
        select(s);
        s.view->setZoomLevel(0.5);
        gpuFrame(canvas, renderer, *s.view);
        const qint64 coarse = renderer.inkBytes();
        s.view->setZoomLevel(1.25);
        const auto ink = [&](CanvasRenderer& r) {
            ContentRenderer strokes(r);
            strokes.changeOverlays = onlyStrokes;
            return gpuFrame(canvas, strokes, *s.view);
        };
        const QImage fine = ink(still);
        bool there = true;
        for (int i = 0; i < 100 && (i < 2 || renderer.isMeshing() || renderer.needsFrame()); ++i) {
            there &= GpuGolden::compare(fine, ink(renderer), {QColor(Qt::white)}).missing == 0;
            QThread::msleep(5);
        }
        check(there, "shown while it is made finer after zooming in");
        check(near(fine, ink(renderer), 1) && renderer.inkBytes() > coarse,
              "then it is as if made for that zoom");
        still.releaseResources();
        renderer.releaseResources();
        return ok;
    }

    /// For GPUs without half floats ink is uploaded in another format, which must
    /// not show: page ink, each way of blending, templates, a selection, an edit.
    static bool floatInkTest(OffscreenCanvas& canvas)
    {
        bool ok = true;
        GpuCanvasRenderer halves, floats;
        floats.setFloatInk();
        const auto same = [&](const Scene& s, const char* what) {
            const QImage frame = gpuFrame(canvas, floats, *s.view);
            const bool pass = frame == gpuFrame(canvas, halves, *s.view);
            printf("  %s ink without half floats: %s\n", pass ? "PASS" : "FAIL", what);
            ok &= pass;
            return frame;
        };
        const Scene ink = inkScene("float_ink", 1.25);
        const QImage before = same(ink, "a page");
        ink.doc->page(0)->activeLayer()->addStroke(
            wave(QPointF(60, 80), QPointF(500, 300), 12.0, QColor(200, 0, 0)));
        const bool shows = same(ink, "with another stroke") != before;
        const bool larger = floats.inkBytes() > 0
            && floats.inkBytes() * qint64(sizeof(InkVertex))
                == halves.inkBytes() * qint64(sizeof(FloatInkVertex));
        printf("  %s ink without half floats: is another format, and an edit shows\n",
               shows && larger ? "PASS" : "FAIL");
        ok &= shows && larger;
        same(markerScene("float_marker", 1.0, false), "translucent strokes");
        same(layerScene("float_layers", 1.0, QPointF(-40, -40)), "translucent layers");
        same(templateScene("float_template", 1.0, false), "a template");
        const Scene selected = selectionScene("float_selection", 1.25, false);
        LassoController::LassoSelection& selection = select(selected);
        selection.rotation = 37;
        selection.offset = QPointF(60, 70);
        same(selected, "a turned selection");
        halves.releaseResources();
        floats.releaseResources();
        return ok;
    }

    /// Every kind of item, in every way the shapes know and some they don't.
    static OverlayList everyItem()
    {
        OverlayList items;
        const QColor blue(0, 120, 215);
        const auto pen = [](const QColor& c, qreal width, Qt::PenStyle style = Qt::SolidLine,
                            Qt::PenCapStyle cap = Qt::SquareCap) { return QPen(c, width, style, cap); };
        // Lines with each cap
        int y = 20;
        for (const Qt::PenCapStyle cap : {Qt::FlatCap, Qt::SquareCap, Qt::RoundCap}) {
            items << Overlay::line(QLineF(30, y, 200, y + 30), pen(Qt::black, 9, Qt::SolidLine, cap));
            y += 40;
        }
        items << Overlay::line(QLineF(30, y, 200, y), pen(blue, 3, Qt::DashLine));
        items << Overlay::line(QLineF(30, y + 20, 200, y + 60), pen(blue, 5, Qt::DashLine, Qt::FlatCap));
        items << Overlay::line(QLineF(30, y + 40, 200, y + 80), pen(blue, 4, Qt::DashDotLine));
        // Boxes: upright, turned, translucent, dashed, all at once
        items << Overlay::rect(QRectF(230, 20, 90, 60), pen(Qt::black, 1), QColor(255, 255, 255));
        items << Overlay::rect(QRectF(230, 100, 90, 60), Qt::NoPen, QColor(0, 120, 215, 100));
        items << Overlay::rect(QRectF(340, 20, 90, 60), pen(blue, 1, Qt::DashLine), Qt::NoBrush);
        OverlayItem turned = Overlay::rect(QRectF(-45, -30, 90, 60), pen(Qt::black, 3),
                                           QColor(255, 180, 0, 120));
        turned.transform.translate(390, 140);
        turned.transform.rotate(25);
        items << turned;
        OverlayItem faint = Overlay::rect(QRectF(230, 180, 90, 60), Qt::NoPen, QColor(Qt::black));
        faint.opacity = 0.3;
        items << faint;
        items << Overlay::polygon(QPolygonF({{470, 30}, {560, 60}, {540, 120}, {450, 90}}),
                                  pen(blue, 2), QColor(0, 120, 215, 30));
        items << Overlay::polygon(QPolygonF({{470, 150}, {560, 160}, {500, 230}}), pen(Qt::red, 2),
                                  QColor(255, 0, 0, 60));
        // Round ones
        items << Overlay::ellipse(QPointF(270, 300), 5, 5, pen(Qt::black, 1), Qt::white);
        items << Overlay::ellipse(QPointF(330, 300), 40, 40, pen(Qt::gray, 1, Qt::DashLine),
                                  Qt::NoBrush);
        items << Overlay::ellipse(QPointF(420, 300), 40, 20, pen(blue, 2), QColor(0, 90, 200, 90));
        OverlayItem message;
        message.kind = OverlayItem::Kind::RoundedRect;
        message.rect = QRectF(480, 270, 160, 40);
        message.radiusX = message.radiusY = 5;
        message.pen = pen(QColor(180, 40, 40), 1);
        message.brush = QColor(120, 20, 20, 220);
        items << message;
        OverlayItem text;
        text.kind = OverlayItem::Kind::Text;
        text.rect = message.rect;
        text.textFlags = Qt::AlignCenter;
        text.text = QStringLiteral("Too small");
        text.pen = QPen(Qt::white);
        text.font.setPixelSize(16);
        items << text;
        // Paths, smooth and with corners, and lines of hardly any length
        static const QPolygonF path = [] {
            QPolygonF p;
            for (int i = 0; i < 400; ++i) {
                const qreal a = i * 0.0157;
                p << QPointF(140 + (90 + 25 * std::cos(5 * a)) * std::cos(a),
                             420 + (90 + 25 * std::cos(5 * a)) * std::sin(a));
            }
            return p;
        }();
        items << Overlay::path(&path, QTransform(), LassoPathCache::pen());
        static const QPolygonF zigzag{{300, 370}, {380, 400}, {310, 420}, {390, 520}, {390, 400}};
        items << Overlay::path(&zigzag, QTransform(), pen(Qt::black, 2));
        for (const qreal length : {0.0, 1.0}) {
            items << Overlay::line(QLineF(450, 400 + 40 * length, 450 + length, 400 + 40 * length),
                                   pen(Qt::black, 12, Qt::SolidLine, Qt::RoundCap));
        }
        return items;
    }

    static bool overlayTest(OffscreenCanvas& canvas)
    {
        bool ok = true;
        const auto check = [&ok](bool pass, const char* what, const QString& more = QString()) {
            printf("  %s overlays: %s%s\n", pass ? "PASS" : "FAIL", what, qPrintable(more));
            ok &= pass;
        };
        const Scene s = paperScene("overlays", 1.0, QPointF(-20, -20));
        plainPaper(s.doc->page(0));
        const QVector<QColor> flat{QColor(Qt::white)};
        GpuCanvasRenderer renderer;
        using Change = std::function<void(OverlayList&)>;
        const auto gpu = [&](const Change& change) {
            ContentRenderer content(renderer);
            content.changeOverlays = change;
            return gpuFrame(canvas, content, *s.view);
        };
        const Change every = [](OverlayList& items) { items = everyItem(); };
        const QImage reference = overlayFrame(*s.view, every);
        const QImage frame = gpu(every);
        const GpuGoldenResult r = GpuGolden::compare(reference, frame, flat);
        keepFrames(reference, frame, r, "overlays_every");
        check(r.ok(), "every kind", QStringLiteral(": ") + r.summary());

        struct Broken {
            const char* name;
            Change change;
        };
        const auto each = [&](const std::function<void(OverlayItem&)>& change) -> Change {
            return [change](OverlayList& items) {
                items = everyItem();
                std::for_each(items.begin(), items.end(), change);
            };
        };
        for (const Broken& b :
             {Broken{"none", [](OverlayList& items) { items.clear(); }},
              Broken{"no dashes", each([](OverlayItem& i) {
                         if (i.pen.style() == Qt::DashLine) i.pen.setStyle(Qt::SolidLine);
                     })},
              Broken{"dashes elsewhere", each([](OverlayItem& i) {
                         if (i.pen.style() == Qt::DashLine) i.pen.setDashOffset(3);
                     })},
              Broken{"no text", each([](OverlayItem& i) { i.text.clear(); })},
              Broken{"other caps", each([](OverlayItem& i) { i.pen.setCapStyle(Qt::FlatCap); })}}) {
            const bool caught = !GpuGolden::compare(reference, gpu(b.change), flat).ok();
            check(caught, "broken: ", QLatin1String(b.name));
        }

        // Text is drawn once, wherever it goes
        const qint64 images = renderer.imageBytes();
        for (int i = 0; i < 10; ++i) {
            gpu(each([i](OverlayItem& item) { item.rect.translate(i * 1.3, i * 0.7); }));
        }
        check(renderer.imageBytes() == images, "text that moves is not drawn again");
        renderer.releaseResources();
        return ok;
    }

    // ----- The stroke being drawn -----

    /// A pen that writes loops, which cross themselves and each other, harder and
    /// softer.
    static StrokePoint loopPoint(int i, const QPointF& start)
    {
        StrokePoint p;
        p.pos = start + QPointF(0.35 * i + 34 * std::sin(i * 0.11), 60 * std::cos(i * 0.11));
        p.pressure = 0.55 + 0.45 * std::sin(i * 0.05);
        return p;
    }

    /// However a stroke grows, its mesh is that of the finished stroke, and an
    /// update makes only the end of it.
    static bool liveMeshTest()
    {
        bool ok = true;
        const auto check = [&ok](bool pass, const char* what) {
            printf("  %s live mesh: %s\n", pass ? "PASS" : "FAIL", what);
            ok &= pass;
        };
        const auto closeTo = [](const InkVertex& a, const InkVertex& b) {
            // Not to the bit: the compiler may add up differently in longer loops
            for (int k = 0; k < 4; ++k) {
                if (a.color[k] != b.color[k]
                    || std::abs(float(a.shape[k]) - float(b.shape[k])) > 0.01f) {
                    return false;
                }
            }
            return std::hypot(a.centre[0] - b.centre[0], a.centre[1] - b.centre[1]) < 0.001f;
        };
        QRandomGenerator rng(7);
        bool whole = true, keeps = true;
        qsizetype longest = 0;
        for (int round = 0; round < 12; ++round) {
            const bool shaky = round >= 8;  // with sharp turns and jumps in pressure
            LiveInkMesh live;
            VectorStroke stroke;
            stroke.id = QString::number(round);
            stroke.color = QColor(20, 30, 70, round % 2 ? 128 : 255);
            stroke.baseThickness = 3.0;
            const QPointF base(1024.0 * round, 0);
            const qreal tolerance = round % 3 ? 0.07 : 0.2;
            // A few points per frame, as from a pen; now and then a frame is late
            for (int count = 0; count < 1500;) {
                count += rng.bounded(40) == 0 ? 150 : 1 + rng.bounded(6);
                while (stroke.points.size() < count) {
                    stroke.points.append(loopPoint(int(stroke.points.size()), base));
                    if (shaky) {
                        StrokePoint& p = stroke.points.last();
                        p.pos += QPointF(rng.bounded(9.0), rng.bounded(9.0));
                        p.pressure = rng.bounded(5) == 0 ? rng.bounded(1.0) : p.pressure;
                    }
                }
                const QVector<InkVertex> before = live.settled();
                live.update(stroke, base, tolerance);
                keeps &= live.starts() == 1 && live.settled().size() >= before.size()
                    && std::memcmp(live.settled().constData(), before.constData(),
                                   size_t(before.size()) * sizeof(InkVertex)) == 0;
                longest = std::max(longest, live.tail().size());
                if (rng.bounded(4) == 0) {  // the pen rests, and presses harder
                    stroke.points.last().pressure = std::min(1.0, stroke.points.last().pressure + 0.2);
                    live.update(stroke, base, tolerance);
                }

                VectorStroke finished = stroke;
                for (StrokePoint& p : finished.points) {
                    p.pos -= base;
                }
                finished.updateBoundingBox();
                InkMesh mesh;
                mesh.append({finished}, 0, 1, tolerance);
                // Both parts have the pair where they meet
                QVector<InkVertex> joined = live.settled();
                joined += live.tail().mid(joined.isEmpty() ? 0 : 2);
                whole &= joined.size() == mesh.vertices.size()
                    && std::equal(joined.cbegin(), joined.cend(), mesh.vertices.cbegin(), closeTo);
            }
        }
        check(whole, "as that of the finished stroke, at any length");
        check(keeps, "the settled part only gets longer");
        printf("       longest tail: %d vertices\n", int(longest));
        check(longest < 8 * (2 * LiveInkMesh::kTailPoints), "the tail stays short");
        return ok;
    }

    /// The same in frames: against what the CPU shows, and against the frame after
    /// the pen is lifted.
    static bool liveStrokeTest(OffscreenCanvas& canvas)
    {
        bool ok = true;
        const auto check = [&ok](bool pass, const QString& what) {
            printf("  %s live stroke: %s\n", pass ? "PASS" : "FAIL", qPrintable(what));
            fflush(stdout);  // the app's own messages come in between
            ok &= pass;
        };
        struct Case {
            const char* name;
            ToolType tool;
            qreal zoom;
            bool edgeless;
            int tile;
        };
        for (const Case& c : {Case{"live_pen", ToolType::Pen, 1.0, false, 0},
                              Case{"live_pen_250", ToolType::Pen, 2.5, false, 0},
                              Case{"live_marker", ToolType::Marker, 1.0, false, 0},
                              Case{"live_tiles", ToolType::Pen, 1.0, true, 0},
                              Case{"live_far_out", ToolType::Pen, 4.0, true, 977}}) {
            const qreal side = Document::EDGELESS_TILE_SIZE;
            Scene s{c.name,
                    Document::createNew(QStringLiteral("GpuGoldenLive"),
                                        c.edgeless ? Document::Mode::Edgeless
                                                   : Document::Mode::Paged),
                    nullptr, {QColor(Qt::white)}};
            s.doc->defaultBackgroundType = Page::BackgroundType::None;
            s.doc->defaultBackgroundColor = Qt::white;
            if (!c.edgeless) {
                plainPaper(s.doc->page(0));
            }
            s.view = makeView(s.doc.get());
            DocumentViewport& view = *s.view;
            // On tiles, across the edge between two
            const QPointF corner = c.edgeless
                ? QPointF((c.tile + 1) * side - 120, c.tile * side + 40) : QPointF();
            // Far out at four pixels per unit on any screen: beyond that, ink is not
            // meshed any finer (InkRibbon::kMinTolerance), and it shows a little
            const qreal dpr = view.devicePixelRatioF();
            const qreal zoom = c.tile ? c.zoom / dpr : c.zoom;
            view.setZoomLevel(zoom);
            view.setPanOffset(corner);
            view.setCurrentTool(c.tool);
            const qreal unit = 1.0 / zoom;  // looks the same at each zoom
            view.m_penTool->setPenThickness(std::max(0.5, 5.0 * unit));
            view.m_penTool->setMarkerThickness(24.0);
            const auto pen = [&](PointerEvent::Type type, int i) {
                const StrokePoint p = loopPoint(i, QPointF(60, 120));
                PointerEvent pe;
                pe.type = type;
                pe.source = PointerEvent::Stylus;
                pe.viewportPos = p.pos;
                pe.button = Qt::LeftButton;
                pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
                pe.pressure = p.pressure;
                pe.pageHit = view.viewportToPage(pe.viewportPos);
                view.handlePointerEvent(pe);
            };
            GpuCanvasRenderer renderer, blank, floats;
            floats.setFloatInk();
            bool sameInFloats = true;
            pen(PointerEvent::Press, 0);
            const QImage dot = gpuFrame(canvas, renderer, view);
            bool right = true;
            QString wrong;
            qint64 most = 0, all = 0;
            QImage frame;
            // Where the line is thick: the CPU ends it in a dot of at least one unit
            const QVector<int> lengths{280, 660, 910};
            const int kPoints = lengths.last();
            for (int i = 1; i <= kPoints; ++i) {
                pen(PointerEvent::Move, i);
                if (i % 5 || (i % 15 && !lengths.contains(i))) {
                    continue;
                }
                frame = gpuFrame(canvas, renderer, view);
                most = std::max(most, renderer.liveUploaded());
                all += renderer.liveUploaded();
                sameInFloats &= gpuFrame(canvas, floats, view) == frame;
                if (lengths.contains(i)) {
                    const QImage cpu = TestCanvas::of(view).grab().toImage();  // from its cached picture
                    const GpuGoldenResult r =
                        GpuGolden::compare(cpu, frame, {QColor(Qt::white), view.m_backgroundColor});
                    keepFrames(cpu, frame, r, qPrintable(QStringLiteral("%1_%2")
                                                             .arg(QLatin1String(c.name)).arg(i)));
                    right &= r.ok();
                    wrong += r.ok() ? QString() : QStringLiteral(" [%1: %2]").arg(i).arg(r.summary());
                    ContentRenderer without(blank, false);
                    right &= !GpuGolden::compare(cpu, gpuFrame(canvas, without, view),
                                                 {QColor(Qt::white)}).ok();
                }
            }
            const QString name = QLatin1String(c.name);
            check(right, QStringLiteral("%1: as on the CPU, at three lengths%2").arg(name, wrong));
            check(dot != gpuFrame(canvas, renderer, view)
                      && dot != QImage(), QStringLiteral("%1: a dot at first").arg(name));
            check(sameInFloats, QStringLiteral("%1: the same without half floats").arg(name));
            // The end of the stroke, and now and then what has settled since
            const int points = int(view.m_penTool->m_currentStroke.points.size());
            check(most <= 16'000,
                  QStringLiteral("%1: a frame uploads %2 KB at most, %3 in all for %4 points")
                      .arg(name).arg(most / 1024.0, 0, 'f', 1).arg(all / 1024).arg(points));

            // From the beginning, it is the same picture
            GpuCanvasRenderer fresh;
            check(near(frame, gpuFrame(canvas, fresh, view), 1),
                  QStringLiteral("%1: as if drawn in one go").arg(name));
            // Looked at closer or from elsewhere, too
            for (const qreal factor : {2.0, 0.5}) {
                if (factor > 1
                    && InkRibbon::kPixelTolerance * std::min(dpr, 2.0) / (zoom * factor * dpr)
                        < InkRibbon::kMinTolerance) {
                    continue;  // no finer mesh for that: nothing to see
                }
                view.m_camera.setZoom(zoom * factor);
                view.m_camera.setPan(corner + QPointF(20, 10) * unit);
                fresh.releaseResources();
                const QImage shown = gpuFrame(canvas, renderer, view);
                const QImage anew = gpuFrame(canvas, fresh, view);
                // Zoomed out, it keeps the finer mesh
                check(factor > 1 ? near(shown, anew, 1)
                                 : GpuGolden::compare(anew, shown, {QColor(Qt::white)}).ok(),
                      QStringLiteral("%1: at %2 times the zoom").arg(name).arg(factor));
            }
            view.m_camera.setZoom(zoom);
            view.m_camera.setPan(corner);
            const QImage last = gpuFrame(canvas, fresh, view);

            pen(PointerEvent::Release, kPoints);
            const QImage after = gpuFrame(canvas, fresh, view);
            const GpuGoldenResult r = GpuGolden::compare(last, after, {QColor(Qt::white)});
            keepFrames(last, after, r, qPrintable(name + QStringLiteral("_lifted")));
            // Tiles have a part each, and each part's curve ends at the edge
            check(c.edgeless ? r.ok() : near(last, after, 1),
                  QStringLiteral("%1: nothing changes when the pen is lifted").arg(name));
            check(fresh.liveUploaded() == 0, QStringLiteral("%1: and it is let go").arg(name));

            // The next one has nothing of it
            pen(PointerEvent::Press, 400);
            for (int i = 401; i < 480; ++i) {
                pen(PointerEvent::Move, i);
            }
            GpuCanvasRenderer other;
            check(near(gpuFrame(canvas, renderer, view), gpuFrame(canvas, other, view), 1),
                  QStringLiteral("%1: the next stroke").arg(name));
            pen(PointerEvent::Release, 480);
            blank.releaseResources();
            floats.releaseResources();
            other.releaseResources();
            fresh.releaseResources();
            renderer.releaseResources();
        }
        return ok;
    }

    /// The CPU renderer's frame with its overlays drawn from the same geometry.
    static QImage overlayFrame(DocumentViewport& view,
                               const std::function<void(OverlayList&)>& change = {})
    {
        QImage frame((QSizeF(view.size()) * view.devicePixelRatioF()).toSize(), kReferenceFormat);
        frame.setDevicePixelRatio(view.devicePixelRatioF());
        QPainterCanvasRenderer cpu;
        ContentRenderer content(cpu);
        content.changeOverlays = change;
        view.renderFrame(content, RenderTarget::forPaintDevice(&frame), view.rect());
        return frame;
    }

    /// Whether no channel of any pixel differs by more than @p most.
    static bool near(const QImage& a, const QImage& b, int most)
    {
        if (a.size() != b.size()) {
            return false;
        }
        const QImage left = a.convertToFormat(QImage::Format_RGB32);
        const QImage right = b.convertToFormat(QImage::Format_RGB32);
        for (int y = 0; y < a.height(); ++y) {
            const auto* ps = reinterpret_cast<const QRgb*>(left.constScanLine(y));
            const auto* qs = reinterpret_cast<const QRgb*>(right.constScanLine(y));
            for (int x = 0; x < a.width(); ++x) {
                const QRgb p = ps[x], q = qs[x];
                if (std::abs(qRed(p) - qRed(q)) > most || std::abs(qGreen(p) - qGreen(q)) > most
                    || std::abs(qBlue(p) - qBlue(q)) > most) {
                    return false;
                }
            }
        }
        return true;
    }

    /// Whatever is done to an object, the next frame shows it, and nothing else
    /// is drawn again.
    static bool objectEditTest(OffscreenCanvas& canvas)
    {
        const Scene scene = objectScene("object_edits", 0.5, false);
        Page* page = scene.doc->page(0);
        TextBoxObject* text = nullptr;
        ImageObject* image = nullptr;
        LinkObject* dotted = nullptr;
        for (const auto& object : page->objects) {
            if (!text && object->type() == QLatin1String("textbox")) {
                text = static_cast<TextBoxObject*>(object.get());
            } else if (!image && object->type() == QLatin1String("image")) {
                image = static_cast<ImageObject*>(object.get());
            } else if (auto* link = dynamic_cast<LinkObject*>(object.get());
                       link && link->region.style == HighlightRegion::Style::DottedUnderline) {
                dotted = link;
            }
        }
        std::unique_ptr<InsertedObject> taken;
        struct Edit {
            const char* name;
            int made;  ///< Pictures drawn for it, at most
            std::function<void()> apply;
        };
        const Edit edits[] = {
            {"text", 1, [&] { text->text += QStringLiteral(" more"); text->reflowToWidth(220); }},
            {"text colour", 1, [&] { text->fontColor = Qt::red; }},
            {"text box moved", 0, [&] { text->position += QPointF(12, 8); }},
            {"text box turned", 1, [&] { text->rotation = 20; }},
            {"text box narrower", 1, [&] { text->rotation = 0; text->reflowToWidth(150); }},
            {"text box hidden", 0, [&] { text->visible = false; }},
            {"text box shown", 0, [&] { text->visible = true; }},
            {"text box above the ink", 0, [&] { page->updateObjectAffinity(text->id, 1); }},
            {"image larger", 1, [&] { image->size *= 1.2; }},
            {"another image", 1, [&] {
                 const QSizeF size = image->size;
                 image->setPixmap(QPixmap::fromImage(
                     ObjectPictureTests::picture(QSize(90, 90), true)));
                 image->size = size;
             }},
            {"image below another", 0, [&] {
                 page->updateObjectAffinity(image->id, 0);  // that of the other
                 image->position += QPointF(190, 0);
                 image->zOrder = -1;
             }},
            {"image above it", 0, [&] { image->zOrder = 50; }},
            {"highlight colour", 0, [&] { dotted->region.color = QColor(0, 90, 200, 128); }},
            {"highlight badge", 0, [&] { dotted->descriptionUserEdited = true; }},
            {"deleted", 0, [&] { taken = page->extractObject(text->id); }},
            {"back", 0, [&] { page->addObject(std::move(taken)); }},
            {"layer hidden", 0, [&] { page->layer(0)->visible = false; }},
        };
        GpuCanvasRenderer renderer;
        QImage before = gpuFrame(canvas, renderer, *scene.view);
        bool ok = true;
        for (const Edit& e : edits) {
            const qint64 made = renderer.picturesMadeInFrames();
            e.apply();
            const QImage after = gpuFrame(canvas, renderer, *scene.view);
            const qint64 again = renderer.picturesMadeInFrames() - made;
            GpuCanvasRenderer fresh;
            const bool same = GpuGolden::compare(gpuFrame(canvas, fresh, *scene.view), after,
                                                 {QColor(Qt::white)}).ok();
            fresh.releaseResources();
            const bool changed = after != before;
            if (!same || !changed || again > e.made) {
                printf("  FAIL object edit: %-16s %s, %s, %lld pictures made (at most %d)\n", e.name,
                       same ? "right" : "WRONG PICTURE", changed ? "changed" : "NO CHANGE",
                       (long long)again, e.made);
                ok = false;
            }
            before = after;
        }
        if (ok) {
            printf("  PASS object edits: %d kinds\n", int(std::size(edits)));
        }
        renderer.releaseResources();
        return ok;
    }

    /// Objects with a background to work in: what comes when, how much a frame
    /// uploads, what is kept.
    static bool objectLoadingTest(OffscreenCanvas& canvas)
    {
        bool ok = true;
        const auto check = [&ok](bool pass, const char* what) {
            printf("  %s objects: %s\n", pass ? "PASS" : "FAIL", what);
            ok &= pass;
        };
        const Scene s = largeScene("objects_loading", 0.4);
        DocumentViewport& view = *s.view;
        TextBoxObject* text = nullptr;
        ImageObject* image = nullptr;
        for (const auto& object : s.doc->page(0)->objects) {
            text = text ? text : dynamic_cast<TextBoxObject*>(object.get());
            image = image ? image : dynamic_cast<ImageObject*>(object.get());
        }
        GpuCanvasRenderer renderer;
        std::atomic<int> woken{0};
        renderer.setBackground([&woken] { ++woken; });
        const auto draw = [&] { return gpuFrame(canvas, renderer, view); };
        const auto right = [&](const QImage& frame) {
            GpuCanvasRenderer fresh;
            const QImage made = gpuFrame(canvas, fresh, view);
            fresh.releaseResources();
            if (frame == made) {
                return true;
            }
            const GpuGoldenResult r = GpuGolden::compare(made, frame, {QColor(Qt::white)});
            printf("       differs: %s\n", qPrintable(r.summary()));
#ifdef Q_OS_DARWIN
            // Letters go between pixels there, in as many steps as the first letter
            // drawn with a font engine needs (QTextureGlyphCache::populate). Each thread
            // has its own engines, so text from the background can lie part of a pixel off.
            if (r.shapeOk && r.colourPercent > 98.5) {
                return true;
            }
#endif
            keepFrames(made, frame, r, "objects_loading");
            return false;
        };
        int frames = 0;
        const auto settle = [&] {
            QImage frame;
            QElapsedTimer timer;
            timer.start();
            frames = 0;
            do {
                QThread::msleep(2);
                frame = draw();
                ++frames;
            } while (timer.elapsed() < 20000
                     && (renderer.pendingLayers() > 0 || renderer.isPainting()
                         || renderer.needsFrame()));
            return frame;
        };

        (void)draw();
        const qint64 atOnce = renderer.picturesMadeInFrames();  // the text, being small
        check(renderer.pendingLayers() + atOnce == 2 && renderer.pendingLayers() >= 1,
              "no frame waits for a new large one");
        check(right(settle()) && woken > 0 && renderer.picturesMadeInFrames() == atOnce,
              "it comes from the background");
        const qint64 small = renderer.pictureBytes();

        // ----- Zoom -----
        renderer.setRestMs(60000);
        const qint64 sizes = renderer.picturesMadeInFrames();
        int made = 0;
        woken = 0;
        for (int i = 0; i <= 60; ++i) {
            // Not to a scale it gets drawn at on the way: it would stay at that
            // one, whose glyphs may be rounded to other pixels
            view.setZoomLevel(0.4 * std::pow(2.1, i / 60.0));
            (void)draw();
            QThread::msleep(5);
        }
        made = woken;
        printf("       %d pictures made\n", made);
        // The text at up to three scales, the image at up to two
        check(made >= 1 && made <= 5 && renderer.picturesMadeInFrames() == sizes
                  && renderer.pendingLayers() == 0 && renderer.needsFrame(),
              "zooming to twice the size makes a new picture only now and then");
        renderer.setRestMs(0);
        check(right(settle()), "and at rest there is a sharp one");
        renderer.setRestMs(100);

        // ----- An edit while the picture is being made -----
        view.setZoomLevel(4.0);
        view.setPanOffset(QPointF(2280, 400) / 4.0);
        const auto redIn = [](const QImage& frame) {
            int red = 0;
            for (int y = 0; y < frame.height(); ++y) {
                for (int x = 0; x < frame.width(); ++x) {
                    const QRgb p = frame.pixel(x, y);
                    red += qRed(p) > 150 && qGreen(p) < 80 && qBlue(p) < 80 ? 1 : 0;
                }
            }
            return red;
        };
        const int redBefore = redIn(draw());  // the image may have some, too
        text->fontColor = QColor(200, 0, 0);
        const int redAfter = redIn(draw());
        check(redAfter > redBefore + 50, "an edit shows in the next frame, also of a large one");
        check(right(settle()), "from close up they are as sharp as the CPU draws them");
        const qint64 large = renderer.pictureBytes();

        // ----- The same image at two sizes -----
        for (const qreal width : {60.0, 300.0}) {
            auto other = std::make_unique<ImageObject>();
            other->setPixmap(image->pixmap());
            other->size = QSizeF(width, width * 0.75);
            put(s.doc->page(0), std::move(other), QPointF(width == 60 ? 580 : 600, 110));
        }
        const bool settled = right(settle());
        const int needed = frames;
        const int jobs = woken;
        for (int i = 0; i < 150; ++i) {  // longer than anything out of view is kept
            (void)draw();
        }
        check(settled && needed < 200 && !renderer.isPainting() && !renderer.needsFrame()
                  && woken == jobs,
              "the same image at three sizes, and then there is nothing left to do");
        for (int i = 0; i < 2; ++i) {
            Page* page = s.doc->page(0);
            page->extractObject(page->objects.back()->id);
        }
        (void)settle();

        // ----- Moving -----
        renderer.setRestMs(60000);
        const qint64 before = renderer.picturesMadeInFrames();
        qint64 most = 0;
        bool holes = false;
        for (int i = 0; i < 150; ++i) {
            view.setPanOffset(QPointF(2280 - 14 * i, 400 + 10 * i) / 4.0);
            (void)draw();
            QThread::msleep(2);
            if (i > 1) {  // the first ones may be a jump
                most = std::max(most, renderer.picturesUploaded());
                holes |= renderer.pendingLayers() > 0;
            }
        }
        check(most > 0 && most <= GpuCanvasRenderer::pdfPiece(),
              "a pan uploads one piece per frame");
        check(!holes && renderer.picturesMadeInFrames() == before,
              "without a gap, and without drawing in a frame");
        renderer.setRestMs(100);
        check(right(settle()), "and ends with the right picture");

        // ----- Memory -----
        view.setZoomLevel(0.4);
        view.setPanOffset(QPointF(-100, -100));
        (void)settle();
        printf("       %lld KB, %lld KB from close up, then %lld KB\n", (long long)small / 1024,
               (long long)large / 1024, (long long)renderer.pictureBytes() / 1024);
        renderer.setPictureBudget(1);
        (void)settle();
        check(renderer.pictureBytes() <= small * 5 / 4,
              "over the budget, what is only for close up is let go");
        // The same image many times takes no more
        qint64 one = 0;
        for (int i = 0; i < 20; ++i) {
            auto more = std::make_unique<ImageObject>();
            more->setPixmap(image->pixmap());
            more->size = QSizeF(60, 45);
            put(s.doc->page(0), std::move(more), QPointF(40 + 62 * i, 700));
            if (i == 0) {
                (void)settle();
                one = renderer.pictureBytes();
            }
        }
        check(right(settle()) && renderer.pictureBytes() == one,
              "copies of an image share its texture");
        (void)draw();
        const bool kept = renderer.pictureBytes() == one;
        for (const auto& object : s.doc->page(0)->objects) {
            object->visible = false;
        }
        (void)draw();
        check(kept && renderer.pictureBytes() == 0,
              "and only what is in view is kept");
        renderer.releaseResources();
        return ok;
    }

    /// A text whose size follows from fonts this computer doesn't have gets the
    /// size it needs here, as when the CPU renderer draws it.
    static bool objectLayoutTest(OffscreenCanvas& canvas)
    {
        bool ok = true;
        for (const bool background : {false, true}) {
            const Scene s = turnedScene("object_layout", 1.0);
            TextBoxObject* text = nullptr;
            for (const auto& object : s.doc->page(0)->objects) {
                text = text ? text : dynamic_cast<TextBoxObject*>(object.get());
            }
            text->rotation = 0;
            text->reflowToWidth(120);
            const qreal needed = text->size.height();
            text->size.setHeight(needed - 40);
            GpuCanvasRenderer renderer;
            if (background) {
                renderer.setBackground([] {});
                text->text += QString(3000, QLatin1Char(' '));  // not one of the small ones
            }
            QImage frame;
            for (int i = 0; i < 400 && (i < 3 || renderer.pendingLayers() > 0
                                        || renderer.needsFrame() || renderer.isPainting()); ++i) {
                frame = gpuFrame(canvas, renderer, *s.view);
                QThread::msleep(background ? 2 : 0);
            }
            GpuCanvasRenderer fresh;
            const bool right = frame == gpuFrame(canvas, fresh, *s.view);
            fresh.releaseResources();
            renderer.releaseResources();
            if (text->size.height() != needed || !right) {
                printf("  FAIL a text box of the wrong height: %.0f instead of %.0f, %s\n",
                       text->size.height(), needed, right ? "right" : "WRONG PICTURE");
                ok = false;
            }
        }
        if (ok) {
            printf("  PASS a text box of the wrong height gets the one it needs\n");
        }
        return ok;
    }

    /// Pages whose pictures nearly fill the budget: the one that the view comes to
    /// is ready when it does, instead of the one that it left being kept.
    static bool objectBudgetTest(OffscreenCanvas& canvas)
    {
        const auto doc = Document::createNew(QStringLiteral("GpuGoldenBudget"));
        while (doc->pageCount() < 5) {
            doc->addPage();
        }
        for (int i = 0; i < doc->pageCount(); ++i) {
            plainPaper(doc->page(i));
            auto image = std::make_unique<ImageObject>();
            image->setPixmap(QPixmap::fromImage(
                ObjectPictureTests::picture(QSize(800, 900 + i), false)));
            image->size = image->pixmap().size();
            put(doc->page(i), std::move(image), QPointF(0, 60));
        }
        const auto view = makeView(doc.get());
        view->m_loader = std::make_unique<ContentLoader>([] {});  // as with a canvas surface
        view->setZoomLevel(2.0);  // nothing but one page in view
        GpuCanvasRenderer renderer;
        renderer.setBackground([] {});
        const auto show = [&](int page, qreal y = 200) {
            view->setPanOffset(view->pagePosition(page) + QPointF(0, y));
            (void)gpuFrame(canvas, renderer, *view);
            return renderer.pendingLayers() == 0;
        };
        const auto settle = [&] {
            for (int i = 0; i < 1000 && (i < 3 || renderer.pendingLayers() > 0
                                         || renderer.needsFrame() || renderer.isPainting()); ++i) {
                (void)gpuFrame(canvas, renderer, *view);
                QThread::msleep(2);
            }
        };
        (void)show(0);
        settle();
        const qint64 one = renderer.pictureBytes() / 2;  // it and the next
        renderer.setPictureBudget(one * 2 + one / 8);  // for those near the view, 1.6
        bool ready = one > 4ll * 800 * 900 - 1;
        for (const int page : {1, 2, 3, 4, 3, 2, 1, 0}) {
            ready &= show(page);
            settle();
            ready &= renderer.pictureBytes() <= one * 2 + one / 8;
        }
        // The page's edge is in view before the image on it
        for (const int page : {1, 2, 3}) {
            (void)show(page, 40 - view->height() / 2.0);
            settle();
            ready &= show(page);
            settle();
        }
        renderer.releaseResources();
        printf("  %s with room for two pictures, the next one is ready ahead\n",
               ready ? "PASS" : "FAIL");
        return ready;
    }

    /// Objects while they are dragged: over the canvas, but nothing else about them
    /// changes, and no picture is made again.
    static bool liftedTest(OffscreenCanvas& canvas)
    {
        bool ok = true;
        const auto check = [&ok](bool pass, const QString& what) {
            printf("  %s lifted: %s\n", pass ? "PASS" : "FAIL", qPrintable(what));
            ok &= pass;
        };
        const auto onlyObjects = [](OverlayList& items) {
            items.removeIf([](const OverlayItem& item) {
                return item.kind != OverlayItem::Kind::Object;
            });
        };
        const QPointF moved(37.3, 21.7);
        for (const auto& [name, zoom, edgeless, turned] :
             {std::tuple{"lifted_page", 1.0, false, false},
              std::tuple{"lifted_page_160", 1.6, false, false},
              std::tuple{"lifted_page_50", 0.5, false, false},
              std::tuple{"lifted_tiles", 1.0, true, false},
              std::tuple{"lifted_tiles_113", 1.13, true, false},
              std::tuple{"lifted_turned", 1.0, false, true}}) {
            const Scene s = turned ? turnedScene(name, zoom) : objectScene(name, zoom, edgeless);
            s.view->setPanOffset(s.view->panOffset() + QPointF(0.37, 0.71));
            // Without ink, on top of everything looks like on the page
            ObjectSelectController& tool = *s.view->m_objectTool;
            QList<InsertedObject*> objects;
            for (Page* page : edgeless ? tilesOf(*s.doc) : QVector<Page*>{s.doc->page(0)}) {
                for (int i = 0; i < page->layerCount(); ++i) {
                    page->layer(i)->clear();
                }
                for (const auto& object : page->objects) {
                    objects.prepend(object.get());
                }
            }
            GpuCanvasRenderer renderer;
            ContentRenderer content(renderer);
            content.changeOverlays = onlyObjects;
            const QImage before = gpuFrame(canvas, content, *s.view);
            const qint64 made = renderer.picturesMadeInFrames();
            // Recognized text has its words at places of their own on the page
            const auto ocr = std::count_if(objects.cbegin(), objects.cend(), [](const auto* o) {
                return o->type() == QLatin1String("ocr_text");
            });
            const auto lift = [&](const QPointF& by) {
                tool.m_selectedObjects = objects;
                for (InsertedObject* object : std::as_const(objects)) {
                    tool.m_objectOriginalPositions[object->id] = object->position - by;
                }
                tool.m_isDraggingObjects = true;
            };
            const auto putDown = [&] {
                tool.m_isDraggingObjects = false;
                tool.m_objectOriginalPositions.clear();
                tool.m_selectedObjects.clear();
            };
            lift(moved);
            int lifted = 0;
            content.changeOverlays = [&](OverlayList& items) {
                onlyObjects(items);
                lifted = int(items.size());
            };
            const QImage inHand = gpuFrame(canvas, content, *s.view);
            keepFrames(before, inHand, GpuGolden::compare(before, inHand, {QColor(Qt::white)}), name);
            check(lifted > 5 && near(before, inHand, 1)
                      && renderer.picturesMadeInFrames() == made,
                  QStringLiteral("%1: taken, they stay where they are").arg(QLatin1String(name)));
            for (InsertedObject* object : std::as_const(objects)) {
                object->position += moved;
            }
            const QImage dragged = gpuFrame(canvas, content, *s.view);
            putDown();
            const QImage down = gpuFrame(canvas, content, *s.view);
            check(dragged != inHand && near(dragged, down, 1),
                  QStringLiteral("%1: put down, they stay where they were shown")
                      .arg(QLatin1String(name)));
            check(renderer.picturesMadeInFrames() <= made + ocr,
                  QStringLiteral("%1: with the same pictures").arg(QLatin1String(name)));
            renderer.releaseResources();
        }

        // Each step of a resize shows in its frame, although other pictures are
        // made in the background
        const Scene s = objectScene("lifted_resize", 1.0, false);
        ObjectSelectController& tool = *s.view->m_objectTool;
        TextBoxObject* text = nullptr;
        for (const auto& object : s.doc->page(0)->objects) {
            if (!text && object->type() == QLatin1String("textbox")) {
                text = static_cast<TextBoxObject*>(object.get());
            }
        }
        GpuCanvasRenderer renderer;
        renderer.setBackground([] {});
        const auto settle = [&] {
            QElapsedTimer waited;
            waited.start();
            do {
                QThread::msleep(5);
                gpuFrame(canvas, renderer, *s.view);
            } while ((renderer.needsFrame() || renderer.isPainting()
                      || renderer.pendingLayers() > 0) && waited.elapsed() < 10'000);
        };
        settle();
        tool.m_selectedObjects = {text};
        tool.m_isResizingObject = true;
        tool.m_resizeOriginalPosition = text->position;
        tool.m_resizeOriginalSize = text->size;
        tool.m_resizeOriginalRotation = text->rotation;
        bool same = true;
        renderer.setEditNs(1'000'000'000);
        for (int i = 1; i <= 12; ++i) {
            text->reflowToWidth(tool.m_resizeOriginalSize.width() - 5 * i);
            const QImage step = gpuFrame(canvas, renderer, *s.view);
            GpuCanvasRenderer fresh;
            same &= tool.selectionIsLifted() && near(step, gpuFrame(canvas, fresh, *s.view), 1);
            fresh.releaseResources();
        }
        check(same, QStringLiteral("a text box shows its new width at once"));

        // Where that takes too long it is coarser, but there, and sharp in the end
        settle();
        renderer.setEditNs(1);
        const QColor paper = Qt::white;
        bool there = true, coarse = true;
        qint64 least = std::numeric_limits<qint64>::max();  // others may come in between
        const qreal scale = s.view->devicePixelRatioF();
        for (int i = 1; i <= 12; ++i) {
            // Never what it was: then it would be back on its page
            text->reflowToWidth(tool.m_resizeOriginalSize.width() - 62 + 5 * i);
            const QImage step = gpuFrame(canvas, renderer, *s.view);
            least = std::min(least, renderer.picturesUploaded());
            GpuCanvasRenderer fresh;
            const QImage sharp = gpuFrame(canvas, fresh, *s.view);
            fresh.releaseResources();
            coarse &= !near(step, sharp, 1);
            const QPointF px = s.view->pageToViewport(0, text->position + QPointF(8, 40)) * scale;
            there &= step.pixelColor(px.toPoint()) == sharp.pixelColor(px.toPoint())
                && step.pixelColor(px.toPoint()) != paper;
        }
        check(there, QStringLiteral("also where there is no time for all of it"));
        const qreal whole = 4 * text->size.width() * text->size.height() * scale * scale;
        check(coarse && least > 0 && least < whole * 0.75, QStringLiteral("then it is coarser"));
        renderer.setRestMs(0);
        settle();
        GpuCanvasRenderer fresh;
        const QImage rested = gpuFrame(canvas, renderer, *s.view);
        const QImage sharp = gpuFrame(canvas, fresh, *s.view);
        keepFrames(sharp, rested, GpuGolden::compare(sharp, rested, {QColor(Qt::white)}),
                   "lifted_rested");
        // Some systems smooth letters a little differently from time to time (10 of 255
        // on an N4000 at scale 2); stretched ones differ by more than 100
        check(near(rested, sharp, 64), QStringLiteral("and sharp once the pen rests"));
        fresh.releaseResources();
        tool.m_isResizingObject = false;
        tool.m_selectedObjects.clear();
        renderer.releaseResources();
        return ok;
    }

    /// A layer's opacity and visibility take effect at once and mesh nothing
    /// again; the textures they need go when they are no longer used.
    static bool layerTest(OffscreenCanvas& canvas)
    {
        const Scene scene = layerScene("layer_settings", 1.0, QPointF(-40, -40));
        Page* page = scene.doc->page(0);
        GpuCanvasRenderer renderer;
        QImage before = gpuFrame(canvas, renderer, *scene.view);
        const qint64 meshed = renderer.strokesMeshedInFrames();
        const auto allOpaque = [&] {
            for (int p = 0; p < 2; ++p) {
                for (int i = 0; i < 5; ++i) {
                    scene.doc->page(p)->layer(i)->opacity = 1.0;
                }
            }
        };
        struct Change {
            const char* name;
            std::function<void()> apply;
        };
        bool ok = true;
        for (const Change& c : {Change{"fainter", [&] { page->layer(1)->opacity = 0.2; }},
                                Change{"invisible", [&] { page->layer(1)->opacity = 0.0; }},
                                Change{"hidden", [&] { page->layer(0)->visible = false; }},
                                Change{"back", [&] {
                                           page->layer(0)->visible = true;
                                           page->layer(1)->opacity = 0.7;
                                       }},
                                Change{"opaque", allOpaque}}) {
            c.apply();
            const QImage after = gpuFrame(canvas, renderer, *scene.view);
            GpuCanvasRenderer fresh;
            const bool same = after == gpuFrame(canvas, fresh, *scene.view);
            fresh.releaseResources();
            const bool changed = after != before;
            if (!same || !changed) {
                printf("  FAIL layer: %-16s %s, %s\n", c.name, same ? "right" : "WRONG PICTURE",
                       changed ? "changed" : "NO CHANGE");
                ok = false;
            }
            before = after;
        }
        const qint64 held = renderer.imageBytes();
        TestCanvas::of(scene.view)->resize(120, 80);  // many frames, so small ones
        for (int i = 0; i < 125; ++i) {
            (void)gpuFrame(canvas, renderer, *scene.view);
        }
        const qint64 left = renderer.imageBytes();
        const qint64 again = renderer.strokesMeshedInFrames() - meshed;
        ok &= held > 0 && left == 0 && again == 0;
        printf("  %s layer settings: %lld KB of textures, then %lld; %lld strokes meshed again\n",
               ok ? "PASS" : "FAIL", (long long)held / 1024, (long long)left / 1024,
               (long long)again);
        renderer.releaseResources();
        return ok;
    }

    /// A highlighter that winds along a tile's edge is in many pieces, which
    /// cross the edge at every angle: nowhere may it be blended twice.
    static bool tileEdgeTest(OffscreenCanvas& canvas)
    {
        auto doc = Document::createNew(QStringLiteral("GpuGoldenEdge"), Document::Mode::Edgeless);
        doc->defaultBackgroundType = Page::BackgroundType::None;
        doc->defaultBackgroundColor = Qt::white;
        VectorStroke s;
        s.color = QColor(0, 0, 0, 100);
        s.baseThickness = 30;
        for (int i = 0; i <= 100; ++i) {
            StrokePoint pt;
            pt.pos = QPointF(Document::EDGELESS_TILE_SIZE + 60 * std::sin(i * 0.2), 200 + 5 * i);
            pt.pressure = 1.0;
            s.points.append(pt);
        }
        s.updateBoundingBox();
        const auto pieces = StrokeTiles::addToEdgelessTiles(doc.get(), s, 0);
        for (Page* tile : tilesOf(*doc)) {
            tile->backgroundType = Page::BackgroundType::None;
            tile->backgroundColor = Qt::white;
        }
        const auto view = makeView(doc.get());
        view->setZoomLevel(1.0);
        view->setPanOffset(QPointF(Document::EDGELESS_TILE_SIZE - 400, 160));
        GpuCanvasRenderer renderer;
        const QImage frame = gpuFrame(canvas, renderer, *view).convertToFormat(QImage::Format_RGB32);
        renderer.releaseResources();
        int inked = 0, twice = 0;
        for (int y = 0; y < frame.height(); ++y) {
            const auto* line = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
            for (int x = 0; x < frame.width(); ++x) {
                inked += qRed(line[x]) < 250;
                twice += qRed(line[x]) < 153;  // 155 is the marker on white
            }
        }
        const bool ok = pieces.size() > 5 && inked > 10000 && twice == 0;
        printf("  %s a highlighter along a tile's edge: %d pieces, %d of %d pixels blended twice\n",
               ok ? "PASS" : "FAIL", int(pieces.size()), twice, inked);
        return ok;
    }

    /// The tile scenes must be able to fail on markers blended twice where the
    /// pieces overlap, and on markers cut at an edge.
    static bool tileOverlapTest(const Scene& tiles)
    {
        bool ok = true;
        for (const bool cut : {false, true}) {
            const GpuGoldenResult r =
                GpuGolden::compare(tiles.reference, exactFrame(*tiles.view, cut),
                                   {QColor(Qt::white), tiles.view->m_backgroundColor});
            const bool caught = !(cut ? r.shapeOk : r.colourOk);
            printf("  %s compare: %-20s %s\n", caught ? "PASS" : "FAIL (not caught)",
                   cut ? "cut at tile edges" : "doubled at tile edges", qPrintable(r.summary()));
            ok &= caught;
        }
        return ok;
    }

    /// Zooming in on ink meshed for a small zoom: soon as good as a new mesh,
    /// and then no more frames are asked for.
    static bool refinementTest(OffscreenCanvas& canvas)
    {
        const Scene scene = inkScene("ink_refined", 0.1);
        GpuCanvasRenderer renderer;
        (void)check(canvas, renderer, scene, false);
        const qint64 coarse = renderer.inkBytes();
        scene.view->setZoomLevel(9.0);
        scene.view->setPanOffset(QPointF(1840, 2280) / 9.0);
        GpuGoldenResult r = check(canvas, renderer, scene, false);
        int frames = 1;
        while (renderer.needsFrame() && frames < 10) {
            r = check(canvas, renderer, scene, true);
            ++frames;
        }
        const bool ok = r.ok() && frames == 2 && renderer.inkBytes() > coarse;
        printf("  %s %-18s %s, %d frames, %lld -> %lld KB\n", ok ? "PASS" : "FAIL", scene.name,
               qPrintable(r.summary()), frames, (long long)coarse / 1024,
               (long long)renderer.inkBytes() / 1024);

        // New strokes are meshed for the zoom they are first seen at, even if
        // the layer's old ones were meshed for a smaller one.
        const Scene other = inkScene("ink_replaced", 0.1);
        (void)check(canvas, renderer, other, false);
        other.view->setZoomLevel(9.0);
        other.view->setPanOffset(QPointF(1840, 2280) / 9.0);
        VectorLayer* layer = other.doc->page(0)->activeLayer();
        for (VectorStroke& s : layer->strokes()) {
            s.points.detach();
        }
        layer->invalidateStrokeCache();
        const GpuGoldenResult replaced = check(canvas, renderer, other, true);
        const bool fine = replaced.ok() && !renderer.needsFrame();
        printf("  %s %-18s %s\n", fine ? "PASS" : "FAIL", other.name,
               qPrintable(replaced.summary()));
        renderer.releaseResources();
        return ok && fine;
    }

    /// A renderer that has followed every kind of edit draws the same picture,
    /// to the pixel, as one that sees the layer for the first time, and meshes
    /// only the runs an edit touched.
    static bool editTest(OffscreenCanvas& canvas)
    {
        const Scene scene = inkScene("edits", 1.0);
        VectorLayer* layer = scene.doc->page(0)->activeLayer();
        const auto draw = [&](GpuCanvasRenderer& renderer) {
            const QSize pixels = (QSizeF(scene.view->size()) * scene.view->devicePixelRatioF()).toSize();
            return canvas.render(pixels, scene.view->devicePixelRatioF(),
                                 [&](const RenderTarget& target) {
                                     scene.view->renderFrame(renderer, target, scene.view->rect());
                                 });
        };
        const auto line = [](qreal y, QColor colour = Qt::black) {
            VectorStroke s;
            s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            s.color = colour;
            s.baseThickness = 4.0;
            for (int i = 0; i < 12; ++i) {
                StrokePoint pt;
                pt.pos = QPointF(60 + 40 * i, y + 15 * std::sin(i));
                s.points.append(pt);
            }
            s.updateBoundingBox();
            return s;
        };
        // Strokes get ids; the scene's have none
        for (VectorStroke& s : layer->strokes()) {
            s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        layer->invalidateStrokeCache();

        const int run = InkMesh::kRunStrokes;
        QVector<VectorStroke> saved;
        struct Edit {
            const char* name;
            int atMost;  ///< Strokes meshed again
            std::function<void()> apply;
        };
        // Strokes 0-13 of every 26 are in view (see inkScene)
        const Edit edits[] = {
            {"add", 1, [&] { layer->addStroke(line(120)); }},
            {"add highlighter", 1, [&] { layer->addStroke(line(160, QColor(255, 220, 0, 110))); }},
            {"remove", run, [&] { layer->removeStroke(layer->strokes().at(104).id); }},
            {"insert below", run + 1, [&] { layer->insertStroke(3, line(200, Qt::red)); }},
            {"replace by two", run + 1, [&] {
                 layer->replaceStroke(layer->strokes().at(150).id,
                                      {line(240, Qt::blue), line(260, Qt::blue)});
             }},
            {"replace by none", run, [&] { layer->replaceStroke(layer->strokes().at(9).id, {}); }},
            {"move in place", run, [&] {
                 for (StrokePoint& pt : layer->strokes()[80].points) {
                     pt.pos += QPointF(25, 40);
                 }
                 layer->strokes()[80].updateBoundingBox();
                 layer->invalidateStrokeCache();
             }},
            {"recolour", run, [&] {
                 layer->strokes()[30].color = QColor(200, 0, 200);
                 layer->invalidateStrokeCache();
             }},
            {"thicker", run, [&] {
                 layer->strokes()[31].baseThickness *= 3;
                 layer->invalidateStrokeCache();
             }},
            {"scattered", 3 * run, [&] {
                 for (const int i : {200, 110, 5}) {
                     layer->removeStroke(layer->strokes().at(i).id);
                 }
             }},
            {"reorder", 3 * run, [&] {
                 const VectorStroke s = layer->strokes().at(180);
                 layer->removeStroke(s.id);
                 layer->insertStroke(12, s);
             }},
            {"paste 100", 100, [&] {
                 for (int i = 0; i < 100; ++i) {
                     layer->addStroke(line(100 + 4 * i, QColor(0, 90 + i, 60)));
                 }
             }},
            {"clear", 0, [&] {
                 saved = layer->strokes();
                 layer->clear();
             }},
            {"load again", 1000, [&] {
                 for (const VectorStroke& s : std::as_const(saved)) {
                     layer->addStroke(s);
                 }
             }},
            // Many small edits: past the point where the layer is meshed anew
            {"40 strokes", 40, [&] { layer->addStroke(line(130)); }},
        };

        GpuCanvasRenderer renderer;
        QImage before = draw(renderer);
        bool ok = true;
        for (const Edit& e : edits) {
            const qint64 meshed = renderer.strokesMeshedInFrames();
            const int times = e.atMost == 40 ? 40 : 1;
            QImage after;
            for (int i = 0; i < times; ++i) {
                e.apply();
                after = draw(renderer);
            }
            const qint64 again = renderer.strokesMeshedInFrames() - meshed;
            GpuCanvasRenderer fresh;
            const bool same = after == draw(fresh);
            fresh.releaseResources();
            const bool changed = after != before;
            if (!same || !changed || again > e.atMost) {
                printf("  FAIL edit: %-16s %s, %s, %lld strokes meshed (at most %d)\n", e.name,
                       same ? "right" : "WRONG PICTURE", changed ? "changed" : "NO CHANGE",
                       (long long)again, e.atMost);
                ok = false;
            }
            before = after;
        }
        if (ok) {
            printf("  PASS edits: %d kinds, each like a new mesh\n", int(std::size(edits)));
        }
        renderer.releaseResources();
        return ok;
    }

    /// A page that is loaded into the memory of one let go is new, not an edit
    /// of the other: no frame waits for its ink.
    static bool sameAddressTest(OffscreenCanvas& canvas)
    {
        const Scene scene = inkScene("same_address", 1.0);
        const Scene other = inkScene("other", 1.0);
        VectorLayer* layer = scene.doc->page(0)->activeLayer();
        GpuCanvasRenderer renderer;
        renderer.setBackground([] {});
        const auto settle = [&] {
            QImage frame;
            for (int i = 0; i < 500 && (i == 0 || renderer.pendingLayers() > 0); ++i) {
                frame = gpuFrame(canvas, renderer, *scene.view);
                QThread::msleep(2);
            }
            return frame;
        };
        settle();
        const qint64 meshed = renderer.strokesMeshedInFrames();
        VectorLayer loaded;
        for (VectorStroke s : other.doc->page(0)->activeLayer()->strokes()) {
            s.color = QColor(150, 0, 150);
            loaded.addStroke(s);
        }
        *layer = loaded;
        (void)gpuFrame(canvas, renderer, *scene.view);
        const bool waits = renderer.strokesMeshedInFrames() != meshed;
        const QImage frame = settle();
        GpuCanvasRenderer fresh;
        const bool right = frame == gpuFrame(canvas, fresh, *scene.view);
        fresh.releaseResources();
        renderer.releaseResources();
        printf("  %s a new layer at an old one's address: %s, %s\n",
               !waits && right ? "PASS" : "FAIL", waits ? "MESHED IN THE FRAME" : "in the background",
               right ? "right" : "WRONG PICTURE");
        return !waits && right;
    }

    /// The marker scenes must be able to fail on a darkened crossing.
    static bool compoundingTest()
    {
        const Scene once = markerScene("once", 1.0, false);
        const Scene twice = markerScene("twice", 1.0, true);
        const GpuGoldenResult r = GpuGolden::compare(
            TestCanvas::of(once.view)->grab().toImage(), TestCanvas::of(twice.view)->grab().toImage(),
            {QColor(Qt::white), once.view->m_backgroundColor});
        const bool caught = !r.colourOk;
        printf("  %s compare: darkened crossings  %s\n", caught ? "PASS" : "FAIL (not caught)",
               qPrintable(r.summary()));
        return caught;
    }

    static TestCanvas::Owned makeView(Document* doc)
    {
        auto view = TestCanvas::createOwned();
        TestCanvas::of(view)->resize(800, 600);
        view->setDarkMode(false);
        view->setDocument(doc);
        view->m_showTileBoundaries = false;
        TestCanvas::of(view)->grab();  // applies the initial fit-to-width zoom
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
                            PageLayout layout = PageLayout::column())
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
        s.view->setPageLayout(layout);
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

    /// @p keep  Write the pictures of a failure; not for expected ones.
    static GpuGoldenResult check(OffscreenCanvas& canvas, CanvasRenderer& renderer,
                                 const Scene& scene, bool keep)
    {
        DocumentViewport& view = *scene.view;
        const QImage reference =
            !scene.reference.isNull() ? scene.reference
            : scene.exactReference    ? layeredFrame(view, *scene.doc)
                                      : TestCanvas::of(view).grab().toImage();
        const QImage frame = canvas.render(
            reference.size(), reference.devicePixelRatio(),
            [&](const RenderTarget& target) { view.renderFrame(renderer, target, view.rect()); });
        QVector<QColor> flat = scene.paper;
        flat.append(view.m_backgroundColor);
        const GpuGoldenResult r = GpuGolden::compare(reference, frame, flat);
        if (keep) {
            keepFrames(reference, frame, r, scene.name);
        }
        return r;
    }

    /// exactFrame() with the opacity of the layers, which the CPU renderer
    /// ignores. What a layer adds is in proportion to its opacity, so that is a
    /// mix of the pictures with and without it.
    static QImage layeredFrame(DocumentViewport& view, Document& doc, bool clipped = true)
    {
        QVector<Page*> pages;
        if (doc.isEdgeless()) {
            pages = tilesOf(doc);
        } else {
            for (int i = 0; i < doc.pageCount(); ++i) {
                pages.append(doc.page(i));
            }
        }
        // Those of one opacity together: they are on different pages, or on
        // tiles of one canvas, so none is on top of another.
        QMap<qreal, QVector<VectorLayer*>> translucent;
        for (Page* page : std::as_const(pages)) {
            for (int i = 0; i < page->layerCount(); ++i) {
                VectorLayer* layer = page->layer(i);
                if (layer->visible && layer->opacity < 1.0) {
                    translucent[layer->opacity].append(layer);
                }
            }
        }
        return mixLayers(view, translucent.values(), clipped);
    }

    static QImage mixLayers(DocumentViewport& view, QList<QVector<VectorLayer*>> translucent,
                            bool clipped)
    {
        if (translucent.isEmpty()) {
            return exactFrame(view, clipped);
        }
        const QVector<VectorLayer*> layers = translucent.takeLast();
        QImage with = mixLayers(view, translucent, clipped);
        for (VectorLayer* layer : layers) {
            layer->visible = false;
        }
        const QImage without = mixLayers(view, translucent, clipped);
        for (VectorLayer* layer : layers) {
            layer->visible = true;
        }
        const qreal a = layers.first()->opacity;
        for (int y = 0; y < with.height(); ++y) {
            auto* to = reinterpret_cast<QRgb*>(with.scanLine(y));
            const auto* from = reinterpret_cast<const QRgb*>(without.constScanLine(y));
            for (int x = 0; x < with.width(); ++x) {
                const auto mix = [a](int w, int o) { return qRound(a * w + (1 - a) * o); };
                to[x] = qRgb(mix(qRed(to[x]), qRed(from[x])), mix(qGreen(to[x]), qGreen(from[x])),
                             mix(qBlue(to[x]), qBlue(from[x])));
            }
        }
        return with;
    }

    /// The CPU renderer's picture without its caches: vectors drawn at four
    /// times the resolution and averaged. In normal frames it puts translucent
    /// strokes and the high-zoom cache up to half a pixel off, which shows
    /// against a renderer that does not. Needs a view on whole device pixels.
    /// @p clipped  Ink ends where its page or tile does, as the caches cut it.
    static QImage exactFrame(DocumentViewport& view, bool clipped = true)
    {
        class DirectRenderer final : public CanvasRenderer {
        public:
            bool clipped = true;
            void beginFrame(const CanvasScene& scene, const RenderTarget& target) override
            {
                m_scene = scene;
                m_scene.devicePixelRatio = target.paintDevice->devicePixelRatio();
                for (SceneContainer& sc : m_scene.containers) {
                    sc.tier = VectorLayer::RenderTier::Direct;
                    sc.focusRect = clipped && sc.container.content
                        ? QRectF(QPointF(0, 0), sc.container.content->size)
                        : QRectF(-1e5, -1e5, 2e5, 2e5);
                }
                m_cpu.beginFrame(m_scene, target);
            }
            void drawContainers(const CanvasScene&) override { m_cpu.drawContainers(m_scene); }
            void drawLiveStroke(const LiveStroke&) override {}
            void drawOverlays(const OverlayList& overlays) override { m_cpu.drawOverlays(overlays); }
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
        const QSize pixels = TestCanvas::of(view).grab().size();
        QImage large(pixels * scale, QImage::Format_RGB32);
        large.setDevicePixelRatio(dpr * scale);
        DirectRenderer direct;
        direct.clipped = clipped;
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

    /// Every frame of the suite comes by here. Writes the pictures of a failed
    /// comparison, or of all if asked to.
    static void keepFrames(const QImage& reference, const QImage& frame, const GpuGoldenResult& r,
                           const char* scene)
    {
        const bool same = !s_record || s_record->check(scene, frame);
        if (r.ok() && same && qEnvironmentVariableIntValue("SPEEDYNOTE_GPU_GOLDEN_KEEP") == 0) {
            return;
        }
        QString out = qEnvironmentVariable("SPEEDYNOTE_GPU_GOLDEN_OUT");
        if (out.isEmpty()) {
            out = QDir::temp().filePath(QStringLiteral("speedynote-gpu-golden"));
        }
        QDir().mkpath(out);
        const QString base = QDir(out).filePath(QLatin1String(scene));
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
        // Between the colours of paper and line, along one row: no canvas there
        QImage soft = base;
        const QColor canvas(208, 208, 208);
        QPainter(&soft).fillRect(QRect(20, 40, 40, 2), Qt::black);
        QImage softer = soft;
        QPainter(&soft).fillRect(QRect(20, 42, 40, 1), QColor(176, 176, 176));
        QPainter(&softer).fillRect(QRect(20, 42, 40, 1), QColor(196, 196, 196));
        const bool edge = GpuGolden::compare(soft, softer, {paper, canvas}).shapeOk;
        QImage hole = soft;
        QPainter(&hole).fillRect(QRect(20, 42, 40, 2), canvas);
        const bool area = !GpuGolden::compare(soft, hole, {paper, canvas}).shapeOk;
        printf("  %s compare: a soft edge is no canvas, two rows are\n",
               edge && area ? "PASS" : "FAIL");
        const Case cases[] = {
            {"identical", base, true},
            {"other antialiasing", line(100, 1.5, false), true},
            {"half a pixel off", line(100.5, 1.5), true},
            {"thin line missing", blank, false},
            {"3 px off", line(103, 1.5), false},
            {"twice too thick", line(100, 6.0), false},
        };
        bool ok = edge && area;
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
