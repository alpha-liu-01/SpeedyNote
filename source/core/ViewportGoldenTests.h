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

#include "DocumentViewport.h"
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

        struct Scene {
            const char* name;
            std::function<QImage()> render;
        };
        const Scene scenes[] = {
            {"paged_light", [] { return pagedScene(false, LayoutMode::SingleColumn, 1.0); }},
            {"paged_dark", [] { return pagedScene(true, LayoutMode::SingleColumn, 1.0); }},
            {"two_column_zoomed_out", [] { return pagedScene(false, LayoutMode::TwoColumn, 0.4); }},
            {"pdf_light", [&] { return pdfScene(shapesPdf, false); }},
            {"pdf_dark", [&] { return pdfScene(shapesPdf, true); }},
            {"edgeless", [] { return edgelessScene(); }},
            {"lasso_selection", [] { return lassoScene(); }},
            {"object_selection", [] { return objectSelectionScene(); }},
            {"text_selection", [&] { return textSelectionScene(textPdf); }},
            {"live_stroke", [] { return liveStrokeScene(); }},
        };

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

    struct Fixture {
        std::unique_ptr<Document> doc;
        std::unique_ptr<DocumentViewport> view;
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
        f.view = std::make_unique<DocumentViewport>();
        f.view->resize(800, 600);
        f.view->setDarkMode(false);
        f.view->setPdfDarkModeEnabled(false);
        f.view->setDocument(f.doc.get());
        f.view->grab();  // applies the initial fit-to-width zoom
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

    static QImage shot(DocumentViewport& view) { return view.grab().toImage(); }

    static QImage pagedScene(bool dark, LayoutMode layout, qreal zoom)
    {
        Fixture f = pagedFixture(layout == LayoutMode::TwoColumn ? 6 : 2);
        f.view->setLayoutMode(layout);
        f.view->setDarkMode(dark);
        frame(*f.view, zoom, QPointF(-20, -20));
        return shot(*f.view);
    }

    static bool waitPdfComplete(DocumentViewport& view)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 15000) {
            view.grab();
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            bool complete = true;
            for (int pageIndex : view.visiblePages()) {
                PdfPageRef ref;
                qreal scale = 0.0;
                qreal deviceScale = 0.0;
                QRectF visible;
                if (!view.pdfPlanInputs(view.m_document->page(pageIndex), pageIndex, &ref, &scale,
                                        &visible, &deviceScale)) {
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
        DocumentViewport view;
        view.resize(800, 600);
        view.setDarkMode(dark);
        view.setPdfDarkModeEnabled(dark);
        view.setDocument(doc.get());
        view.grab();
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
        DocumentViewport view;
        view.resize(800, 600);
        view.setDarkMode(false);
        view.setDocument(doc.get());
        view.grab();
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
        frame(*f.view, 1.0, QPointF(-20, -20));
        DocumentViewport& view = *f.view;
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
        return view.m_lassoSelection.isValid() ? shot(view) : QImage();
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
        DocumentViewport view;
        view.resize(800, 600);
        view.setDarkMode(false);
        view.setPdfDarkModeEnabled(false);
        view.setDocument(doc.get());
        view.grab();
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
        const QImage image = view.m_textSelection.isValid() ? shot(view) : QImage();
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
        const QImage image = view.m_isDrawing ? shot(view) : QImage();
        view.handlePointerEvent(pointer(view, PointerEvent::Release, toView(QPointF(500, 380))));
        return image;
    }
};
