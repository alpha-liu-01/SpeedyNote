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
// Then it repeats the paper scene with deliberately broken renderers, which
// must fail: a check that cannot fail proves nothing.
//
//   SPEEDYNOTE_GPU_TEST_API=gl|vulkan|d3d11|metal   the graphics API
//   SPEEDYNOTE_GPU_TEST_VALIDATE=1                  Vulkan validation / D3D debug layer
//   SPEEDYNOTE_GPU_GOLDEN_OUT=<dir>                 frames of failures; with
//   SPEEDYNOTE_GPU_GOLDEN_KEEP=1                    of every scene
//   QT_SCALE_FACTOR=2                               another device pixel ratio
//
// R3.4 has the empty and paper-only scenes. The scenes of ViewportGoldenTests
// join in R3.5 as the renderers learn to draw their content.
// ============================================================================

#include "../../core/Document.h"
#include "../../core/DocumentViewport.h"
#include "../../core/Page.h"
#include "GpuGoldenCompare.h"
#include "OffscreenCanvas.h"
#include "RhiMeshRenderer.h"
#ifdef SPEEDYNOTE_CANVAS_PAINTER
#include "CanvasPainterRenderer.h"
#endif

#include <QCoreApplication>
#include <QDir>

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
                              std::make_unique<CanvasPainterRenderer>()});
#endif

        std::vector<Scene> scenes;
        scenes.push_back(emptyScene());
        scenes.push_back(paperScene("paper", 1.0, QPointF(-20, -20)));
        // Fractional edges: exercises the antialiasing of page borders.
        scenes.push_back(paperScene("paper_zoomed_out", 0.37, QPointF(-133.3, -41.7),
                                    LayoutMode::TwoColumn));
        scenes.push_back(edgelessPaperScene());

        bool ok = true;
        // One renderer per backend for all scenes, as in the app: cached
        // resources must survive changing content.
        for (Candidate& c : candidates) {
            for (const Scene& scene : scenes) {
                const GpuGoldenResult r = check(*canvas, c.backend, *c.renderer, scene, c.name);
                printf("  %s %-8s %-18s %s\n", r.ok() ? "PASS" : "FAIL", c.name, scene.name,
                       qPrintable(r.summary()));
                ok &= r.ok();
            }
            const Scene& paper = scenes[1];
            // Each fault must fail the check that is there to catch it.
            struct Broken {
                Fault fault;
                const char* name;
                bool GpuGoldenResult::*caughtBy;
            };
            for (const Broken& b : {Broken{Fault::Shifted, "shifted", &GpuGoldenResult::shapeOk},
                                    Broken{Fault::NoPaper, "no_paper", &GpuGoldenResult::shapeOk},
                                    Broken{Fault::Tinted, "tinted", &GpuGoldenResult::colourOk}}) {
                BrokenRenderer broken(*c.renderer, b.fault);
                const GpuGoldenResult r = check(*canvas, c.backend, broken, paper, nullptr);
                const bool caught = !(r.*b.caughtBy);
                printf("  %s %-8s broken: %-10s %s\n", caught ? "PASS" : "FAIL (not caught)",
                       c.name, b.name, qPrintable(r.summary()));
                ok &= caught;
            }
            c.renderer->releaseResources();
        }
        ok &= comparisonTests();
        printf("%s\n", ok ? "=== GPU golden frames: PASSED ===" : "=== GPU golden frames: FAILED ===");
        return ok;
    }

private:
    struct Candidate {
        const char* name;
        CanvasBackend backend;
        std::unique_ptr<CanvasRenderer> renderer;
    };

    struct Scene {
        const char* name;
        std::unique_ptr<Document> doc;  // outlives the view
        std::unique_ptr<DocumentViewport> view;
        QVector<QColor> paper;          // flat colours besides the canvas
    };

    // ----- Broken on purpose -----

    enum class Fault { Shifted, NoPaper, Tinted };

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

    // ----- Scenes -----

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
        const QImage reference = view.grab().toImage();
        const QImage frame = canvas.render(
            backend, reference.size(), reference.devicePixelRatio(), view.m_backgroundColor,
            [&](const RenderTarget& target) { view.renderFrame(renderer, target, view.rect()); });
        QVector<QColor> flat = scene.paper;
        flat.append(view.m_backgroundColor);
        const GpuGoldenResult r = GpuGolden::compare(reference, frame, flat);
        const bool keep = qEnvironmentVariableIntValue("SPEEDYNOTE_GPU_GOLDEN_KEEP") != 0;
        if (label && (keep || !r.ok())) {
            QString out = qEnvironmentVariable("SPEEDYNOTE_GPU_GOLDEN_OUT");
            if (out.isEmpty()) {
                out = QDir::temp().filePath(QStringLiteral("speedynote-gpu-golden"));
            }
            QDir().mkpath(out);
            const QString base = QDir(out).filePath(
                QStringLiteral("%1.%2").arg(QLatin1String(scene.name), QLatin1String(label)));
            reference.save(base + QStringLiteral(".cpu.png"));
            frame.save(base + QStringLiteral(".gpu.png"));
            r.diff.save(base + QStringLiteral(".diff.png"));
            printf("  frames in %s\n", qPrintable(out));
        }
        return r;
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
