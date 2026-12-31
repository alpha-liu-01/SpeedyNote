#pragma once

// ============================================================================
// GpuHostTests - DocumentViewport hosting a GPU surface (R3 Task 4.3)
// ============================================================================
//
//   speedynote --test-gpu-host          (needs a window system with OpenGL,
//                                        Vulkan, D3D11 or Metal; Xvfb will do)
//
// What --test-gpu-golden cannot see from offscreen: the surface inside a real
// window.
// ============================================================================

#include "../../core/Document.h"
#include "../../core/DocumentViewport.h"
#include "../../core/Page.h"
#include "../../objects/ObjectPictureTests.h"
#include "../CanvasWorkers.h"
#include "../tools/LassoController.h"
#include "../tools/ObjectSelectController.h"
#include "GpuGoldenCompare.h"
#include "LateStart.h"
#include "CanvasPacer.h"
#include "../CanvasSurface.h"
#include "../../quick/CanvasItem.h"
#include "../../quick/QuickWindow.h"
#include "GpuCanvasRenderer.h"
#include "../../bench/SyntheticInk.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QPainter>
#include <QPdfWriter>
#include <QPointer>
#include <QScreen>
#include <QSemaphore>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QWindow>
#include <QQuickItem>
#include <QQuickWindow>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

class GpuHostTests {
public:
    static bool runAllTests()
    {
        printf("\n=== GPU canvas host (R3) ===\n");
        setvbuf(stdout, nullptr, _IOLBF, 0);  // what was said before a crash, too
        const QByteArray before = qgetenv("SPEEDYNOTE_RENDERER");
        s_failures = 0;
        testLateStart();
        testPacer();
        testSurface();
        testLoading();
        testPdfPan();
        testObjectPan();
        testCoasting();
        testHideAndShow();
        testTextAhead();
        testMemory();
        testLasso();
        testObjectDrag();
        testWriting();
        testTwoViews();
        testZoomedOut();
        testSelection();
        qputenv("SPEEDYNOTE_RENDERER", before);
        printf("%s\n", s_failures ? "=== GPU canvas host: FAILED ===" : "=== GPU canvas host: PASSED ===");
        return s_failures == 0;
    }

private:
    static inline int s_failures = 0;

    static bool check(bool ok, const char* what)
    {
        printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
        fflush(stdout);
        s_failures += ok ? 0 : 1;
        return ok;
    }

    static void pump(int ms = 150)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < ms) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
        }
    }

    static std::unique_ptr<Document> paperDocument()
    {
        auto doc = Document::createNew(QStringLiteral("GpuHost"));
        while (doc->pageCount() < 4) {
            doc->addPage();
        }
        for (int i = 0; i < 4; ++i) {
            doc->page(i)->backgroundType = Page::BackgroundType::None;
            doc->page(i)->backgroundColor = (i % 2) ? QColor(255, 244, 214) : QColor(Qt::white);
        }
        return doc;
    }

    /// Counts the frames a viewport's surface draws from now on.
    static std::shared_ptr<int> countFrames(DocumentViewport& view)
    {
        auto frames = std::make_shared<int>(0);
        view.m_surface->onFrame = [frames, draw = view.m_surface->onFrame](const RenderTarget& t) {
            ++*frames;
            draw(t);
        };
        return frames;
    }

    static QImage surfaceFrame(DocumentViewport& view)
    {
        return view.m_surface->grabFrame();
    }

    static void save(const QImage& image, const char* name)
    {
        const QString out = qEnvironmentVariable("SPEEDYNOTE_GPU_GOLDEN_OUT");
        if (!out.isEmpty() && QDir().mkpath(out)) {
            image.save(QStringLiteral("%1/host_%2.png").arg(out, QLatin1String(name)));
        }
    }

    /// Canvases in a window, as the app has them: next to each other, or like tabs.
    class Shown {
    public:
        explicit Shown(QSize size, bool tabs = false)
            : m_tabs(tabs)
        {
            m_root = new QQuickItem;
            m_root->setParent(m_window.content());
            m_window.setItem(m_root);
            m_root->setSize(size);  // at once: a new document is fitted to what it finds
            QObject::connect(m_root, &QQuickItem::widthChanged, m_root, [this] { arrange(); });
            QObject::connect(m_root, &QQuickItem::heightChanged, m_root, [this] { arrange(); });
            resize(size);
        }
        ~Shown()
        {
            std::vector<QPointer<DocumentViewport>> views;
            for (CanvasItem* item : m_items) {
                views.push_back(&item->viewport());
            }
            delete m_root;
            for (const auto& view : views) {
                if (view) {
                    check(false, "a view goes with its window");
                }
            }
        }

        DocumentViewport* add(Document* doc)
        {
            auto* item = new CanvasItem(m_root);
            item->viewport().setDarkMode(false);
            item->viewport().setDocument(doc);
            item->setVisible(!m_tabs || m_items.empty());
            m_items.push_back(item);
            arrange();
            return &item->viewport();
        }
        void remove(DocumentViewport* view)
        {
            CanvasItem* gone = item(view);
            m_items.erase(std::find(m_items.begin(), m_items.end(), gone));
            delete gone;
            arrange();
        }
        CanvasItem* item(const DocumentViewport* view) const
        {
            return *std::find_if(m_items.begin(), m_items.end(),
                                 [&](CanvasItem* item) { return &item->viewport() == view; });
        }
        /// The tab in front
        void bringUp(const DocumentViewport* view)
        {
            for (CanvasItem* item : m_items) {
                item->setVisible(&item->viewport() == view);
            }
        }
        /// What the window shows of it, whoever draws it.
        QImage grab(const DocumentViewport* view) const
        {
            const QImage all = m_window.content()->grabWindow();
            const qreal dpr = m_window.content()->effectiveDevicePixelRatio();
            const QPointF from = item(view)->mapToScene(QPointF()) * dpr;
            const QPointF to = from + QPointF(view->width(), view->height()) * dpr;
            return all.copy(QRect(from.toPoint(), to.toPoint() - QPoint(1, 1)));
        }
        void resize(QSize size) { m_window.frame()->resize(size); }
        void show() { m_window.show(); }
        void hide() { m_window.hide(); }

    private:
        void arrange()
        {
            const qreal each = m_tabs || m_items.empty()
                ? m_root->width() : std::floor(m_root->width() / qreal(m_items.size()));
            for (size_t i = 0; i < m_items.size(); ++i) {
                m_items[i]->setPosition({m_tabs ? 0.0 : each * qreal(i), 0.0});
                m_items[i]->setSize({each, m_root->height()});
            }
        }

        QuickWindow m_window;
        QQuickItem* m_root = nullptr;
        std::vector<CanvasItem*> m_items;
        bool m_tabs;
    };

    static bool samePicture(const QImage& a, const QImage& b, const DocumentViewport& view)
    {
        // With fractional scaling the last row and column can be part of a
        // pixel.
        const qreal dpr = view.devicePixelRatioF();
        const QRect whole(0, 0, int(view.width() * dpr + 0.001), int(view.height() * dpr + 0.001));
        const GpuGoldenResult r = GpuGolden::compare(
            a.copy(whole), b.copy(whole), {view.m_backgroundColor, QColor(Qt::white), QColor(255, 244, 214)});
        if (!r.ok()) {
            printf("       %s\n", qPrintable(r.summary()));
            save(a, "expected");
            save(b, "actual");
        }
        return r.ok();
    }

    static void testSurface()
    {
        printf(" surface\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        check(requestedCanvasBackend() == CanvasBackend::Gpu, "SPEEDYNOTE_RENDERER selects it");

        const std::unique_ptr<Document> docA = paperDocument();
        const std::unique_ptr<Document> docB = paperDocument();

        Shown window({900, 700}, true);
        auto* a = window.add(docA.get());
        auto* b = window.add(docB.get());
        if (!a->m_surface || !b->m_surface) {
            check(false, "the viewport has a surface");
            return;
        }
        const auto framesA = countFrames(*a);
        const auto framesB = countFrames(*b);
        window.show();
        pump(400);
        if (!a->m_surface) {
            check(false, "the surface renders (it fell back to the CPU)");
            return;
        }
        check(*framesA > 0, "the visible tab renders");
        printf("       %s\n", qPrintable(a->canvasRendererName()));

        // ----- Picture -----
        a->setZoomLevel(0.8);
        a->setPanOffset(QPointF(-100, 700));
        pump();
        const QImage shown = surfaceFrame(*a);
        qputenv("SPEEDYNOTE_RENDERER", "cpu");
        {
            auto* cpu = window.add(docA.get());
            window.bringUp(cpu);
            pump();
            cpu->setZoomLevel(0.8);
            cpu->setPanOffset(QPointF(-100, 700));
            pump();
            check(!cpu->m_surface && samePicture(window.grab(cpu), shown, *cpu),
                  "the window shows the CPU renderer's picture");
            window.bringUp(a);
            window.remove(cpu);
        }
        qputenv("SPEEDYNOTE_RENDERER", "gpu");

        // ----- Frames -----
        pump();
        *framesA = 0;
        pump();
        check(*framesA == 0, "no frames while nothing changes");
        for (int i = 0; i < 5; ++i) {
            a->update();
            a->update(QRect(10, 10, 5, 5));
        }
        pump();
        check(*framesA == 1, "repaint requests are merged into one frame");
        b->update();
        pump();
        check(*framesB == 0, "a hidden tab does not render");

        // ----- Gestures: live frames, no snapshot -----
        a->beginPanGesture();
        a->updatePanGesture(QPointF(35, 120));
        pump(60);
        const QImage during = surfaceFrame(*a);
        const bool live = a->m_gesture.isActive() && a->m_gesture.cachedFrame.isNull();
        a->endPanGesture();
        pump(60);
        check(live && samePicture(surfaceFrame(*a), during, *a),
              "a pan gesture draws live frames that match where it lands");
        const QPointF centre(500, 300);
        a->beginZoomGesture(centre);
        a->updateZoomGesture(1.3, centre + QPointF(12, -9));
        pump(60);
        const QImage pinch = surfaceFrame(*a);
        a->endZoomGesture();
        pump(60);
        check(samePicture(surfaceFrame(*a), pinch, *a), "and so does a pinch");

        // ----- Size, tabs, theme -----
        window.resize({700, 520});
        pump(300);
        check(surfaceFrame(*a).size() == (QSizeF(a->size()) * a->devicePixelRatioF()).toSize(),
              "the surface follows a resize");
        *framesA = 0;
        window.bringUp(b);
        pump();
        a->update();
        pump();
        check(*framesB > 0 && *framesA == 0, "switching tabs moves rendering to the new one");
        b->setDarkMode(true);
        b->setPanOffset(QPointF(-4000, 0));  // clamped: canvas at the left edge
        pump();
        const QImage dark = surfaceFrame(*b);
        check(QColor(dark.pixel(1, dark.height() / 2)) == b->m_backgroundColor,
              "the canvas colour follows dark mode");
        window.remove(a);
        pump(50);
        check(!surfaceFrame(*b).isNull(), "closing a tab leaves the other one working");

        // ----- Failure -----
        b->setDarkMode(false);
        b->setPanOffset(QPointF(-20, -20));
        pump();
        const QImage gpu = surfaceFrame(*b);
        b->m_surface->onFailed(QStringLiteral("a test"));
        pump();
        check(!b->m_surface && samePicture(window.grab(b), gpu, *b),
              "after a GPU failure the CPU renderer takes over");
    }

    /// A pan over pages that are still on disk, with dense ink: no frame loads
    /// or meshes, paper shows meanwhile, and in the end the picture is right.
    static void testLoading()
    {
        printf(" loading\n");
        QTemporaryDir dir;
        const QString bundle = dir.filePath(QStringLiteral("loading.snb"));
        {
            auto doc = Document::createNew(QStringLiteral("GpuHostInk"));
            while (doc->pageCount() < 10) {
                doc->addPage();
            }
            QRandomGenerator rng(4);
            for (int i = 0; i < doc->pageCount(); ++i) {
                doc->page(i)->backgroundType = Page::BackgroundType::None;
                SyntheticInk::fill(doc->page(i), rng, doc->pageSizeAt(i));
                doc->markPageDirty(i);
            }
            check(doc->saveBundle(bundle), "a notebook on disk");
        }
        const std::unique_ptr<Document> doc = Document::loadBundle(bundle);
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({700, 600});
        auto* view = window.add(doc.get());
        if (!view->m_surface) {
            check(false, "the viewport has a surface");
            return;
        }
        auto& ink = static_cast<GpuCanvasRenderer&>(view->m_surface->renderer());
        int framesWithPaper = 0;
        int most = 0;  // pages in memory
        view->m_surface->onFrame = [&, draw = view->m_surface->onFrame](const RenderTarget& t) {
            const auto needsFile = [&] {
                for (const int i : view->visiblePages()) {
                    if (doc->pageNeedsFile(i)) {
                        return true;
                    }
                }
                return false;
            };
            const bool missing = needsFile();
            draw(t);
            framesWithPaper += missing || ink.pendingLayers() > 0 ? 1 : 0;
            most = std::max(most, int(doc->loadedPageIndices().size()));
        };
        window.show();
        const auto settle = [&] {
            QElapsedTimer t;
            t.start();
            do {
                pump(50);
            } while (t.elapsed() < 5000
                     && (!view->m_loader->idle() || ink.pendingLayers() > 0 || ink.isMeshing()));
            pump(50);
        };
        settle();
        check(framesWithPaper > 0, "paper shows until the first page is there");
        // Full by the end of the pan
        ink.setInkBudget(2 * ink.inkBytes());

        const qint64 before = ink.strokesMeshedInFrames();
        const qreal target = view->pagePosition(6).y();
        view->beginPanGesture();
        const qreal step = target * view->m_camera.zoom() / 40;
        for (int i = 0; i < 40; ++i) {
            view->updatePanGesture(QPointF(0, step / view->m_camera.zoom()));
            pump(8);
        }
        view->endPanGesture();
        settle();
        check(ink.strokesMeshedInFrames() == before, "no frame of the pan meshed ink");
        check(doc->isPageLoaded(view->visiblePages().last()) && view->visiblePages().last() >= 6,
              "the pan reached pages that were on disk");
        check(doc->loadedPageIndices().size() <= 8 && most <= 10,
              "and the ones far behind are let go");

        // One page further, which is meshed ahead although the cache is full
        const QPointF back = view->panOffset();
        framesWithPaper = 0;
        const int next = view->visiblePages().last() + 1;
        view->setPanOffset(view->pagePosition(next)
                           + QPointF(0, doc->pageSizeAt(next).height()
                                            - view->height() / view->m_camera.zoom()));
        pump(30);
        if (!check(framesWithPaper == 0 && view->visiblePages().last() == next,
                   "the next page is ready also when the cache is full")) {
            printf("       %d frames with paper, page %d of %d at zoom %.2f in %d x %d\n", framesWithPaper,
                   view->visiblePages().last(), next, view->zoomLevel(), view->width(), view->height());
        }
        view->setPanOffset(back);
        settle();

        // An edit shows at once, also while the layer is being meshed
        const int here = view->pageAtPoint(view->visibleRect().center());
        VectorLayer* layer = doc->page(here)->activeLayer();
        QSemaphore workersHeld;  // or a fast machine is done before it is seen
        const int workers = canvasWorkers().maxThreadCount();
        for (int i = 0; i < workers; ++i) {
            canvasWorkers().start([&workersHeld] { workersHeld.acquire(); });
        }
        ink.releaseResources();
        view->m_surface->requestFrame();
        QElapsedTimer waited;
        waited.start();
        while (!ink.isMeshing() && waited.elapsed() < 2000) {
            pump(1);
        }
        check(ink.isMeshing(), "a layer is being meshed");
        VectorStroke mark;
        mark.color = Qt::red;
        mark.baseThickness = 60;
        const QPointF centre = view->visibleRect().center() - view->pagePosition(here);
        for (int i = 0; i < 5; ++i) {
            StrokePoint pt;
            pt.pos = QPointF(200 + 60 * i, centre.y());
            mark.points.append(pt);
        }
        mark.updateBoundingBox();
        layer->addStroke(mark);
        workersHeld.release(workers);
        const QImage frame = surfaceFrame(*view);
        const QPointF at = view->documentToViewport(view->pagePosition(here)
                                                    + QPointF(320, centre.y()));
        if (!check(frame.pixelColor((at * view->devicePixelRatioF()).toPoint()) == QColor(Qt::red),
                   "a stroke shows in the next frame, also on a layer still being meshed")) {
            printf("       page %d, (%g, %g) in %d x %d\n", here, at.x(), at.y(), view->width(), view->height());
            save(frame, "meshing");
        }
        settle();

        const QImage shown = surfaceFrame(*view);
        GpuCanvasRenderer fresh;
        check(ink.pendingLayers() == 0 && shown == freshFrame(*view, fresh),
              "in the end the picture is the one made all at once");
    }

    /// A pan over PDF pages: each is rendered and on the GPU before it comes
    /// into view, and no frame uploads more than a piece.
    static void testPdfPan()
    {
        printf(" PDF\n");
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("pages.pdf"));
        {
            QPdfWriter writer(path);
            writer.setResolution(72);
            QPainter p(&writer);
            for (int page = 0; page < 8; ++page) {
                if (page > 0) {
                    writer.newPage();
                }
                p.fillRect(QRect(20, 20, 200, 30), QColor::fromHsv(page * 45, 255, 200));
                for (int line = 0; line < 45; ++line) {
                    p.drawText(20, 80 + line * 15,
                               QStringLiteral("Page %1, line %2 of a page of text").arg(page).arg(line));
                }
            }
        }
        const std::unique_ptr<Document> doc =
            Document::createForPdf(QStringLiteral("GpuHostPdf"), path);
        if (!doc || doc->pageCount() != 8) {
            check(false, "a PDF of eight pages");
            return;
        }
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({700, 600});
        auto* view = window.add(doc.get());
        if (!view->m_surface) {
            check(false, "the viewport has a surface");
            return;
        }
        auto& gpu = static_cast<GpuCanvasRenderer&>(view->m_surface->renderer());
        bool panning = false;
        int frames = 0, withPaper = 0;
        int mostIn = 0;
        qint64 most = 0, uploaded = 0;
        view->m_surface->onFrame = [&, draw = view->m_surface->onFrame](const RenderTarget& t) {
            draw(t);
            if (panning) {
                ++frames;
                withPaper += gpu.pendingLayers() > 0 ? 1 : 0;
                if (gpu.pdfUploaded() > most) {
                    most = gpu.pdfUploaded();
                    mostIn = frames;
                }
                uploaded += gpu.pdfUploaded();
            }
        };
        window.show();
        pump(300);
        const auto settle = [&] {
            QElapsedTimer t;
            t.start();
            do {
                pump(100);
            } while (t.elapsed() < 8000
                     && (PdfTileCache::instance().stats().queued > 0
                         || PdfTileCache::instance().stats().inFlight > 0 || gpu.needsFrame()));
        };
        // Tiles of another zoom stay behind, to stand in for the sharp ones
        view->setZoomLevel(1.4);
        view->setPanOffset(view->pagePosition(1));
        settle();
        view->setZoomLevel(1.2);
        view->setPanOffset(QPointF(0, 0));
        settle();

        panning = true;
        view->beginPanGesture();
        const qreal target = view->pagePosition(5).y();
        for (int i = 0; i < 120; ++i) {
            view->updatePanGesture(QPointF(0, target / 120));
            pump(12);
        }
        panning = false;
        view->endPanGesture();
        printf("       %d frames, %d with bare paper, %lld KB uploaded, at most %lld KB in one (%d), "
               "%d x %d at %.2f\n",
               frames, withPaper, (long long)uploaded / 1024, (long long)most / 1024, mostIn,
               view->width(), view->height(), view->devicePixelRatioF());
        check(view->visiblePages().last() >= 5 && uploaded > 3 * (3 << 20),
              "the pan reached pages that were not on the GPU");
        check(most <= GpuCanvasRenderer::pdfPiece(), "no frame of it uploaded more than a piece");
        check(withPaper == 0, "and none showed bare paper");
        settle();
        const QImage shown = surfaceFrame(*view);
        GpuCanvasRenderer fresh;
        check(shown == freshFrame(*view, fresh), "in the end the picture is the one made all at once");

        // At rest nothing goes on: what is ahead must not push itself out
        pump(200);
        const quint64 rendered = PdfTileCache::instance().stats().rendered;
        const auto idle = countFrames(*view);
        pump(300);
        check(*idle == 0 && PdfTileCache::instance().stats().rendered == rendered,
              "and then neither the GPU nor the PDF threads have work");
    }

    /// A pan over pages with images and text boxes that are still on disk: each is
    /// there before its page comes into view, and no frame makes one or uploads
    /// more than a piece.
    static void testObjectPan()
    {
        printf(" objects\n");
        QTemporaryDir dir;
        const QString bundle = dir.filePath(QStringLiteral("objects.snb"));
        {
            auto doc = Document::createNew(QStringLiteral("GpuHostObjects"));
            while (doc->pageCount() < 8) {
                doc->addPage();
            }
            for (int i = 0; i < doc->pageCount(); ++i) {
                Page* page = doc->page(i);
                page->backgroundType = Page::BackgroundType::None;
                QImage picture = ObjectPictureTests::picture(QSize(1600, 1000), false);
                QPainter(&picture).fillRect(0, 0, 100, 100, QColor::fromHsv(i * 45, 255, 200));
                auto image = std::make_unique<ImageObject>();
                image->setPixmap(QPixmap::fromImage(picture));
                image->position = QPointF(40, 40);
                image->size = QSizeF(640, 400);
                page->addObject(std::move(image));
                auto text = std::make_unique<TextBoxObject>();
                for (int line = 0; line < 20; ++line) {
                    text->text += QStringLiteral("%1. A *line* on page %2\n").arg(line + 1).arg(i);
                }
                text->fontSize = 16;
                text->textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
                text->reflowToWidth(600);
                text->position = QPointF(40, 480);
                page->addObject(std::move(text));
                doc->markPageDirty(i);
            }
            check(doc->saveBundle(bundle), "a notebook on disk");
        }
        const std::unique_ptr<Document> doc = Document::loadBundle(bundle);
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({700, 600});
        auto* view = window.add(doc.get());
        if (!view->m_surface) {
            check(false, "the viewport has a surface");
            return;
        }
        auto& gpu = static_cast<GpuCanvasRenderer&>(view->m_surface->renderer());
        bool panning = false;
        int frames = 0, withGaps = 0;
        qint64 most = 0, uploaded = 0;
        view->m_surface->onFrame = [&, draw = view->m_surface->onFrame](const RenderTarget& t) {
            draw(t);
            if (panning) {
                ++frames;
                withGaps += gpu.pendingLayers() > 0 ? 1 : 0;
                most = std::max(most, gpu.picturesUploaded());
                uploaded += gpu.picturesUploaded();
            }
        };
        window.show();
        const auto settle = [&] {
            QElapsedTimer t;
            t.start();
            do {
                pump(100);
            } while (t.elapsed() < 8000
                     && (!view->m_loader->idle() || gpu.pendingLayers() > 0 || gpu.isPainting()
                         || gpu.needsFrame()));
        };
        settle();
        const qint64 made = gpu.picturesMadeInFrames();
        panning = true;
        view->beginPanGesture();
        const qreal target = view->pagePosition(5).y();
        for (int i = 0; i < 200; ++i) {
            view->updatePanGesture(QPointF(0, target / 200));
            pump(12);
        }
        panning = false;
        view->endPanGesture();
        printf("       %d frames, %d with something missing, %lld KB uploaded, at most %lld KB in "
               "one\n",
               frames, withGaps, (long long)uploaded / 1024, (long long)most / 1024);
        check(view->visiblePages().last() >= 5 && uploaded > 3 * (800 * 500 * 4),
              "the pan reached objects that were not on the GPU");
        check(most <= GpuCanvasRenderer::pdfPiece(), "no frame of it uploaded more than a piece");
        check(gpu.picturesMadeInFrames() == made, "none drew one");
        check(withGaps == 0, "and none lacked one");
        settle();
        const QImage shown = surfaceFrame(*view);
        GpuCanvasRenderer fresh;
        check(shown == freshFrame(*view, fresh), "in the end the picture is the one made all at once");
        pump(200);
        const auto idle = countFrames(*view);
        pump(300);
        check(*idle == 0, "and then there is nothing left to do");
    }

    /// The next page has more text boxes than there are threads: all are there before
    /// anything moves, also when frames come only as jobs finish.
    static void testTextAhead()
    {
        printf(" text ahead\n");
        auto doc = paperDocument();
        for (int i = 0; i < 12; ++i) {
            auto text = std::make_unique<TextBoxObject>();
            text->text = QStringLiteral("Box number %1\nwith a second line").arg(i);
            text->fontSize = 14;
            text->textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
            text->reflowToWidth(160);
            text->position = QPointF(40 + 200 * (i % 3), 60 + 150 * (i / 3));
            doc->page(3)->addObject(std::move(text));  // not in view at first
        }
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const int threads = canvasWorkers().maxThreadCount();
        canvasWorkers().setMaxThreadCount(1);
        Shown window({700, 600});
        auto* view = window.add(doc.get());
        window.show();
        pump(300);
        view->setZoomLevel(0.8);
        view->setPanOffset(view->pagePosition(2));
        auto& gpu = static_cast<GpuCanvasRenderer&>(view->m_surface->renderer());
        const auto frames = countFrames(*view);
        int before = -1;
        for (int i = 0; i < 40 && before != *frames; ++i) {  // until nothing goes on
            before = *frames;
            pump(150);
        }
        printf("       %d frames, %lld KB of pictures\n", *frames,
               (long long)gpu.pictureBytes() / 1024);
        const qint64 made = gpu.picturesMadeInFrames();
        int gaps = 0;
        view->m_surface->onFrame = [&, draw = view->m_surface->onFrame](const RenderTarget& t) {
            draw(t);
            gaps += gpu.pendingLayers();
        };
        view->setPanOffset(view->pagePosition(3));
        pump(200);
        check(gaps == 0 && gpu.picturesMadeInFrames() == made,
              "the text of the next page was there before");
        if (gaps > 0 || gpu.picturesMadeInFrames() != made) {
            printf("       %d missing, %lld made in a frame\n", gaps,
                   (long long)(gpu.picturesMadeInFrames() - made));
        }
        canvasWorkers().setMaxThreadCount(threads);
    }

    /// A flicked page: every frame moves it and asks for the next.
    static void testCoasting()
    {
        printf(" coasting\n");
        const std::unique_ptr<Document> doc = paperDocument();
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({700, 600});
        auto* view = window.add(doc.get());
        window.show();
        pump(300);
        if (!view->m_surface) {
            check(false, "the viewport has a surface");
            return;
        }
        QVector<qreal> shown;
        view->m_surface->onFrame = [&, draw = view->m_surface->onFrame](const RenderTarget& t) {
            draw(t);
            shown.append(view->isGestureActive() ? view->m_gesture.view.targetPan.y()
                                                 : view->panOffset().y());
        };
        const QPointF velocity(0, 1.5);
        const qreal way = 184.0 * (1.5 - PanMomentum::MIN_VELOCITY);
        const auto rest = [&] {
            QElapsedTimer t;
            t.start();
            while (view->isGestureActive() && t.elapsed() < 4000) {
                pump(5);
            }
            return t.elapsed();
        };
        const auto fling = [&] {
            view->setZoomLevel(1.0);
            view->setPanOffset(QPointF(0, 200));
            pump();
            shown.clear();
            view->beginPanGesture();
            view->coastPanGesture(velocity);
        };

        fling();
        const qint64 ms = rest();
        bool forward = shown.size() > 5;
        for (int i = 1; i < shown.size(); ++i) {
            forward = forward && shown[i] >= shown[i - 1];
        }
        printf("       %d frames in %lld ms\n", int(shown.size()), (long long)ms);
        check(forward && ms > 500 && ms < 1500, "the page moves on with every frame, for a while");
        check(std::abs(view->panOffset().y() - 200.0 - way) < 0.01, "to where the flick takes it");
        pump();
        shown.clear();
        pump();
        check(shown.isEmpty(), "and then nothing is drawn any more");

        fling();
        pump(100);
        window.hide();
        check(!view->isGestureActive(), "it stops when the view is hidden");
        pump(300);
        window.show();
        pump(300);

        fling();
        pump(100);
        static_cast<GpuCanvasRenderer&>(view->m_surface->renderer()).setFailed();
        rest();
        check(!view->m_surface && std::abs(view->panOffset().y() - 200.0 - way) < 0.01,
              "and goes on if the CPU has to take over");
    }

    /// On Wayland a window that comes back before the compositor is done with its
    /// last frame can end the program ("xdg_surface must not have a buffer at
    /// creation", seen with KWin).
    static void testHideAndShow()
    {
        printf(" hiding and showing at once\n");
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        const std::unique_ptr<Document> doc = paperDocument();
        Shown window({700, 600});
        auto* view = window.add(doc.get());
        window.show();
        pump(300);
        const std::shared_ptr<int> frames = countFrames(*view);
        int alive = 0;
        const int rounds = 24;
        for (int i = 0; i < rounds; ++i) {
            for (int k = 0; k < 8; ++k) {  // frames on their way
                view->setPanOffset(QPointF(-20, 10 + 5 * k));
                pump(8);
            }
            // The window, and a tab
            if (i % 2) {
                window.item(view)->setVisible(false);
                window.item(view)->setVisible(true);
            } else {
                window.hide();
                window.show();
            }
            *frames = 0;
            view->update();
            pump(120);
            alive += *frames > 0;
        }
        check(alive == rounds && view->m_surface, "the canvas is there again each time");
        if (alive != rounds) {
            printf("       %d of %d times\n", alive, rounds);
        }
        pump(100);
        check(!surfaceFrame(*view).isNull(), "and still renders");
    }

    /// What a tab that is not in front keeps, and what happens to a canvas that the
    /// GPU refuses.
    static void testMemory()
    {
        printf(" memory\n");
        auto doc = Document::createNew(QStringLiteral("GpuHostMemory"));
        while (doc->pageCount() < 8) {
            doc->addPage();
        }
        QRandomGenerator rng(4);
        for (int i = 0; i < doc->pageCount(); ++i) {
            doc->page(i)->backgroundType = Page::BackgroundType::None;
            SyntheticInk::fill(doc->page(i), rng, doc->pageSizeAt(i));
            auto image = std::make_unique<ImageObject>();
            image->setPixmap(QPixmap::fromImage(ObjectPictureTests::picture(QSize(800, 500), false)));
            image->position = QPointF(40, 40);
            image->size = QSizeF(640, 400);
            doc->page(i)->addObject(std::move(image));
        }
        const std::unique_ptr<Document> other = paperDocument();
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({700, 600}, true);
        auto* view = window.add(doc.get());
        auto* second = window.add(other.get());
        window.show();
        pump(300);
        auto& gpu = static_cast<GpuCanvasRenderer&>(view->m_surface->renderer());
        const auto held = [&] { return gpu.inkBytes() + gpu.imageBytes(); };
        const auto settle = [&] {
            QElapsedTimer t;
            t.start();
            do {
                pump(60);
            } while (t.elapsed() < 8000 && (gpu.pendingLayers() > 0 || gpu.isMeshing()
                                            || gpu.isPainting() || gpu.needsFrame()));
        };
        for (int page = 0; page < doc->pageCount(); ++page) {
            view->setPanOffset(view->pagePosition(page));
            settle();
        }
        const qint64 before = held();
        window.bringUp(second);
        pump();
        const qint64 hidden = held();
        printf("       %lld KB in front, %lld KB behind another tab\n", (long long)before / 1024,
               (long long)hidden / 1024);
        check(hidden > 0 && hidden < before / 2, "a hidden tab keeps only what it showed");
        int gaps = 0;
        const qint64 meshed = gpu.strokesMeshedInFrames();
        view->m_surface->onFrame = [&, draw = view->m_surface->onFrame](const RenderTarget& t) {
            draw(t);
            gaps += gpu.pendingLayers();
        };
        window.bringUp(view);
        pump();
        check(gaps == 0 && gpu.strokesMeshedInFrames() == meshed,
              "which is there at once when it comes back");

        gpu.setFailed();
        view->update();
        pump(300);
        check(!view->m_surface && second->m_surface,
              "a canvas whose shaders the GPU refuses goes to the CPU");
        const QImage cpu = window.grab(view);
        const QPointF margin = view->documentToViewport(
            view->pagePosition(doc->pageCount() - 1) + QPointF(8, 60)) * view->devicePixelRatioF();
        check(cpu.rect().contains(margin.toPoint())
                  && cpu.pixelColor(margin.toPoint()) == doc->page(doc->pageCount() - 1)->backgroundColor,
              "which draws it");
    }

    /// What the view's surface would show with a renderer that knows nothing yet
    /// and does everything at once.
    static QImage freshFrame(DocumentViewport& view, GpuCanvasRenderer& renderer)
    {
        const auto draw = view.m_surface->onFrame;
        view.m_surface->onFrame = [&](const RenderTarget& target) {
            view.renderFrame(renderer, target, view.rect());
        };
        const QImage frame = surfaceFrame(view);
        view.m_surface->onFrame = draw;
        renderer.releaseResources();
        return frame;
    }

    /// The lasso with a pen: drawn, closed, dragged and put down.
    static void testLasso()
    {
        printf(" lasso\n");
        const std::unique_ptr<Document> doc = paperDocument();
        for (int i = 0; i < 2; ++i) {
            VectorStroke stroke;
            stroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            stroke.color = Qt::black;
            stroke.baseThickness = 6;
            for (int k = 0; k < 20; ++k) {
                StrokePoint p;
                p.pos = QPointF(120 + 8 * k, 120 + 160 * i);
                stroke.points.append(p);
            }
            stroke.updateBoundingBox();
            doc->page(0)->activeLayer()->addStroke(stroke);
        }
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({700, 600});
        auto* view = window.add(doc.get());
        window.show();
        pump(300);
        if (!view->m_surface) {
            check(false, "the viewport has a surface");
            return;
        }
        view->setZoomLevel(1.0);
        view->setPanOffset(QPointF(0, 0));
        view->setCurrentTool(ToolType::Lasso);
        pump();
        LassoController& lasso = *view->m_lassoTool;
        auto& ink = static_cast<GpuCanvasRenderer&>(view->m_surface->renderer());
        const auto pen = [&](PointerEvent::Type type, const QPointF& onPage) {
            PointerEvent pe;
            pe.type = type;
            pe.source = PointerEvent::Stylus;
            pe.viewportPos = view->pageToViewport(0, onPage);
            pe.button = Qt::LeftButton;
            pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
            pe.pressure = 1.0;
            pe.pageHit = view->viewportToPage(pe.viewportPos);
            view->handlePointerEvent(pe);
        };
        /// Pixels within @p of on the page that are clearly of @p colour
        const auto count = [&](const QRectF& of, const QColor& colour) {
            const QImage frame = surfaceFrame(*view);
            const qreal dpr = view->devicePixelRatioF();
            const QPointF from = view->pageToViewport(0, of.topLeft()) * dpr;
            const QRect px = QRectF(from, of.size() * dpr).toRect() & frame.rect();
            int n = 0;
            for (int y = px.top(); y <= px.bottom(); ++y) {
                for (int x = px.left(); x <= px.right(); ++x) {
                    const QColor c = frame.pixelColor(x, y);
                    n += std::abs(c.red() - colour.red()) < 90
                            && std::abs(c.green() - colour.green()) < 90
                            && std::abs(c.blue() - colour.blue()) < 90 ? 1 : 0;
                }
            }
            return n;
        };
        const QColor blue = LassoPathCache::pen().color();
        const QRectF stroke(115, 115, 165, 10), below(115, 175, 165, 10);

        const int black = count(stroke, Qt::black);
        const QPointF corners[] = {{90, 90}, {310, 90}, {310, 150}, {90, 150}, {90, 90}};
        pen(PointerEvent::Press, corners[0]);
        for (int c = 1; c < 5; ++c) {
            for (int i = 1; i <= 8; ++i) {
                pen(PointerEvent::Move, corners[c - 1] + (corners[c] - corners[c - 1]) * i / 8.0);
            }
        }
        pump();
        check(count(QRectF(100, 86, 200, 8), blue) > 100, "its path shows while it is drawn");
        check(lasso.m_lassoPathCache.pixmap().isNull(), "without a picture as large as the view");
        pen(PointerEvent::Release, corners[4]);
        pump();
        check(lasso.hasSelection() && black > 100 && std::abs(count(stroke, Qt::black) - black) <= black / 20,
              "the strokes stay where they were when they are selected");
        check(count(QRectF(100, 86, 200, 8), blue) == 0, "and the path is gone");

        const qint64 meshed = ink.strokesMeshedInFrames();
        pen(PointerEvent::Press, QPointF(200, 120));
        for (int i = 1; i <= 12; ++i) {
            pen(PointerEvent::Move, QPointF(200, 120 + 5 * i));
            pump(10);
        }
        pump();
        check(std::abs(count(below, Qt::black) - black) <= black / 20
                  && count(QRectF(140, 115, 40, 10), Qt::black) == 0,
              "dragged, they move, and leave nothing behind");
        check(ink.strokesMeshedInFrames() == meshed, "no frame of the drag meshed ink");
        check(lasso.m_selectionStrokeCache.isNull() && lasso.m_selectionBackgroundSnapshot.isNull(),
              "nor is there a picture of them");
        pen(PointerEvent::Release, QPointF(200, 180));

        // Taken again, twice, once after they were given another colour
        const QRectF third(115, 205, 165, 10), fourth(115, 235, 165, 10);
        pen(PointerEvent::Press, QPointF(200, 180));
        pump();
        pen(PointerEvent::Move, QPointF(200, 210));
        pump();
        // (half a pixel further at some scales: a row of theirs more or less)
        check(std::abs(count(third, Qt::black) - black) <= black / 7
                  && count(QRectF(140, 175, 40, 10), Qt::black) == 0
                  && ink.strokesMeshedInFrames() == meshed,
              "taken again, they are not meshed again");
        pen(PointerEvent::Release, QPointF(200, 210));
        lasso.recolorSelection(Qt::red);
        pump();
        check(count(third, Qt::red) > black * 0.7, "moved, they can get another colour");
        pen(PointerEvent::Press, QPointF(200, 210));
        pen(PointerEvent::Move, QPointF(200, 240));
        pump();
        // Without the dashes of their box, that are in the middle of them
        check(count(fourth, Qt::red) > black * 0.7 && count(third, Qt::red) == 0
                  && count(QRectF(140, 205, 40, 10), Qt::black) == 0,
              "and a new colour goes with them");
        lasso.recolorSelection(Qt::black);
        pump();
        pen(PointerEvent::Release, QPointF(200, 240));
        lasso.applySelectionTransform();
        pump();
        check(!lasso.hasSelection() && std::abs(count(fourth, Qt::black) - black) <= black / 20
                  && count(QRectF(140, 205, 40, 10), Qt::black) == 0,
              "put down, they are where they were shown");
    }

    /// Objects moved, resized and turned with the pen: always on top, wherever they
    /// are taken, and without a picture made for it.
    static void testObjectDrag()
    {
        printf(" object drag\n");
        const std::unique_ptr<Document> doc = paperDocument();
        const auto add = [&](int page, const QRectF& at, const QColor& colour) {
            QImage picture(400, 300, QImage::Format_RGB32);
            picture.fill(colour);
            auto image = std::make_unique<ImageObject>();
            image->setPixmap(QPixmap::fromImage(picture));
            image->position = at.topLeft();
            image->size = at.size();
            ImageObject* object = image.get();
            doc->page(page)->addObject(std::move(image));
            return object;
        };
        ImageObject* red = add(0, QRectF(100, 60, 200, 150), QColor(200, 0, 0));
        ImageObject* green = add(0, QRectF(350, 60, 200, 150), QColor(0, 160, 0));
        red->zOrder = 1;
        red->maintainAspectRatio = false;
        green->zOrder = 2;
        const QSizeF size = doc->pageSizeAt(0);
        add(1, QRectF(20, 20, size.width() - 40, 500), QColor(0, 0, 200));
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({800, 700});
        auto* view = window.add(doc.get());
        window.show();
        pump(300);
        if (!view->m_surface) {
            check(false, "the viewport has a surface");
            return;
        }
        // The end of the first page and the beginning of the second
        view->setZoomLevel(1.0);
        for (ImageObject* object : {red, green}) {
            object->position.ry() += size.height() - 300;
        }
        const qreal second = view->pagePosition(1).y() - view->pagePosition(0).y();
        const QPointF pan = view->pagePosition(0) + QPointF(0, size.height() - 260);
        view->setPanOffset(pan);
        printf("       in a view of %d x %d\n", view->width(), view->height());
        view->setCurrentTool(ToolType::ObjectSelect);
        pump(300);
        ObjectSelectController& objects = *view->m_objectTool;
        auto& gpu = static_cast<GpuCanvasRenderer&>(view->m_surface->renderer());
        /// @p at: on the first page, also below its end
        const auto pen = [&](PointerEvent::Type type, const QPointF& at) {
            PointerEvent pe;
            pe.type = type;
            pe.source = PointerEvent::Stylus;
            pe.viewportPos = view->pageToViewport(0, at);
            pe.button = Qt::LeftButton;
            pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
            pe.pressure = 1.0;
            pe.pageHit = view->viewportToPage(pe.viewportPos);
            view->handlePointerEvent(pe);
        };
        const auto colourAt = [&](const QPointF& at) {
            const QPointF px = view->pageToViewport(0, at) * view->devicePixelRatioF();
            return surfaceFrame(*view).pixelColor(px.toPoint());
        };
        const auto isRed = [&](const QPointF& at) {
            const QColor c = colourAt(at);
            return c.red() > 180 && c.green() < 30 && c.blue() < 30;
        };
        const auto drag = [&](const QPointF& from, const QPointF& to) {
            for (int i = 1; i <= 12; ++i) {
                pen(PointerEvent::Move, from + (to - from) * i / 12.0);
                pump(10);
            }
            pump();
        };

        const QPointF start = red->position + QPointF(60, 75);
        const QPointF off(100, 75);  // from its corner to its centre
        check(isRed(start), "an object is on its page");
        const qint64 made = gpu.picturesMadeInFrames();
        qint64 uploaded = 0;
        const auto draw = view->m_surface->onFrame;
        view->m_surface->onFrame = [&](const RenderTarget& target) {
            draw(target);
            uploaded += gpu.picturesUploaded();
        };
        pen(PointerEvent::Press, start);
        const QPointF over = green->position - red->position + QPointF(20, 0);
        drag(start, start + over);
        check(isRed(red->position + off) && red->position.x() > 300
                  && !isRed(start - QPointF(30, 0)),
              "dragged, it is over the others");
        const QPointF next(250, second + 100);  // in view also on a small screen
        drag(start + over, next);
        check(isRed(red->position + off) && red->position.y() > second,
              "and over what is on the next page");
        view->setPanOffset(pan + QPointF(0, 340));
        pump();
        check(view->visiblePages().first() == 1 && isRed(red->position + off),
              "also when its own page has left the view");
        view->setPanOffset(pan);
        pump();
        printf("       %d pictures made, %d KB uploaded\n",
               int(gpu.picturesMadeInFrames() - made), int(uploaded / 1024));
        check(gpu.picturesMadeInFrames() == made && uploaded == 0,
              "no frame of it made or uploaded a picture");
        check(objects.m_objectDragBackgroundSnapshot.isNull()
                  && objects.m_dragObjectRenderedCache.isNull(),
              "and none was made for the CPU canvas");
        const QImage held = surfaceFrame(*view);
        const QPointF put = red->position;
        pen(PointerEvent::Release, next);
        pump();
        const QPointF landed = red->position + QPointF(0, second);
        check(doc->page(1)->objectCount() == 2 && (landed - put).manhattanLength() < 1.0
                  && samePicture(held, surfaceFrame(*view), *view),
              "put down on the next page, it is where it was shown");
        view->m_surface->onFrame = draw;

        // Not only the steps that come some time after the last one. Two frames
        // are never that close, so what is shown is the last step in the end.
        QPointF drawnAt;
        QSizeF drawnSize;
        int frames = 0;
        view->m_surface->onFrame = [&](const RenderTarget& target) {
            draw(target);
            drawnAt = red->position;
            drawnSize = red->size;
            ++frames;
        };
        const QPointF from = landed + off;
        pen(PointerEvent::Press, from);
        bool follows = true;
        for (int i = 1; i <= 10; ++i) {
            pen(PointerEvent::Move, from - QPointF(6 * i, 0));
            const int shown = frames;
            for (int k = 0; k < 10 && frames == shown; ++k) {
                pump(1);
            }
            pen(PointerEvent::Move, from - QPointF(6 * i + 3, 0));
            for (int k = 0; k < 50 && drawnAt != red->position; ++k) {
                pump(10);
            }
            follows &= drawnAt == red->position && red->position.x() < put.x() - 6 * i;
        }
        pen(PointerEvent::Release, from - QPointF(63, 0));
        check(follows, "each step is shown");

        // A resize can lay out text, so it does one step per frame, and the last one
        pump();
        const QPointF corner = red->position + QPointF(200, 150 + second);
        pen(PointerEvent::Press, corner);
        check(objects.m_isResizingObject, "its corner resizes it");
        const QSizeF whole = red->size;
        int steps = 0;
        const int before = frames;
        bool ends = true;
        for (int i = 1; i <= 10; ++i) {
            for (int k = 0; k < 8; ++k) {
                const QSizeF last = red->size;
                pen(PointerEvent::Move, corner - QPointF(i, i) * 4 - QPointF(k, k) / 4.0);
                steps += red->size != last ? 1 : 0;
            }
            // Two frames: the first step's, then that of the last
            for (int k = 0; k < 50 && (objects.m_waitingResize || drawnSize != red->size); ++k) {
                pump(10);
            }
            const qreal reach = whole.width() / 2 - 4 * i - 1.75;
            ends &= drawnSize == red->size && std::abs(red->size.width() / 2 - reach) < 0.01;
        }
        check(steps <= frames - before && steps < 40, "with one step per frame");
        check(ends, "of which the last is shown");
        pen(PointerEvent::Move, corner - QPointF(50, 50));
        pen(PointerEvent::Move, corner - QPointF(60, 60));
        pen(PointerEvent::Release, corner - QPointF(60, 60));
        check(std::abs(red->size.width() / 2 - (whole.width() / 2 - 60)) < 0.01,
              "and none is lost when the pen is lifted at once");
        view->m_surface->onFrame = draw;
    }

    /// Two views of one document, each with a surface of its own.
    static void testTwoViews()
    {
        printf(" two views of a document\n");
        const std::unique_ptr<Document> doc = paperDocument();
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({1200, 600});
        DocumentViewport* views[2] = {window.add(doc.get()), window.add(doc.get())};
        window.show();
        pump(300);
        if (!views[0]->m_surface || !views[1]->m_surface) {
            check(false, "the viewports have surfaces");
            return;
        }
        for (DocumentViewport* view : views) {
            view->setZoomLevel(1.0);
            view->setPanOffset(QPointF(0, 0));
        }
        pump();
        const auto isInk = [&](DocumentViewport& view) {
            const QPointF px = view.pageToViewport(0, QPointF(200, 200)) * view.devicePixelRatioF();
            return surfaceFrame(view).pixelColor(px.toPoint()).lightness() < 60;
        };
        check(!isInk(*views[0]) && !isInk(*views[1]), "nothing yet");

        DocumentViewport& first = *views[0];
        first.setCurrentTool(ToolType::Pen);
        first.m_penTool->setPenColor(Qt::black);
        first.m_penTool->setPenThickness(10.0);
        const std::shared_ptr<int> frames = countFrames(*views[1]);
        for (int i = 0; i <= 20; ++i) {
            PointerEvent pe;
            pe.type = i == 0 ? PointerEvent::Press : i == 20 ? PointerEvent::Release : PointerEvent::Move;
            pe.source = PointerEvent::Stylus;
            pe.viewportPos = first.pageToViewport(0, QPointF(100 + 10 * i, 200));
            pe.button = Qt::LeftButton;
            pe.buttons = pe.type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
            pe.pressure = 1.0;
            pe.pageHit = first.viewportToPage(pe.viewportPos);
            first.handlePointerEvent(pe);
        }
        pump();
        check(isInk(first), "a stroke in the first");
        check(*frames > 0 && isInk(*views[1]), "shows in the second, which draws by itself");
        *frames = 0;
        views[1]->undo();
        pump();
        check(!isInk(*views[1]) && !isInk(first), "undone in the second, it is gone from both");
        first.redo();
        pump();
        check(isInk(first) && isInk(*views[1]), "and back in both");
    }

    /// A pen that writes: every frame shows how far it got, and stays cheap.
    static void testWriting()
    {
        printf(" writing\n");
        const std::unique_ptr<Document> doc = paperDocument();
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({700, 600});
        auto* view = window.add(doc.get());
        window.show();
        pump(300);
        if (!view->m_surface) {
            check(false, "the viewport has a surface");
            return;
        }
        view->setZoomLevel(1.0);
        view->setPanOffset(QPointF(0, 0));
        view->setCurrentTool(ToolType::Pen);
        view->m_penTool->setPenColor(Qt::black);
        view->m_penTool->setPenThickness(8.0);
        pump();
        auto& gpu = static_cast<GpuCanvasRenderer&>(view->m_surface->renderer());
        const auto pen = [&](PointerEvent::Type type, const QPointF& onPage) {
            PointerEvent pe;
            pe.type = type;
            pe.source = PointerEvent::Stylus;
            pe.viewportPos = view->pageToViewport(0, onPage);
            pe.button = Qt::LeftButton;
            pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
            pe.pressure = 1.0;
            pe.pageHit = view->viewportToPage(pe.viewportPos);
            view->handlePointerEvent(pe);
        };
        const auto place = [](int i) { return QPointF(60 + i, 200 + 80 * std::sin(i * 0.05)); };
        const auto isInk = [&](const QImage& frame, const QPointF& onPage) {
            const QPointF px = view->pageToViewport(0, onPage) * view->devicePixelRatioF();
            return frame.pixelColor(px.toPoint()).lightness() < 60;
        };

        qint64 most = 0;
        const auto frames = std::make_shared<int>(0);
        const auto draw = view->m_surface->onFrame;
        view->m_surface->onFrame = [&, frames](const RenderTarget& target) {
            draw(target);
            ++*frames;
            most = std::max(most, gpu.liveUploaded());
        };
        const int before = *frames;
        bool follows = true;
        pen(PointerEvent::Press, place(0));
        for (int i = 2; i <= 500; i += 2) {
            pen(PointerEvent::Move, place(i));
            if (i % 100) {
                pump(2);
                continue;
            }
            const int shown = *frames;
            for (int k = 0; k < 100 && *frames == shown; ++k) {
                pump(5);
            }
            const QImage frame = surfaceFrame(*view);
            follows &= isInk(frame, place(i)) && isInk(frame, place(i / 2)) && isInk(frame, place(4))
                && !isInk(frame, place(i + 20));
        }
        check(follows, "the stroke reaches as far as the pen");
        check(*frames - before > 20, "in frames of its own");
        check(most > 0 && most <= 16'000, "each of which uploads no more than its end");
        check(view->m_penTool->m_liveStroke.isNull(), "without a picture as large as the view");

        const QImage writing = surfaceFrame(*view);
        pen(PointerEvent::Release, place(500));
        pump();
        check(samePicture(writing, surfaceFrame(*view), *view) && gpu.liveUploaded() == 0
                  && doc->page(0)->activeLayer()->strokeCount() == 1,
              "lifting the pen changes nothing on the screen");

        // Without the GPU, in the middle of the next one
        pen(PointerEvent::Press, place(0) + QPointF(0, 200));
        for (int i = 2; i <= 200; i += 2) {
            pen(PointerEvent::Move, place(i) + QPointF(0, 200));
        }
        pump();
        const QImage gone = surfaceFrame(*view);
        view->m_surface->onFrame = draw;
        view->m_surface->onFailed(QStringLiteral("a test"));
        pump(300);
        check(!view->m_surface && samePicture(window.grab(view), gone, *view),
              "after a GPU failure the CPU goes on with the stroke");
        pen(PointerEvent::Release, place(200) + QPointF(0, 200));
    }

    /// An edgeless canvas from disk, zoomed out as far as it goes and panned: how
    /// many tiles that shows, and how many it loads.
    static void testZoomedOut()
    {
        printf(" zoomed out\n");
        constexpr int kSide = 20;
        const qreal tile = Document::EDGELESS_TILE_SIZE;
        QTemporaryDir dir;
        const QString bundle = dir.filePath(QStringLiteral("tiles.snb"));
        {
            auto doc = Document::createNew(QStringLiteral("GpuHostTiles"), Document::Mode::Edgeless);
            for (int i = 0; i < kSide * kSide; ++i) {
                VectorStroke stroke;
                stroke.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                stroke.color = Qt::black;
                stroke.baseThickness = 90;
                for (int k = 0; k < 5; ++k) {
                    StrokePoint p;
                    p.pos = QPointF(300 + 100 * k, 512);
                    stroke.points.append(p);
                }
                stroke.updateBoundingBox();
                doc->getOrCreateTile(i % kSide, i / kSide)->activeLayer()->addStroke(stroke);
            }
            check(doc->saveBundle(bundle), "400 tiles on disk");
        }
        const std::unique_ptr<Document> doc = Document::loadBundle(bundle);
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        Shown window({900, 700});
        auto* view = window.add(doc.get());
        window.show();
        pump(300);
        if (!view->m_surface) {
            check(false, "the viewport has a surface");
            return;
        }
        auto& gpu = static_cast<GpuCanvasRenderer&>(view->m_surface->renderer());
        const auto draw = view->m_surface->onFrame;
        int loaded = 0;
        qreal least = 1.0;  // zoom, as drawn
        view->m_surface->onFrame = [&](const RenderTarget& target) {
            loaded = std::max(loaded, doc->tileCount());
            draw(target);
            least = std::min(least, view->m_gesture.isActive() ? view->m_gesture.view.targetZoom
                                                               : view->m_camera.zoom());
        };
        const auto settle = [&] {
            QElapsedTimer t;
            t.start();
            do {
                pump(40);
            } while (t.elapsed() < 5000
                     && (!view->m_loader->idle() || gpu.pendingLayers() > 0 || gpu.isMeshing()
                         || (view->isMap() && !(view->m_map && view->m_map->m_wanted.isEmpty()))));
            pump(40);
        };
        // Tiles in view, and those of them whose stroke is on the screen
        const auto inView = [&](int* shown) {
            const QRectF seen = view->visibleRect();
            const QImage frame = surfaceFrame(*view);
            int n = 0;
            *shown = 0;
            for (int y = int(std::floor(seen.top() / tile)); y * tile < seen.bottom(); ++y) {
                for (int x = int(std::floor(seen.left() / tile)); x * tile < seen.right(); ++x) {
                    ++n;
                    const QPointF at = view->documentToViewport(QPointF(x + 0.5, y + 0.5) * tile)
                        * view->devicePixelRatioF();
                    const bool there = x >= 0 && y >= 0 && x < kSide && y < kSide;
                    *shown += !frame.rect().contains(at.toPoint()) || !there
                        || frame.pixelColor(at.toPoint()).lightness() < 60 ? 1 : 0;
                }
            }
            return n;
        };

        view->setZoomLevel(1.0);
        view->setPanOffset(QPointF(8.2, 8.3) * tile);
        settle();
        const QPointF centre = QRectF(view->rect()).center();
        const qreal floor = std::max(view->width(), view->height()) / (5.0 * tile);
        int shown = 0, bare = 0, past = 0;
        const auto pinch = [&](qreal to, int steps) {
            const qreal each = std::pow(to / view->zoomLevel(), 1.0 / steps);
            for (int i = 0; i < steps; ++i) {
                view->updateZoomGesture(each, centre);
                pump(8);
                if (least < floor && least > 0.75 * floor) {  // there, all in view is in memory
                    ++past;
                    const QSizeF size = QSizeF(view->size()) / least;
                    const QImage frame = surfaceFrame(*view);
                    const QRectF seen(view->m_lastView.center() - QPointF(size.width(), size.height()) / 2.0, size);
                    bool all = true;
                    for (int y = int(std::ceil(seen.top() / tile)); (y + 1) * tile < seen.bottom(); ++y) {
                        for (int x = int(std::ceil(seen.left() / tile)); (x + 1) * tile < seen.right(); ++x) {
                            const QPointF at = (QPointF(x + 0.5, y + 0.5) * tile - seen.topLeft()) * least * view->devicePixelRatioF();
                            all &= frame.pixelColor(at.toPoint()).lightness() < 110;
                        }
                    }
                    bare += all ? 0 : 1;
                }
            }
        };
        pinch(floor * 0.7, 60);
        printf("       %d of %d frames past the edge without some ink\n", bare, past);
        check(least < 0.75 * floor && past > 2 && bare == 0, "a pinch goes on past five tiles across, and all ink stays");
        const QRectF seen = view->m_lastView;
        view->endZoomGesture();
        settle();
        check((view->visibleRect().center() - seen.center()).manhattanLength() < 2.0,
              "and nothing jumps when it ends");
        pinch(0.001, 40);
        view->endZoomGesture();
        settle();
        const int first = inView(&shown);
        check(std::abs(view->zoomLevel() - view->minZoom()) < 1e-6 && first > 400 && shown == first,
              "until all 400 are in view, all of them drawn");
        check(doc->tileCount() <= ContentResidency::kMostTiles + 3, "without having them in memory");
        view->setZoomLevel(floor * 1.001);
        view->setPanOffset(QPointF(8.2, 8.3) * tile);
        settle();

        // One long pan, without the pause in which distant tiles used to be let go
        int most = 0, blank = 0;
        for (int i = 0; i < 160; ++i) {
            const QPointF way = i < 80 ? QPointF(-0.09, -0.08) : QPointF(0.09, 0.1);
            view->updatePanGesture(way * tile);
            pump(8);
            most = std::max(most, inView(&shown));
            blank += shown < most ? 1 : 0;
        }
        view->endPanGesture();
        settle();
        const int last = inView(&shown);
        check(most <= 36 && shown == last, "nor after a long pan");
        printf("       at most %d tiles in view, %d loaded\n", most, loaded);
        check(loaded > 36 && loaded <= ContentResidency::kMostTiles + 3,  // the readers' last ones
              "tiles are let go while it lasts");

        // Back in: most of them are not needed
        for (int i = 0; i < 40; ++i) {
            view->updateZoomGesture(1.08, centre);
            pump(4);
        }
        view->endZoomGesture();
        settle();
        check(doc->tileCount() <= 36, "zoomed in again, few tiles stay loaded");

        // As far out as there is something
        view->setZoomLevel(0.01);
        window.resize({1300, 800});  // higher: it needs less room, and zooms in a little
        QElapsedTimer drawing;
        drawing.start();
        settle();
        const int wide = inView(&shown);
        printf("       %d of %d drawn, zoom %.4f of %.4f, %d wanted, in %lld ms\n", shown, wide, view->zoomLevel(), view->minZoom(),
               int(view->m_map->m_wanted.size()), static_cast<long long>(drawing.elapsed()));
        check(std::abs(view->zoomLevel() - view->minZoom()) < 1e-6 && shown == wide, "also in a larger window");

        // The CPU canvas, with a picture per tile, stays at two across
        view->m_surface->onFrame = draw;
        view->m_surface->onFailed(QStringLiteral("a test"));
        pump(300);
        check(!view->m_surface && view->isMap() && std::abs(view->nearZoom() - view->width() / (2.0 * tile)) < 1e-6,
              "after a GPU failure the CPU's limit holds");
        view->setZoomLevel(view->nearZoom());
        check(!view->isMap(), "which is two tiles across");
    }

    /// A canvas that only notes when it is asked to do something.
    struct FakeCanvas : CanvasPacer::Canvas {
        int frames = 0;
        int waits = 0;
        bool visible = true;
        double refresh = 1000.0 / 60;  ///< Between refreshes
        std::function<void()> onPaint;
        bool paintFrame() override
        {
            frames += visible ? 1 : 0;
            if (onPaint) {
                onPaint();
            }
            return visible;
        }
        void waitForCompositor() override { ++waits; }
        double refreshMs() const override { return refresh; }
    };

    static void testPacer()
    {
        printf(" pacing canvases with surfaces of their own\n");
        CanvasPacer pacer(true, false);
        FakeCanvas a;
        FakeCanvas b;
        pacer.add(&a);
        pacer.add(&b);
        const auto soon = [] { pump(10); };
        pacer.request(&a);
        pacer.request(&a);
        check(a.frames == 0, "a request waits for what else there is to do");
        soon();
        check(a.frames == 1 && a.waits == 1 && b.frames == 0, "then there is one frame, of that canvas");
        pacer.request(&a);
        pacer.request(&b);
        soon();
        check(a.frames == 1 && b.frames == 1, "each waits for its own last frame only");
        pacer.asked(&a);
        check(a.frames == 2 && b.frames == 1, "and paints when the compositor asks");
        pacer.asked(&a);
        pacer.asked(&b);
        soon();
        check(a.frames == 2 && b.frames == 1 && a.waits == 2, "nothing new, no frame");

        a.onPaint = [&] { pacer.request(&a); };
        pacer.request(&a);
        soon();
        const bool once = a.frames == 3;
        pacer.asked(&a);
        check(once && a.frames == 4, "a frame can ask for the next");
        a.onPaint = nullptr;
        pacer.asked(&a);
        pacer.asked(&a);

        // Hidden: nobody asks any more
        const int frames = a.frames;
        pacer.request(&a);
        soon();
        pacer.request(&a);
        soon();
        const bool waits = a.frames == frames + 1;
        pump(600);
        check(waits && a.frames >= frames + 2, "it does not wait for ever");
        const int late = a.frames;
        pacer.request(&a);
        pacer.asked(&a);  // about the one that was given up
        check(a.frames == late, "an answer that comes after all is not taken for the next one's");
        pacer.asked(&a);
        check(a.frames == late + 1, "which counts");
        pacer.asked(&a);

        a.visible = false;
        const int before = a.waits;
        pacer.request(&a);
        soon();
        a.visible = true;
        pacer.request(&a);
        soon();
        check(a.frames == late + 2 && a.waits == before + 1, "one that can't be seen holds nothing up");

        b.onPaint = [&] { pacer.remove(&a); };
        a.onPaint = [&] { pacer.remove(&b); };
        pacer.asked(&a);
        const int both = a.frames + b.frames;
        pacer.request(&a);
        pacer.request(&b);
        soon();
        check(a.frames + b.frames == both + 1, "one can go while another paints");

        testPacingTwice();
    }

    /// Something moves all the time, and the compositor answers every @p answerMs.
    /// Returns the frames per answer.
    static double pacedFor(CanvasPacer& pacer, FakeCanvas& canvas, int answers, double answerMs)
    {
        const int before = canvas.frames;
        canvas.onPaint = [&] { pacer.request(&canvas); };  // something always moves
        pacer.request(&canvas);
        QElapsedTimer t;
        t.start();
        for (int i = 1; i <= answers; ++i) {
            while (t.nsecsElapsed() / 1.0e6 < i * answerMs) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
            }
            pacer.asked(&canvas);
        }
        canvas.onPaint = nullptr;
        pump(40);
        pacer.asked(&canvas);
        pump(20);
        pacer.asked(&canvas);
        return double(canvas.frames - before) / answers;
    }

    static void testPacingTwice()
    {
        using Rate = CanvasChoice::Rate;
        constexpr double refresh = 1000.0 / 60;
        {
            CanvasPacer pacer(true, false, Rate::Twice);
            FakeCanvas a;
            pacer.add(&a);
            const double rate = pacedFor(pacer, a, 40, refresh);
            const int frames = a.frames;
            pump(100);
            check(rate > 1.7 && rate < 2.3 && a.frames == frames,
                  "twice: two frames per refresh, and none at rest");
            if (rate <= 1.7 || rate >= 2.3) {
                printf("       %.2f\n", rate);
            }
        }
        {
            CanvasPacer pacer(true, false, Rate::Once);
            FakeCanvas a;
            pacer.add(&a);
            pacedFor(pacer, a, DoubleRate::kSteadyFrames + 20, 2.0);
            check(!pacer.paintsTwice(), "once stays once");
        }
        CanvasPacer pacer(true, false, Rate::Auto);
        FakeCanvas a;
        pacer.add(&a);
        const double first = pacedFor(pacer, a, 20, refresh);
        pacedFor(pacer, a, DoubleRate::kSteadyFrames + 20, 2.0);
        const bool on = pacer.paintsTwice();
        const double then = pacedFor(pacer, a, 40, refresh);
        check(first < 1.3 && on && then > 1.7, "automatic: once, and twice when that goes well");
        printf("       %.2f, then %.2f frames per refresh\n", first, then);
        pacedFor(pacer, a, 8, 2.5 * refresh);
        check(!pacer.paintsTwice(), "until the compositor misses refreshes");
        a.refresh = 1000.0 / 144;
        pacedFor(pacer, a, 6 * DoubleRate::kSteadyFrames, 1.0);
        check(!pacer.paintsTwice(), "never on a fast screen");

        // Android: nobody asks
        const auto perRefresh = [&](Rate rate, double hz) {
            CanvasPacer clocked(true, true, rate, false);
            FakeCanvas c;
            c.refresh = 1000.0 / hz;
            clocked.add(&c);
            c.onPaint = [&] { clocked.request(&c); };
            clocked.request(&c);
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 600) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
            }
            return c.waits > 0 ? -1.0 : c.frames * c.refresh / (t.nsecsElapsed() / 1.0e6);
        };
        const auto near = [](double value, double wanted) { return qAbs(value - wanted) < 0.2 * wanted; };
        const double rates[] = {perRefresh(Rate::Once, 60), perRefresh(Rate::Twice, 60),
                                perRefresh(Rate::Auto, 60), perRefresh(Rate::Auto, 120)};
        check(near(rates[0], 1) && near(rates[1], 2) && near(rates[2], 2) && near(rates[3], 1),
              "without a compositor that asks, a clock keeps the rate");
        printf("       once %.2f, twice %.2f, automatic %.2f, at 120 Hz %.2f\n", rates[0], rates[1],
               rates[2], rates[3]);
    }

    static void testLateStart()
    {
        printf(" later start\n");
        const auto run = [](LateStart& l, int frames, double refresh, double elapsed) {
            for (int i = 0; i < frames; ++i) {
                l.frameShown(elapsed, refresh);
            }
        };
        constexpr int steady = LateStart::kSteadyFrames;
        const double hz60 = 1000.0 / 60;
        LateStart l;
        run(l, steady - 1, hz60, hz60);
        const bool early = l.waitMs() == 0;
        run(l, 1, hz60, hz60);
        check(early && l.waitMs() == 1, "the wait grows after a while without a miss");
        run(l, 20 * steady, hz60, hz60);
        check(l.waitMs() == LateStart::kMaxWaitMs, "up to its limit");
        run(l, 1, 1000.0 / 144, 1000.0 / 144);
        check(l.waitMs() == 2, "which is lower on a fast screen");
        run(l, 1, hz60, 2 * hz60);
        check(l.waitMs() == 0, "a miss ends it");
        run(l, 5, hz60, 2 * hz60);  // the same stall
        run(l, 2 * steady - 1, hz60, hz60);
        const bool longer = l.waitMs() == 0;
        run(l, 1, hz60, hz60);
        check(longer && l.waitMs() == 1, "and the next try takes twice as long");

        // As on a tablet whose every gesture starts with missed frames
        LateStart slow;
        int waited = 0;
        for (int gesture = 0; gesture < 200; ++gesture) {
            run(slow, 6, hz60, 2 * hz60);
            run(slow, 3 * steady, hz60, hz60);
            waited += gesture >= 2 && slow.waitMs() > 0;
        }
        check(waited == 0, "a device that keeps missing frames stops trying");

        // Twice per refresh
        constexpr int tries = DoubleRate::kSteadyFrames;
        const auto refreshes = [](DoubleRate& r, int count, int missEvery = 0) {
            int twice = 0;
            for (int i = 1; i <= count; ++i) {
                r.refreshed(missEvery && i % missEvery == 0);
                twice += r.on() ? 1 : 0;
            }
            return twice;
        };
        DoubleRate d;
        refreshes(d, tries - 1);
        const bool soon = d.on();
        refreshes(d, 1);
        check(!soon && d.on(), "two frames per refresh after a while without a miss");
        check(refreshes(d, 2000, 50) == 2000, "now and then a miss does no harm");
        refreshes(d, 100);
        refreshes(d, 4, 2);
        const bool two = d.on();
        refreshes(d, 2, 2);
        check(two && !d.on(), "three close together end it");
        refreshes(d, 4 * tries - 1);
        const bool sooner = d.on();
        refreshes(d, 1);
        check(!sooner && d.on(), "and the next try takes longer");
        // As on a slow GPU: fine as long as there is one frame, every other refresh
        // missed as soon as there are two. Ten minutes of movement.
        DoubleRate acer;
        int bad = 0;
        for (int i = 0; i < 36000; ++i) {
            bad += acer.on() ? 1 : 0;
            acer.refreshed(acer.on() && i % 2 == 0);
        }
        check(bad > 0 && bad < 80, "a device without the time for it hardly notices the tries");
        printf("       %d of 36000 refreshes\n", bad);

        // Windows
        WaitAfterFrame w;
        w.painted(0.5);
        check(w.waitMs(hz60) == 10 && w.waitMs(1000.0 / 144) == 2,
              "after a quick frame painting waits, less on a fast screen");
        w.painted(9.0);
        const int busy = w.waitMs(hz60);
        w.painted(40.0);
        const int late = w.waitMs(hz60);
        for (int i = 0; i < 120; ++i) {
            w.painted(0.5);
        }
        check(busy == 3 && late == 0 && w.waitMs(hz60) == 10,
              "after a long one less or not at all, until they are quick again");
        const auto rate = [&](double refresh) {
            FrameCap cap;
            const double period = FrameCap::periodMs(refresh);
            double now = 5000.0;  // the first one after a pause
            const int first = cap.waitMs(now, period);
            int frames = 0;
            for (const double end = now + 1000.0; now < end; ++frames) {
                now += 1.3;  // painting
                now += cap.waitMs(now, period);
            }
            return first == 0 ? frames : -1;
        };
        check(std::abs(rate(hz60) - 120) <= 2 && std::abs(rate(1000.0 / 90) - 180) <= 2,
              "with Direct3D 12, two frames per refresh");
        check(std::abs(rate(1000.0 / 120) - 120) <= 2 && std::abs(rate(1000.0 / 144) - 144) <= 2,
              "but one on a fast screen");
    }

    static void testSelection()
    {
        printf(" selection\n");
        qputenv("SPEEDYNOTE_RENDERER", "");
        check(requestedCanvasBackend() == CanvasBackend::Cpu, "the default is the CPU");
        qputenv("SPEEDYNOTE_RENDERER", "nonsense");
        check(requestedCanvasBackend() == CanvasBackend::Cpu, "an unknown name falls back to it");
        CanvasItem item;
        DocumentViewport& view = item.viewport();
        check(!view.m_surface && view.canvasRendererName().startsWith(QLatin1String("CPU")),
              "which creates no surface");
    }
};
