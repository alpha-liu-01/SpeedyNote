#pragma once

// ============================================================================
// CanvasSceneTests - scene, renderer and residency checks (R1 Phase 3)
// ============================================================================
// Run with: speedynote --test-canvas-scene (debug-output builds)
//
// The frames themselves are covered by --test-viewport-golden (byte-exact
// against the pre-split viewport). These cover what a frame cannot show:
// container enumeration, that a scene lets go of everything it refers to,
// and which pages and tiles the residency service keeps.
// ============================================================================

#include "CanvasContainer.h"
#include "ContentResidency.h"
#include "QPainterCanvasRenderer.h"
#include "ViewportCamera.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "tools/PenController.h"
#include "../core/Page.h"
#include "../layers/VectorLayer.h"

#include <QCoreApplication>
#include <QDebug>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>

#include <functional>
#include <memory>
#include <set>

class CanvasSceneTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<bool()> fn; };
        const Test tests[] = {
            {"visible containers: paged", testPagedContainers},
            {"visible containers: edgeless tiles", testEdgelessContainers},
            {"the scene keeps no reference after a frame", testSceneResetAfterFrame},
            {"keep margin by effective scale", testKeepMargin},
            {"resident pages: caches freed outside the window", testResidentSweep},
            {"lazy pages: eviction honours the pin and hooks", testLazyPageEviction},
            {"lazy tiles: eviction honours the pin and hooks", testLazyTileEviction},
            {"overlay items restore the painter state", testOverlayItemIsolation},
        };
        int passed = 0;
        int failed = 0;
        for (const Test& t : tests) {
            s_failures = 0;
            const bool ok = t.fn() && s_failures == 0;
            qDebug().noquote() << (ok ? "  PASS" : "  FAIL") << t.name;
            ok ? ++passed : ++failed;
        }
        qDebug().noquote() << QStringLiteral("=== Results: %1 passed, %2 failed ===")
                                  .arg(passed).arg(failed);
        return failed == 0;
    }

private:
    static inline int s_failures = 0;

    static bool check(bool condition, const QString& what)
    {
        if (!condition) {
            ++s_failures;
            if (s_failures <= 10) {
                qWarning().noquote() << "    check failed:" << what;
            }
        }
        return condition;
    }

    static VectorStroke stroke(QPointF from, QPointF to)
    {
        VectorStroke s;
        s.color = Qt::black;
        s.baseThickness = 3.0;
        for (int i = 0; i <= 8; ++i) {
            StrokePoint pt;
            pt.pos = from + (to - from) * (i / 8.0);
            pt.pressure = 1.0;
            s.points.append(pt);
        }
        s.updateBoundingBox();
        return s;
    }

    /// Paged document of @p pages pages, one stroke each.
    static std::unique_ptr<Document> strokedDoc(int pages)
    {
        auto doc = Document::createNew(QStringLiteral("SceneTest"));
        while (doc->pageCount() < pages) {
            doc->addPage();
        }
        for (int i = 0; i < pages; ++i) {
            doc->page(i)->activeLayer()->addStroke(stroke(QPointF(50, 50), QPointF(400, 300)));
        }
        return doc;
    }

    static bool hasCache(Document& doc, int index)
    {
        Page* page = doc.page(index);
        return page && page->hasLayerCachesAllocated();
    }

    // ----- Containers -----

    static bool testPagedContainers()
    {
        auto doc = Document::createNew(QStringLiteral("Containers"));
        while (doc->pageCount() < 40) {
            doc->addPage();
        }
        for (int i = 0; i < 40; ++i) {
            doc->setPageSize(i, QSizeF(500 + (i % 5) * 90, 400 + (i % 7) * 120));
        }
        ViewportCamera cam;
        cam.setDocument(doc.get());
        cam.setViewportSize(QSizeF(800, 600));
        QVector<CanvasContainer> out;
        for (LayoutMode mode : {LayoutMode::SingleColumn, LayoutMode::TwoColumn}) {
            cam.setLayoutMode(mode);
            for (qreal y : {0.0, 3000.0, 9000.0}) {
                cam.setPan(QPointF(-20, y));
                cam.visibleContainers(out);
                const QVector<int> pages = cam.visiblePages();
                check(out.size() == pages.size(),
                      QStringLiteral("one container per visible page at y=%1").arg(y));
                for (int i = 0; i < qMin(out.size(), pages.size()); ++i) {
                    const CanvasContainer& c = out.at(i);
                    check(c.kind == CanvasContainer::Kind::Page && c.pageIndex == pages.at(i)
                              && c.originDoc == cam.pagePosition(pages.at(i))
                              && c.size == doc->pageSizeAt(pages.at(i)) && !c.content,
                          QStringLiteral("container %1 matches page %2").arg(i).arg(pages.at(i)));
                }
            }
        }
        return true;
    }

    static bool testEdgelessContainers()
    {
        auto doc = Document::createNew(QStringLiteral("Tiles"), Document::Mode::Edgeless);
        ViewportCamera cam;
        cam.setDocument(doc.get());
        cam.setViewportSize(QSizeF(800, 600));
        cam.setPan(QPointF(-300, 900));
        QVector<CanvasContainer> out;
        const QRectF rects[] = {QRectF(), QRectF(-1500, -40, 3000, 900),
                                QRectF(1024, 1024, 1, 1), QRectF(-5000, -5000, 200, 9000)};
        for (const QRectF& r : rects) {
            cam.visibleContainers(out, r);
            const QVector<Document::TileCoord> tiles =
                doc->tilesInRect(r.isNull() ? cam.visibleRect() : r);
            check(out.size() == tiles.size(), QStringLiteral("same tile count for a rect"));
            for (int i = 0; i < qMin(out.size(), tiles.size()); ++i) {
                const CanvasContainer& c = out.at(i);
                const qreal t = Document::EDGELESS_TILE_SIZE;
                check(c.kind == CanvasContainer::Kind::Tile && c.tile == tiles.at(i)
                          && c.originDoc == QPointF(tiles.at(i).first * t, tiles.at(i).second * t)
                          && c.size == QSizeF(t, t),
                      QStringLiteral("tile %1 matches tilesInRect").arg(i));
            }
        }
        return true;
    }

    static bool testSceneResetAfterFrame()
    {
        auto doc = strokedDoc(2);
        DocumentViewport view;
        view.resize(800, 600);
        view.setDocument(doc.get());
        view.grab();
        view.setCurrentTool(ToolType::Pen);

        // A stroke in progress puts the live-stroke pixmap in the scene
        PointerEvent pe;
        pe.source = PointerEvent::Stylus;
        pe.buttons = Qt::LeftButton;
        pe.pressure = 1.0;
        for (int i = 0; i <= 10; ++i) {
            pe.type = (i == 0) ? PointerEvent::Press : PointerEvent::Move;
            pe.viewportPos = view.pageToViewport(0, QPointF(100 + 20 * i, 200));
            pe.pageHit = view.viewportToPage(pe.viewportPos);
            view.handlePointerEvent(pe);
        }
        view.grab();

        const CanvasScene& scene = view.m_scene;
        check(scene.containers.isEmpty() && scene.viewportOverlays.isEmpty()
                  && scene.containerOverlays.isEmpty() && !scene.liveStroke.active()
                  && !scene.snapshot.active(),
              "the scene is empty between frames");
        // Painting into a shared pixmap would deep-copy it on every point
        check(!view.m_penTool->m_liveStroke.isNull() && view.m_penTool->m_liveStroke.pixmap().isDetached(),
              "the live-stroke pixmap is not shared after a frame");

        // A resident document's drawn pages are reported to residency
        check(view.m_residency.m_mayHoldCaches.contains(doc->pageUuidAt(0)),
              "the scene build reports drawn pages of a resident document");

        pe.type = PointerEvent::Release;
        pe.buttons = Qt::NoButton;
        view.handlePointerEvent(pe);
        return true;
    }

    // ----- Residency -----

    static bool testKeepMargin()
    {
        check(ContentResidency::keepMargin(1.0) == 2 && ContentResidency::keepMargin(2.0) == 2,
              "2 up to scale 2");
        check(ContentResidency::keepMargin(2.01) == 1 && ContentResidency::keepMargin(4.0) == 1,
              "1 up to scale 4");
        check(ContentResidency::keepMargin(4.01) == 0 && ContentResidency::keepMargin(20.0) == 0,
              "0 beyond");
        return true;
    }

    static bool testResidentSweep()
    {
        auto doc = strokedDoc(30);
        check(!doc->isLazyLoadEnabled(), "an unsaved document is resident");

        ContentResidency residency;
        const ContentResidency::PageHooks noHooks;

        // Visible 0..1: keep 0..3, preload 0..2
        residency.updatePaged(doc.get(), 0, 1, 1.0, 1.0, noHooks);
        check(hasCache(*doc, 0) && hasCache(*doc, 1) && hasCache(*doc, 2),
              "visible +- 1 preloaded");
        check(!hasCache(*doc, 3) && !hasCache(*doc, 10), "nothing beyond the preload range");

        // Page 10 drawn in passing (a fast scroll): it builds a cache outside
        // any update, and the scene reports it
        residency.noteDisplayed(doc->pageUuidAt(10));
        Page* p10 = doc->page(10);
        p10->layer(0)->ensureStrokeCacheValid(p10->size, 1.0, 1.0);
        check(hasCache(*doc, 10), "drawing built a cache");

        // Visible 20..21: keep 18..23
        residency.updatePaged(doc.get(), 20, 21, 1.0, 1.0, noHooks);
        check(!hasCache(*doc, 0) && !hasCache(*doc, 1) && !hasCache(*doc, 2),
              "the old window's caches are freed");
        check(!hasCache(*doc, 10), "the displayed page's cache is freed too");
        check(hasCache(*doc, 19) && hasCache(*doc, 20) && hasCache(*doc, 22),
              "the new window is preloaded");
        check(residency.m_mayHoldCaches.size() <= 6,
              QStringLiteral("tracking is bounded by the window: %1 pages")
                  .arg(residency.m_mayHoldCaches.size()));

        // A tracked page that gets deleted is dropped, not dereferenced
        const QString doomed = doc->pageUuidAt(21);
        doc->removePage(21);
        residency.updatePaged(doc.get(), 20, 20, 1.0, 1.0, noHooks);
        check(!residency.m_mayHoldCaches.contains(doomed), "a deleted page is forgotten");
        return true;
    }

    static bool testLazyPageEviction()
    {
        QTemporaryDir dir;
        auto doc = strokedDoc(12);
        if (!check(doc->saveBundle(dir.filePath(QStringLiteral("lazy.snb"))), "bundle saved")) {
            return false;
        }
        check(doc->isLazyLoadEnabled(), "a saved bundle loads lazily");
        for (int i = 0; i < 12; ++i) {
            doc->page(i);  // everything resident to start with
        }

        std::set<Page*> evicted;
        ContentResidency::PageHooks hooks;
        hooks.isPinned = [](int i) { return i == 9; };
        hooks.willEvict = [&](Page* page) { evicted.insert(page); };
        Page* p5 = doc->page(5);
        Page* p9 = doc->page(9);

        ContentResidency residency;
        residency.updatePaged(doc.get(), 0, 0, 1.0, 1.0, hooks);  // keep 0..2
        check(doc->isPageLoaded(0) && doc->isPageLoaded(2), "the window stays");
        check(!doc->isPageLoaded(3) && !doc->isPageLoaded(11), "outside the window is evicted");
        check(doc->isPageLoaded(9), "the pinned page stays");
        check(evicted.size() == 8 && evicted.count(p5) && !evicted.count(p9),
              QStringLiteral("willEvict ran for exactly the evicted pages (%1)").arg(evicted.size()));
        check(doc->page(5) && doc->page(5)->activeLayer()->strokeCount() == 1,
              "an evicted page reloads with its content");
        return true;
    }

    static bool testLazyTileEviction()
    {
        QTemporaryDir dir;
        auto doc = Document::createNew(QStringLiteral("LazyTiles"), Document::Mode::Edgeless);
        for (int tx : {0, 5, 10}) {
            doc->getOrCreateTile(tx, 0)->activeLayer()->addStroke(
                stroke(QPointF(50, 50), QPointF(400, 300)));
        }
        if (!check(doc->saveBundle(dir.filePath(QStringLiteral("tiles.snb"))), "bundle saved")) {
            return false;
        }
        for (int tx : {0, 5, 10}) {
            doc->getTile(tx, 0);
        }
        Page* t5 = doc->getTile(5, 0);

        std::set<Page*> evicted;
        ContentResidency::TileHooks hooks;
        hooks.isPinned = [](Document::TileCoord c) { return c == Document::TileCoord{10, 0}; };
        hooks.willEvict = [&](Page* tile) {
            evicted.insert(tile);
            return tile == t5;
        };
        ContentResidency residency;
        // Keep margin 2 tiles: tile 5 (x 5120) is outside -2048..2848
        const bool changed =
            residency.evictDistantTiles(doc.get(), QRectF(0, 0, 800, 600), 1.0, 1.0, hooks);
        check(doc->isTileLoaded({0, 0}), "the visible tile stays");
        check(!doc->isTileLoaded({5, 0}), "the distant tile is evicted");
        check(doc->isTileLoaded({10, 0}), "the pinned tile stays");
        check(evicted.size() == 1 && evicted.count(t5), "willEvict ran for the evicted tile only");
        check(changed, "the hook's selection change is reported");
        return true;
    }

    // ----- Renderer -----

    static bool testOverlayItemIsolation()
    {
        QImage image(64, 64, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QPen(Qt::red, 3));
        p.setBrush(Qt::green);
        p.setOpacity(0.5);

        OverlayItem item = Overlay::ellipse(QPointF(32, 32), 10, 10, QPen(Qt::blue, 1),
                                            Qt::yellow, true);
        item.opacity = 0.8;
        item.transform.rotate(30);
        QPainterCanvasRenderer::drawItem(p, item);

        check(!p.testRenderHint(QPainter::Antialiasing), "antialiasing restored");
        check(p.pen().color() == Qt::red && p.pen().widthF() == 3.0, "pen restored");
        check(p.brush().color() == Qt::green, "brush restored");
        check(qFuzzyCompare(p.opacity(), 0.5), "opacity restored");
        check(p.transform().isIdentity(), "transform restored");
        return true;
    }
};
