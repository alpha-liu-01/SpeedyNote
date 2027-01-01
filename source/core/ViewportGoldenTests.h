#pragma once

// ============================================================================
// ViewportGoldenTests - pixel-exact frames of fixed scenes (R1 Task 0.3)
// ============================================================================
//
//   speedynote --test-viewport-golden                      compare
//   SPEEDYNOTE_GEN_GOLDEN=1 speedynote --test-viewport-golden   (re)generate
//
// R1 splits DocumentViewport without any visual change, so every frame must
// stay identical, pixel for pixel. Each scene below is built from synthetic
// content only (strokes, objects, generated PDFs), rendered through grab() and
// compared with tests/viewport/golden/<scene>@<dpr>x.png. Run the suite at
// DPR 1 and again with QT_SCALE_FACTOR=2.
//
// Baselines are machine-specific where text is involved (system fonts). After
// switching machines, regenerate at the same commit before comparing.
// On a mismatch the actual frame and a diff image are written next to the
// temp dir path printed in the log.
// ============================================================================

#include "../viewport/TestCanvas.h"
#include "DocumentViewport.h"
#include "../viewport/tools/LassoController.h"
#include "../viewport/tools/ObjectSelectController.h"
#include "../viewport/tools/PenController.h"
#include "../viewport/tools/HighlighterController.h"
#include "Document.h"
#include "Page.h"
#include "../layers/VectorLayer.h"
#include "../objects/ImageObject.h"
#include "../objects/TextBoxObject.h"
#include "../pdf/PdfTileCache.h"
#include "../pdf/PdfTileTests.h"
#include "../pdf/PdfSearchEngineTests.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QThread>

#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>

class ViewportGoldenTests {
    friend class GpuGoldenTests;  // renders the same scenes with the GPU renderers

public:
    static bool runAllTests()
    {
        printf("\n=== Viewport golden frames (R1) ===\n");
        const bool regenerate = qEnvironmentVariableIntValue("SPEEDYNOTE_GEN_GOLDEN") != 0;
        QTemporaryDir fixtures;
        if (!fixtures.isValid()) {
            printf("FAILED: no temp dir\n");
            return false;
        }
        const QString shapesPdf = fixtures.filePath(QStringLiteral("shapes.pdf"));
        const QString textPdf = fixtures.filePath(QStringLiteral("text.pdf"));
        if (!PdfTileTests::writeSyntheticPdf(shapesPdf)
            || !PdfSearchEngineTests::writeTextPdf(textPdf)) {
            printf("FAILED: could not write the fixture PDFs\n");
            return false;
        }

        const QVector<Scene> scenes = allScenes(shapesPdf, textPdf);

        const QString dir = goldenDir();
        QDir().mkpath(dir);
        bool ok = true;
        int compared = 0;
        int written = 0;
        for (const Scene& scene : scenes) {
            const QImage frame = scene.render();
            if (frame.isNull()) {
                printf("  FAIL %s: could not render the scene\n", scene.name);
                ok = false;
                continue;
            }
            const QString file = QDir(dir).filePath(
                QStringLiteral("%1@%2x.png").arg(QLatin1String(scene.name))
                    .arg(qRound(frame.devicePixelRatio())));
            if (regenerate) {
                ok &= frame.save(file);
                ++written;
                continue;
            }
            const QImage golden(file);
            if (golden.isNull()) {
                printf("  FAIL %s: no baseline %s (run with SPEEDYNOTE_GEN_GOLDEN=1)\n",
                       scene.name, qPrintable(file));
                ok = false;
                continue;
            }
            ++compared;
            ok &= compareFrames(scene.name, frame, golden);
        }
        if (regenerate) {
            printf("  wrote %d baselines to %s\n", written, qPrintable(dir));
        }
        printf("%s (%d compared)\n", ok ? "=== Golden frames: PASSED ===" : "=== Golden frames: FAILED ===",
               compared);
        return ok;
    }

private:
    // The frames were recorded with this
    static inline const QColor kDarkAround{0x4d, 0x4d, 0x4d};

    struct Scene {
        const char* name;
        std::function<QImage()> render;
    };

    static QVector<Scene> allScenes(const QString& shapesPdf, const QString& textPdf)
    {
        return {
            {"paged_light", [] { return pagedScene(false, PageLayout::column(), 1.0); }},
            {"paged_dark", [] { return pagedScene(true, PageLayout::column(), 1.0); }},
            {"two_column_zoomed_out", [] { return pagedScene(false, PageLayout::twoColumns(), 0.4); }},
            {"pdf_light", [=] { return pdfScene(shapesPdf, false); }},
            {"pdf_dark", [=] { return pdfScene(shapesPdf, true); }},
            {"edgeless", [] { return edgelessScene(); }},
            {"lasso_selection", [] { return lassoScene(); }},
            {"object_selection", [] { return objectSelectionScene(); }},
            {"text_selection", [=] { return textSelectionScene(textPdf); }},
            {"live_stroke", [] { return liveStrokeScene(); }},
            // R1 Phase 3: every overlay and snapshot path the renderer took over
            {"overlays_paged", [] { return pagedOverlaysScene(); }},
            {"overlays_edgeless", [] { return edgelessOverlaysScene(); }},
            {"object_feedback", [] { return objectFeedbackScene(); }},
            {"textbox_selection", [] { return textBoxSelectionScene(); }},
            {"text_adjust", [] { return textAdjustScene(); }},
            {"lasso_zoomed", [] { return lassoZoomedScene(); }},
            {"live_marker", [] { return liveMarkerScene(); }},
            {"gesture_zoom", [] { return gestureScene(true); }},
            {"gesture_pan", [] { return gestureScene(false); }},
            {"selection_transform", [] { return selectionTransformScene(); }},
            {"object_drag", [] { return objectDragScene(false); }},
            {"object_drag_multi", [] { return objectDragScene(true); }},
            {"stroke_shapes", [] { return strokeShapesScene(); }},
            // beta1 8.3: light paper, shown dark
            {"darkened_paged", dark([] { return pagedScene(false, PageLayout::column(), 1.0); })},
            {"darkened_pdf", dark([=] { return pdfScene(shapesPdf, true); })},
            {"darkened_edgeless", dark([] { return edgelessScene(); })},
            {"darkened_lasso", dark([] { return lassoScene(); })},
            {"darkened_live_stroke", dark([] { return liveStrokeScene(); })},
            {"darkened_live_marker", dark([] { return liveMarkerScene(); })},
            {"darkened_transform", dark([] { return selectionTransformScene(); })},
            {"darkened_object_drag", dark([] { return objectDragScene(true); })},
            // F3: the other ways to arrange the pages
            {"layout_cover", [] { return layoutScene({Flow::Down, Across::Two, true}, false, 0.4, 0); }},
            {"layout_two_from_right", [] { return layoutScene({Flow::Down, Across::Two, false}, true, 0.4, 0); }},
            {"layout_row", [] { return layoutScene({Flow::Sideways, Across::One, false}, false, 0.45, 2); }},
            {"layout_row_from_right", [] { return layoutScene({Flow::Sideways, Across::One, false}, true, 0.45, 2); }},
            {"layout_single", [] { return layoutScene({Flow::Single, Across::One, false}, false, 0.5, 1); }},
            {"layout_single_two", [] { return layoutScene({Flow::Single, Across::Two, true}, true, 0.45, 2); }},
            {"layout_turning", [] { return turningScene(false); }},
            {"layout_turning_from_right", [] { return turningScene(true); }},
            // The button for a new page
            {"add_page_down", [] { return addPageScene({Flow::Down, Across::Two, false}, false, false); }},
            {"add_page_row_from_right", [] { return addPageScene({Flow::Sideways, Across::One, false}, true, true); }},
            {"add_page_single", [] { return addPageScene({Flow::Single, Across::One, false}, false, true); }},
            {"laser", [] { return laserScene(); }},
        };
    }

    static QString goldenDir()
    {
        const QString overridden = qEnvironmentVariable("SPEEDYNOTE_GOLDEN_DIR");
        if (!overridden.isEmpty()) {
            return overridden;
        }
#ifdef SPEEDYNOTE_SOURCE_DIR
        return QString::fromUtf8(SPEEDYNOTE_SOURCE_DIR "/tests/viewport/golden");
#else
        return QDir::current().filePath(QStringLiteral("tests/viewport/golden"));
#endif
    }

    static bool compareFrames(const char* name, const QImage& actualIn, const QImage& goldenIn)
    {
        const QImage actual = actualIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const QImage golden = goldenIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (actual.size() != golden.size()) {
            printf("  FAIL %s: size %dx%d, baseline %dx%d\n", name, actual.width(),
                   actual.height(), golden.width(), golden.height());
            return false;
        }
        int differing = 0;
        QRect box;
        QImage diff(actual.size(), QImage::Format_RGB32);
        diff.fill(Qt::black);
        for (int y = 0; y < actual.height(); ++y) {
            const auto* a = reinterpret_cast<const QRgb*>(actual.constScanLine(y));
            const auto* g = reinterpret_cast<const QRgb*>(golden.constScanLine(y));
            auto* d = reinterpret_cast<QRgb*>(diff.scanLine(y));
            for (int x = 0; x < actual.width(); ++x) {
                if (a[x] != g[x]) {
                    ++differing;
                    box |= QRect(x, y, 1, 1);
                    d[x] = qRgb(255, 0, 255);
                } else {
                    d[x] = qRgb(qGray(a[x]) / 3, qGray(a[x]) / 3, qGray(a[x]) / 3);
                }
            }
        }
        if (differing == 0) {
            printf("  PASS %s\n", name);
            return true;
        }
        const QString out = QDir::temp().filePath(QStringLiteral("speedynote-golden"));
        QDir().mkpath(out);
        actualIn.save(QDir(out).filePath(QStringLiteral("%1.actual.png").arg(QLatin1String(name))));
        diff.save(QDir(out).filePath(QStringLiteral("%1.diff.png").arg(QLatin1String(name))));
        printf("  FAIL %s: %d pixels differ in (%d,%d %dx%d); frames in %s\n", name, differing,
               box.x(), box.y(), box.width(), box.height(), qPrintable(out));
        return false;
    }

    // ----- Content builders (deterministic) -----

    static VectorStroke makeStroke(QColor color, qreal thickness, QPointF from, QPointF to,
                                   qreal waveAmplitude = 0.0)
    {
        VectorStroke stroke;
        stroke.color = color;
        stroke.baseThickness = thickness;
        for (int i = 0; i <= 24; ++i) {
            const qreal t = i / 24.0;
            StrokePoint pt;
            pt.pos = from + (to - from) * t + QPointF(0, waveAmplitude * std::sin(t * 6.2832));
            pt.pressure = 0.6 + 0.4 * std::sin(t * 3.1416);
            stroke.points.append(pt);
        }
        stroke.updateBoundingBox();
        return stroke;
    }

    static QPixmap testPixmap()
    {
        QPixmap pixmap(80, 60);
        pixmap.fill(Qt::white);
        QPainter p(&pixmap);
        p.fillRect(0, 0, 40, 30, QColor(200, 40, 40));
        p.fillRect(40, 30, 40, 30, QColor(40, 80, 200));
        p.end();
        return pixmap;
    }

    static void decoratePage(Page* page, int index)
    {
        page->backgroundType = (index % 2 == 0) ? Page::BackgroundType::Lines
                                                : Page::BackgroundType::Grid;
        VectorLayer* layer = page->activeLayer();
        layer->addStroke(makeStroke(Qt::black, 3.0, QPointF(80, 120), QPointF(520, 140), 18));
        layer->addStroke(makeStroke(QColor(255, 210, 0, 128), 18.0, QPointF(90, 220),
                                    QPointF(480, 220)));  // translucent marker
        layer->addStroke(makeStroke(QColor(200, 30, 30), 5.0, QPointF(120, 300), QPointF(300, 420),
                                    25));
        auto image = std::make_unique<ImageObject>();
        image->setPixmap(testPixmap());
        image->position = QPointF(420, 320);
        image->size = QSizeF(160, 120);
        page->addObject(std::move(image));
        auto box = std::make_unique<TextBoxObject>();
        box->text = QStringLiteral("Golden frame %1").arg(index + 1);
        box->position = QPointF(80, 480);
        box->size = QSizeF(320, 60);
        page->addObject(std::move(box));
    }

    /// Of the scenes in dark(): everything that can be darkened is
    static inline bool s_darkPaper = false;

    static void lookFor(DocumentViewport& view, bool dark)
    {
        view.setDarkMode(dark || s_darkPaper);
        view.setPaperDarkModeEnabled(s_darkPaper);
        if (s_darkPaper) {
            view.setPdfDarkModeEnabled(true);
            view.setAroundColor(kDarkAround);
        }
    }

    /// The same scene as it looks in the dark (DarkPaper.h).
    static std::function<QImage()> dark(std::function<QImage()> scene)
    {
        return [scene = std::move(scene)] {
            s_darkPaper = true;
            const QImage image = scene();
            s_darkPaper = false;
            return image;
        };
    }

    struct Fixture {
        std::unique_ptr<Document> doc;
        TestCanvas::Owned view;
    };

    static Fixture pagedFixture(int pages)
    {
        Fixture f;
        f.doc = Document::createNew(QStringLiteral("Golden"));
        while (f.doc->pageCount() < pages) {
            f.doc->addPage();
        }
        for (int i = 0; i < pages; ++i) {
            decoratePage(f.doc->page(i), i);
        }
        f.view = TestCanvas::createOwned();
        TestCanvas::of(f.view)->resize(800, 600);
        lookFor(*f.view, false);
        f.view->setPdfDarkModeEnabled(s_darkPaper);
        f.view->setDocument(f.doc.get());
        TestCanvas::of(f.view)->grab();  // applies the initial fit-to-width zoom
        QCoreApplication::processEvents();
        return f;
    }

    static void frame(DocumentViewport& view, qreal zoom, QPointF pan)
    {
        view.setZoomLevel(zoom);
        view.setPanOffset(pan);
        // Settle deferred work (scroll settle timer, caches) before the shot.
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 400) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(5);
        }
    }

    /// When set, a scene hands its view to this instead of grabbing it.
    static inline std::function<QImage(DocumentViewport&)> s_shot;

    static QImage shot(DocumentViewport& view)
    {
        return s_shot ? s_shot(view) : TestCanvas::of(view).grab().toImage();
    }

    static QImage pagedScene(bool dark, PageLayout layout, qreal zoom)
    {
        Fixture f = pagedFixture(layout == PageLayout::twoColumns() ? 6 : 2);
        f.view->setPageLayout(layout);
        lookFor(*f.view, dark);
        if (dark) f.view->setAroundColor(kDarkAround);
        frame(*f.view, zoom, QPointF(-20, -20));
        return shot(*f.view);
    }

    using Flow = PageLayout::Flow;
    using Across = PageLayout::Across;

    static Fixture arrangedFixture(const PageLayout& layout, bool rightToLeft, qreal zoom, int page)
    {
        Fixture f = pagedFixture(6);
        // Of different sizes, as in a notebook with a PDF
        f.doc->setPageSize(1, QSizeF(1000, 700));
        f.doc->setPageSize(4, QSizeF(600, 900));
        f.view->notifyDocumentStructureChanged();
        f.view->setRightToLeft(rightToLeft);
        f.view->setPageLayout(layout);
        f.view->setZoomLevel(zoom);
        f.view->scrollToPage(page);
        frame(*f.view, zoom, f.view->panOffset());
        return f;
    }

    static QImage layoutScene(const PageLayout& layout, bool rightToLeft, qreal zoom, int page)
    {
        Fixture f = arrangedFixture(layout, rightToLeft, zoom, page);
        return shot(*f.view);
    }

    /// A finger has the page and takes the next one along.
    static QImage addPageScene(const PageLayout& layout, bool rightToLeft, bool dark)
    {
        Fixture f = arrangedFixture(layout, rightToLeft, 0.45, 5);
        lookFor(*f.view, dark);
        if (dark) f.view->setAroundColor(kDarkAround);
        const QPointF button = f.view->viewportToDocument(f.view->addPageButtonRect().center());
        frame(*f.view, 0.45, button - QPointF(f.view->width() * 0.7, f.view->height() * 0.8) / 0.45);
        return shot(*f.view);
    }
    /// Something circled, something underlined, and the pen still down
    static QImage laserScene()
    {
        Fixture f = arrangedFixture({Flow::Down, Across::One, false}, false, 0.6, 1);
        DocumentViewport& view = *f.view;
        view.setCurrentTool(ToolType::Laser);
        const auto draw = [&view](PointerEvent::Type type, QPointF at) {
            PointerEvent pe;
            pe.type = type;
            pe.source = PointerEvent::Stylus;
            pe.viewportPos = at;
            pe.pageHit = view.viewportToPage(at);
            view.handlePointerEvent(pe);
        };
        // Few points, as from a finger that moves fast
        for (int i = 0; i <= 14; ++i) {
            const qreal angle = i * 2.0 * M_PI / 13;
            draw(i == 0 ? PointerEvent::Press : PointerEvent::Move,
                 QPointF(230 + 110 * std::cos(angle), 150 + 70 * std::sin(angle)));
        }
        draw(PointerEvent::Release, QPointF(230, 150));
        draw(PointerEvent::Press, QPointF(420, 120));
        draw(PointerEvent::Release, QPointF(420, 120));
        draw(PointerEvent::Press, QPointF(120, 300));
        for (int i = 1; i <= 12; ++i) {
            draw(PointerEvent::Move, QPointF(120 + 30 * i, 300 + (i % 3) * 4));
        }
        return shot(view);
    }
    static QImage turningScene(bool rightToLeft)
    {
        Fixture f = arrangedFixture({Flow::Single, Across::One, false}, rightToLeft, 0.5, 1);
        DocumentViewport& view = *f.view;
        TestCanvas::of(view).show();
        view.scrollToPage(2);
        frame(view, 0.5, view.panOffset());
        view.beginPanGesture();
        view.letPanTurnPages();
        view.updatePanGesture(QPointF(rightToLeft ? -700 : 700, 0));
        const QImage image = view.m_gesture.isActive() ? shot(view) : QImage();
        view.endPanGesture();
        return image;
    }

    /// Where the shape of a stroke is more than its two edges (StrokeOutline): sharp
    /// turns, a pen that lands or lifts abruptly, turns tighter than the pen is
    /// wide. Opaque and translucent.
    static QImage strokeShapesScene()
    {
        struct P { qreal x, y, pressure; };
        QVector<QVector<P>> shapes{
            {{0, 0, 1}, {70, 0, 1}, {2, 3, 1}},
            {{0, 0, 1}, {15, 60, 1}, {30, 0, 1}, {45, 60, 1}, {60, 0, 1}, {75, 60, 1}},
            {{0, 0, 1}, {1, 0, 0.9}, {3, 0, 0.4}, {10, 0, 0.3}, {40, 2, 0.3}, {70, 0, 0.3}},
            {{0, 0, 0.65}, {50, 2, 0.65}, {57, 3, 0.55}, {54, 2.6, 0.3}, {51, 2, 0.15}},
            {{0, 0, 0.8}, {60, 0, 0.8}, {62, 0, 0.4}, {63, 0, 0.1}},
            {{0, 0, 0.7}},
            {}, {}};
        for (int i = 0; i <= 40; ++i) {
            const qreal a = i * M_PI / 10;
            shapes[6].append({i + 7 * std::sin(a), -7 * std::cos(a), 0.8});
            // Shaky, and always the same
            shapes[7].append({i * 1.8 + 0.6 * std::sin(i * 12.9), 8 * std::sin(i * 0.2) + 0.6 * std::cos(i * 78.2), 1});
        }
        Fixture f = pagedFixture(1);
        Page* page = f.doc->page(0);
        for (int i = 0; i < 16; ++i) {
            VectorStroke stroke;
            stroke.color = i < 8 ? QColor(20, 30, 90) : QColor(180, 30, 60, 110);
            stroke.baseThickness = 18.0;
            for (const P& p : std::as_const(shapes[i % 8])) {
                StrokePoint point;
                point.pos = QPointF(60 + (i % 4) * 125 + p.x, 60 + (i / 4) * 100 + p.y);
                point.pressure = p.pressure;
                stroke.points.append(point);
            }
            stroke.updateBoundingBox();
            page->activeLayer()->addStroke(stroke);
        }
        frame(*f.view, 1.4, QPointF(20, 20));
        return shot(*f.view);
    }

    static bool waitPdfComplete(DocumentViewport& view)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 15000) {
            TestCanvas::of(view).grab();
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            bool complete = true;
            for (int pageIndex : view.visiblePages()) {
                PdfPageRef ref;
                qreal scale = 0.0;
                qreal deviceScale = 0.0;
                QRectF visible;
                if (!view.pdfPlanInputs(view.m_document->page(pageIndex), pageIndex, &ref, &scale,
                                        &visible, &deviceScale)) {
                    complete &= !ref.pending;  // size still being read
                    continue;
                }
                complete &= PdfTileCache::instance()
                                .planPage(view.pdfRequesterId(), ref, scale, view.pdfTileStyle(),
                                          visible, PdfTileCache::RequestPolicy::None)
                                .complete;
            }
            if (complete) {
                return true;
            }
            QThread::msleep(5);
        }
        return false;
    }

    static QImage pdfScene(const QString& pdfPath, bool dark)
    {
        auto doc = Document::createForPdf(QStringLiteral("GoldenPdf"), pdfPath);
        if (!doc) {
            return QImage();
        }
        decoratePage(doc->page(0), 0);
        doc->page(0)->backgroundType = Page::BackgroundType::PDF;  // keep the PDF background
        TestCanvas viewWidget;
        DocumentViewport& view = viewWidget.viewport();
        TestCanvas::of(view).resize(800, 600);
        lookFor(view, dark);
        if (dark) view.setAroundColor(kDarkAround);
        view.setPdfDarkModeEnabled(dark);
        view.setDocument(doc.get());
        TestCanvas::of(view).grab();
        QCoreApplication::processEvents();
        frame(view, 1.5, QPointF(40, 60));
        if (!waitPdfComplete(view)) {
            return QImage();
        }
        frame(view, 1.5, QPointF(40, 60));
        return shot(view);
    }

    static QImage edgelessScene()
    {
        auto doc = Document::createNew(QStringLiteral("GoldenEdgeless"), Document::Mode::Edgeless);
        Page* a = doc->getOrCreateTile(0, 0);
        Page* b = doc->getOrCreateTile(1, 0);
        const qreal tile = Document::EDGELESS_TILE_SIZE;
        a->activeLayer()->addStroke(makeStroke(Qt::black, 4.0, QPointF(tile - 300, 200),
                                               QPointF(tile - 10, 260), 20));
        b->activeLayer()->addStroke(makeStroke(Qt::black, 4.0, QPointF(10, 260), QPointF(300, 200),
                                               20));
        b->activeLayer()->addStroke(makeStroke(QColor(0, 120, 60), 8.0, QPointF(60, 340),
                                               QPointF(260, 420)));
        auto image = std::make_unique<ImageObject>();
        image->setPixmap(testPixmap());
        image->position = QPointF(tile - 260, 380);
        image->size = QSizeF(160, 120);
        a->addObject(std::move(image));
        TestCanvas viewWidget;
        DocumentViewport& view = viewWidget.viewport();
        TestCanvas::of(view).resize(800, 600);
        lookFor(view, false);
        view.setDocument(doc.get());
        TestCanvas::of(view).grab();
        QCoreApplication::processEvents();
        frame(view, 1.0, QPointF(tile - 400, 100));
        return shot(view);
    }

    static PointerEvent pointer(DocumentViewport& view, PointerEvent::Type type, QPointF pos)
    {
        PointerEvent pe;
        pe.type = type;
        pe.source = PointerEvent::Stylus;
        pe.viewportPos = pos;
        pe.button = Qt::LeftButton;
        pe.buttons = (type == PointerEvent::Release) ? Qt::NoButton : Qt::LeftButton;
        pe.pressure = 1.0;
        pe.pageHit = view.viewportToPage(pos);
        return pe;
    }

    static QImage lassoScene()
    {
        Fixture f = pagedFixture(1);
        DocumentViewport& view = *f.view;
        return lassoSelect(view) ? shot(view) : QImage();
    }

    /// Lasso the first two strokes of page 0 at zoom 1.
    static bool lassoSelect(DocumentViewport& view)
    {
        frame(view, 1.0, QPointF(-20, -20));
        view.setCurrentTool(ToolType::Lasso);
        // A loop around the first two strokes (page-local 70..540 x 90..250).
        const QPointF corners[] = {{60, 80}, {560, 80}, {560, 260}, {60, 260}, {60, 80}};
        auto toView = [&](QPointF pageLocal) { return view.pageToViewport(0, pageLocal); };
        view.handlePointerEvent(pointer(view, PointerEvent::Press, toView(corners[0])));
        for (int c = 1; c < 5; ++c) {
            for (int s = 1; s <= 8; ++s) {
                const QPointF p = corners[c - 1] + (corners[c] - corners[c - 1]) * (s / 8.0);
                view.handlePointerEvent(pointer(view, PointerEvent::Move, toView(p)));
            }
        }
        view.handlePointerEvent(pointer(view, PointerEvent::Release, toView(corners[4])));
        frame(view, 1.0, QPointF(-20, -20));
        return view.m_lassoTool->m_lassoSelection.isValid();
    }

    static QImage objectSelectionScene()
    {
        Fixture f = pagedFixture(1);
        frame(*f.view, 1.0, QPointF(-20, -20));
        InsertedObject* image = nullptr;
        for (const auto& obj : f.doc->page(0)->objects) {
            if (obj->type() == QLatin1String("image")) {
                image = obj.get();
            }
        }
        if (!image) {
            return QImage();
        }
        f.view->setCurrentTool(ToolType::ObjectSelect);
        f.view->selectObject(image, false);
        frame(*f.view, 1.0, QPointF(-20, -20));
        return shot(*f.view);
    }

    static QImage textSelectionScene(const QString& textPdf)
    {
        auto doc = Document::createForPdf(QStringLiteral("GoldenText"), textPdf);
        if (!doc) {
            return QImage();
        }
        TestCanvas viewWidget;
        DocumentViewport& view = viewWidget.viewport();
        TestCanvas::of(view).resize(800, 600);
        lookFor(view, false);
        view.setPdfDarkModeEnabled(false);
        view.setDocument(doc.get());
        TestCanvas::of(view).grab();
        QCoreApplication::processEvents();
        frame(view, 1.0, QPointF(0, 0));
        if (!waitPdfComplete(view)) {
            return QImage();
        }
        // "the needle is here" sits at PDF (72, 700) baseline on a 792 pt page:
        // ~92 pt from the top. Notebook pages are 96/72 of the PDF size.
        const qreal k = 96.0 / 72.0;
        const QPointF from = view.pageToViewport(0, QPointF(74 * k, 84 * k));
        const QPointF to = view.pageToViewport(0, QPointF(200 * k, 84 * k));
        view.setCurrentTool(ToolType::Highlighter);
        view.handlePointerEvent(pointer(view, PointerEvent::Press, from));
        for (int s = 1; s <= 10; ++s) {
            view.handlePointerEvent(pointer(view, PointerEvent::Move, from + (to - from) * (s / 10.0)));
        }
        // Shot taken mid-drag: the selection overlay, before any annotation.
        const QImage image = view.m_highlighter->m_textSelection.isValid() ? shot(view) : QImage();
        view.handlePointerEvent(pointer(view, PointerEvent::Release, to));
        return image;
    }

    static QImage liveStrokeScene()
    {
        Fixture f = pagedFixture(1);
        frame(*f.view, 1.0, QPointF(-20, -20));
        DocumentViewport& view = *f.view;
        view.setCurrentTool(ToolType::Pen);
        auto toView = [&](QPointF pageLocal) { return view.pageToViewport(0, pageLocal); };
        view.handlePointerEvent(pointer(view, PointerEvent::Press, toView(QPointF(100, 380))));
        for (int s = 1; s <= 30; ++s) {
            const qreal t = s / 30.0;
            view.handlePointerEvent(pointer(view, PointerEvent::Move,
                                            toView(QPointF(100 + 400 * t,
                                                           380 + 60 * std::sin(t * 6.2832)))));
        }
        // Shot with the stroke still in progress (live-stroke path).
        const QImage image = view.m_penTool->m_isDrawing ? shot(view) : QImage();
        view.handlePointerEvent(pointer(view, PointerEvent::Release, toView(QPointF(500, 380))));
        return image;
    }
    // ----- R1 Phase 3 scenes: overlays and snapshot frames -----

    static InsertedObject* findObject(Page* page, const char* type)
    {
        for (const auto& obj : page->objects) {
            if (obj->type() == QLatin1String(type)) {
                return obj.get();
            }
        }
        return nullptr;
    }

    /// Straight-line preview, lasso path, search highlights (both sources),
    /// eraser cursor and the page-transfer drop indicator on one page.
    static QImage pagedOverlaysScene()
    {
        Fixture f = pagedFixture(1);
        DocumentViewport& view = *f.view;
        frame(view, 1.0, QPointF(-20, -20));
        view.setCurrentTool(ToolType::Eraser);

        view.m_penTool->m_isDrawingStraightLine = true;
        view.m_penTool->m_straightLinePageIndex = 0;
        view.m_penTool->m_straightLineStart = QPointF(100, 560);
        view.m_penTool->m_straightLinePreviewEnd = QPointF(520, 610);

        view.m_lassoTool->m_isDrawingLasso = true;
        view.m_lassoTool->m_lassoSelection.sourcePageIndex = 0;
        view.m_lassoTool->m_lassoPath << QPointF(420, 60) << QPointF(560, 70) << QPointF(600, 160)
                         << QPointF(520, 250) << QPointF(430, 200);

        PdfSearchMatch ocr;
        ocr.source = PdfSearchMatch::Ink;  // page coordinates
        ocr.pageIndex = 0;
        ocr.boundingRect = QRectF(80, 100, 220, 34);
        PdfSearchMatch pdf;
        pdf.source = PdfSearchMatch::PdfText;  // PDF points, scaled to the page
        pdf.pageIndex = 0;
        pdf.boundingRect = QRectF(60, 210, 180, 24);
        view.m_searchMatches = {ocr, pdf};
        view.m_searchMatchPageIndex = 0;
        view.m_currentSearchMatchIndex = 0;

        view.m_pointerInViewport = true;
        view.m_input.setLastPointerPos(QPointF(620, 220));

        const QImage image = shot(view);
        view.m_penTool->m_isDrawingStraightLine = false;
        view.m_lassoTool->m_isDrawingLasso = false;
        return image;
    }

    /// Tile grid, edgeless text selection and search highlights, and the
    /// straight-line preview in document coordinates.
    static QImage edgelessOverlaysScene()
    {
        auto doc = Document::createNew(QStringLiteral("GoldenEdgelessOverlays"),
                                       Document::Mode::Edgeless);
        Page* a = doc->getOrCreateTile(0, 0);
        const qreal tile = Document::EDGELESS_TILE_SIZE;
        a->activeLayer()->addStroke(makeStroke(Qt::black, 4.0, QPointF(tile - 300, 200),
                                               QPointF(tile - 10, 260), 20));
        TestCanvas viewWidget;
        DocumentViewport& view = viewWidget.viewport();
        TestCanvas::of(view).resize(800, 600);
        lookFor(view, false);
        view.setDocument(doc.get());
        TestCanvas::of(view).grab();
        QCoreApplication::processEvents();
        frame(view, 1.0, QPointF(tile - 400, 100));
        view.setCurrentTool(ToolType::Highlighter);

        view.m_showTileBoundaries = true;
        view.m_highlighter->m_textSelection.source = HighlighterController::TextSelection::Source::Ink;
        view.m_highlighter->m_textSelection.highlightRects = {QRectF(tile - 320, 300, 260, 26),
                                               QRectF(tile - 320, 332, 420, 26)};
        useBands(view);
        PdfSearchMatch match;
        match.source = PdfSearchMatch::InkTile;  // tile-local
        match.pageIndex = 0;
        match.tileX = 1;
        match.tileY = 0;
        match.boundingRect = QRectF(40, 420, 200, 30);
        view.m_searchMatches = {match};
        view.m_currentSearchMatchIndex = 0;

        view.m_penTool->m_isDrawingStraightLine = true;
        view.m_penTool->m_straightLineStart = QPointF(tile - 350, 500);
        view.m_penTool->m_straightLinePreviewEnd = QPointF(tile + 250, 560);

        const QImage image = shot(view);
        view.m_penTool->m_isDrawingStraightLine = false;
        return image;
    }

    /// A rotated selected object (rotated handles), a hovered object, the text
    /// box rubber band and the geometry feedback message.
    static QImage objectFeedbackScene()
    {
        Fixture f = pagedFixture(1);
        DocumentViewport& view = *f.view;
        frame(view, 1.0, QPointF(-20, -20));
        InsertedObject* image = findObject(f.doc->page(0), "image");
        InsertedObject* box = findObject(f.doc->page(0), "textbox");
        if (!image || !box) {
            return QImage();
        }
        image->rotation = 30.0;
        view.setCurrentTool(ToolType::ObjectSelect);
        view.selectObject(image, false);
        frame(view, 1.0, QPointF(-20, -20));

        view.m_objectTool->m_hoveredObject = box;
        view.m_objectTool->m_isCreatingTextBox = true;
        view.m_objectTool->m_textBoxCreatePageIndex = 0;
        view.m_objectTool->m_textBoxCreateStartDoc = QPointF(470, 470);
        view.m_input.setLastPointerPos(view.pageToViewport(0, QPointF(720, 560)));
        view.m_objectTool->m_objectGeometryFeedbackText = QStringLiteral("Too small to keep");
        view.m_objectTool->m_objectGeometryFeedbackAnchor = QRectF(300, 300, 120, 60);

        const QImage image2 = shot(view);
        view.m_objectTool->m_isCreatingTextBox = false;
        view.m_objectTool->m_hoveredObject = nullptr;
        return image2;
    }

    /// A selected text box: only its two width handles.
    static QImage textBoxSelectionScene()
    {
        Fixture f = pagedFixture(1);
        DocumentViewport& view = *f.view;
        frame(view, 1.0, QPointF(-20, -20));
        InsertedObject* box = findObject(f.doc->page(0), "textbox");
        if (!box) {
            return QImage();
        }
        view.setCurrentTool(ToolType::ObjectSelect);
        view.selectObject(box, false);
        frame(view, 1.0, QPointF(-20, -20));
        return shot(view);
    }

    static void useBands(DocumentViewport& view)
    {
        for (const QRectF& rect : std::as_const(view.m_highlighter->m_textSelection.highlightRects)) {
            view.m_highlighter->m_textSelection.bands.append(QPolygonF(rect));
        }
    }

    /// Text selection in highlight-adjust mode: carets at both ends.
    static QImage textAdjustScene()
    {
        Fixture f = pagedFixture(1);
        DocumentViewport& view = *f.view;
        frame(view, 1.0, QPointF(-20, -20));
        view.setCurrentTool(ToolType::Highlighter);
        view.m_highlighter->m_textSelection.source = HighlighterController::TextSelection::Source::Ink;
        view.m_highlighter->m_textSelection.pageIndex = 0;
        view.m_highlighter->m_textSelection.highlightRects = {QRectF(80, 100, 300, 24),
                                               QRectF(80, 130, 200, 24)};
        useBands(view);
        view.m_highlighter->m_adjustSession.active = true;
        const QImage image = shot(view);
        view.m_highlighter->m_adjustSession.active = false;
        return image;
    }

    /// Lasso selection at zoom 9: too large for the selection cache, so the
    /// selected strokes are drawn directly.
    static QImage lassoZoomedScene()
    {
        Fixture f = pagedFixture(1);
        DocumentViewport& view = *f.view;
        if (!lassoSelect(view)) {
            return QImage();
        }
        frame(view, 9.0, QPointF(80, 100));
        return shot(view);
    }

    /// A marker stroke in progress: translucent, alpha applied at blit time.
    static QImage liveMarkerScene()
    {
        Fixture f = pagedFixture(1);
        frame(*f.view, 1.0, QPointF(-20, -20));
        DocumentViewport& view = *f.view;
        view.setCurrentTool(ToolType::Marker);
        auto toView = [&](QPointF pageLocal) { return view.pageToViewport(0, pageLocal); };
        view.handlePointerEvent(pointer(view, PointerEvent::Press, toView(QPointF(100, 520))));
        for (int s = 1; s <= 30; ++s) {
            const qreal t = s / 30.0;
            view.handlePointerEvent(pointer(view, PointerEvent::Move,
                                            toView(QPointF(100 + 400 * t,
                                                           520 + 50 * std::sin(t * 6.2832)))));
        }
        const QImage image = view.m_penTool->m_isDrawing ? shot(view) : QImage();
        view.handlePointerEvent(pointer(view, PointerEvent::Release, toView(QPointF(500, 520))));
        return image;
    }

    /// Mid-gesture frame: the cached frame scaled (zoom) or shifted (pan).
    static QImage gestureScene(bool zoom)
    {
        Fixture f = pagedFixture(1);
        DocumentViewport& view = *f.view;
        TestCanvas::of(view).show();  // gestures only start on a visible viewport
        frame(view, 1.0, QPointF(-20, -20));
        const QPointF centre(400, 300);
        QImage image;
        if (zoom) {
            view.beginZoomGesture(centre);
            view.updateZoomGesture(1.25, centre);
            image = view.m_gesture.isActive() ? shot(view) : QImage();
            view.endZoomGesture();
        } else {
            view.beginPanGesture();
            view.updatePanGesture(QPointF(40, 60));
            image = view.m_gesture.isActive() ? shot(view) : QImage();
            view.endPanGesture();
        }
        return image;
    }

    /// Lasso selection being transformed: background snapshot plus the
    /// rotated and moved selection cache.
    static QImage selectionTransformScene()
    {
        Fixture f = pagedFixture(1);
        DocumentViewport& view = *f.view;
        if (!lassoSelect(view)) {
            return QImage();
        }
        view.m_lassoTool->m_isTransformingSelection = true;
        view.m_lassoTool->captureSelectionBackground();
        view.m_lassoTool->m_lassoSelection.rotation = 12.0;
        view.m_lassoTool->m_lassoSelection.offset = QPointF(30, 20);
        const QImage image = view.m_lassoTool->m_selectionBackgroundSnapshot.isNull() ? QImage() : shot(view);
        view.m_lassoTool->m_isTransformingSelection = false;
        view.m_lassoTool->m_selectionBackgroundSnapshot = QPixmap();
        return image;
    }

    /// Object drag: background snapshot plus the moved object, from the drag
    /// cache (one object) or drawn directly (several).
    static QImage objectDragScene(bool multi)
    {
        Fixture f = pagedFixture(1);
        DocumentViewport& view = *f.view;
        frame(view, 1.0, QPointF(-20, -20));
        InsertedObject* image = findObject(f.doc->page(0), "image");
        InsertedObject* box = findObject(f.doc->page(0), "textbox");
        if (!image || !box) {
            return QImage();
        }
        view.setCurrentTool(ToolType::ObjectSelect);
        view.selectObject(image, false);
        if (multi) {
            view.selectObject(box, true);
        }
        frame(view, 1.0, QPointF(-20, -20));
        view.m_objectTool->captureObjectDragBackground();
        view.m_objectTool->m_isDraggingObjects = true;
        image->position += QPointF(40, 30);
        if (multi) {
            box->position += QPointF(40, 30);
        }
        const QImage frameImage =
            view.m_objectTool->m_objectDragBackgroundSnapshot.isNull() ? QImage() : shot(view);
        view.m_objectTool->m_isDraggingObjects = false;
        view.m_objectTool->m_objectDragBackgroundSnapshot = QPixmap();
        view.m_objectTool->m_dragObjectRenderedCache = QPixmap();
        return frameImage;
    }
};
