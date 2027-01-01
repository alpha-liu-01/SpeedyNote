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

#include "TestCanvas.h"
#include "CpuCanvas.h"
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
#include <QElapsedTimer>
#include <QFile>

#include "CanvasWorkers.h"

#include <algorithm>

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
            {"without stroke caches the window ignores the zoom", testWindowWithoutCaches},
            {"stroke points read past the JSON parser", testStrokePoints},
            {"adopting a page read elsewhere", testAdoption},
            {"content loads in the background, visible first, bounded", testBackgroundLoading},
            {"pages: a pan that goes on lets go of what it passed", testLongPan},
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
        for (PageLayout mode : {PageLayout::column(), PageLayout::twoColumns()}) {
            cam.setPageLayout(mode);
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
        const CpuCanvas cpu;  // the GPU canvas has no live-stroke pixmap
        auto doc = strokedDoc(2);
        TestCanvas viewWidget;
        DocumentViewport& view = viewWidget.viewport();
        TestCanvas::of(view).resize(800, 600);
        view.setDocument(doc.get());
        TestCanvas::of(view).grab();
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
        TestCanvas::of(view).grab();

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

        // Visible 0..1: keep 0..3, preload 0..2
        residency.updatePaged(doc.get(), 0, 1, 1.0, 1.0);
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
        residency.updatePaged(doc.get(), 20, 21, 1.0, 1.0);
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
        residency.updatePaged(doc.get(), 20, 20, 1.0, 1.0);
        check(!residency.m_mayHoldCaches.contains(doomed), "a deleted page is forgotten");
        return true;
    }

    /// Another view of the document, which needs one page or tile.
    struct OtherView final : SessionView {
        int page = -1;
        Document::TileCoord tile = {-1000, 0};
        std::set<Page*> gone;

        void documentChanged(const DocumentChange&) override {}
        void historyChanged() override {}
        void inkTextChanged(int) override {}
        void indexRead() override {}
        void finishEditing() override {}
        void objectGoingAway(const QString&) override {}
        void containerGoingAway(Page* container) override { gone.insert(container); }
        bool needsPage(int index) const override { return index == page; }
        bool needsTile(Document::TileCoord coord) const override { return coord == tile; }
    };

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

        const auto session = DocumentSession::of(doc.get());
        OtherView other;
        other.page = 9;
        session->addView(&other);
        const std::set<Page*>& evicted = other.gone;
        Page* p5 = doc->page(5);
        Page* p9 = doc->page(9);

        ContentResidency residency;
        residency.updatePaged(doc.get(), 0, 0, 1.0, 1.0);  // keep 0..2
        check(doc->isPageLoaded(0) && doc->isPageLoaded(2), "the window stays");
        check(!doc->isPageLoaded(3) && !doc->isPageLoaded(11), "outside the window is evicted");
        check(doc->isPageLoaded(9), "the page another view needs stays");
        check(evicted.size() == 8 && evicted.count(p5) && !evicted.count(p9),
              QStringLiteral("the views were told of exactly the evicted pages (%1)").arg(evicted.size()));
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

        const auto session = DocumentSession::of(doc.get());
        OtherView other;
        other.tile = {10, 0};
        session->addView(&other);
        const std::set<Page*>& evicted = other.gone;
        ContentResidency residency;
        // Keep margin 2 tiles: tile 5 (x 5120) is outside -2048..2848
        residency.evictDistantTiles(doc.get(), QRectF(0, 0, 800, 600), 1.0, 1.0);
        check(doc->isTileLoaded({0, 0}), "the visible tile stays");
        check(!doc->isTileLoaded({5, 0}), "the distant tile is evicted");
        check(doc->isTileLoaded({10, 0}), "the tile another view needs stays");
        check(evicted.size() == 1 && evicted.count(t5), "the views were told of the evicted tile only");
        return true;
    }

    static bool testWindowWithoutCaches()
    {
        QTemporaryDir dir;
        auto doc = strokedDoc(12);
        check(doc->saveBundle(dir.filePath(QStringLiteral("window.snb"))), "bundle saved");
        ContentResidency residency;
        residency.setUsesStrokeCaches(false);
        residency.updatePaged(doc.get(), 5, 5, 8.0, 2.0);
        QVector<int> loaded = doc->loadedPageIndices();
        std::sort(loaded.begin(), loaded.end());
        check(loaded == QVector<int>({3, 4, 5, 6, 7}), "two pages each side stay at 1600%");
        for (int i : loaded) {
            check(!hasCache(*doc, i), "and none got a stroke cache");
        }
        return true;
    }

    // ----- Loading -----

    /// ContainerFile reads points itself. Whatever the file holds, the result is
    /// what QJsonDocument would have made of it.
    static bool testStrokePoints()
    {
        bool ok = true;
        const auto check = [&](bool condition, const QString& what) {
            if (!condition) {
                printf("  FAIL: %s\n", qPrintable(what));
                ok = false;
            }
        };
        QTemporaryDir dir;
        QDir(dir.path()).mkpath(QStringLiteral("pages"));
        ContainerRequest request;
        request.bundlePath = dir.path();
        request.uuid = QStringLiteral("p");
        const auto read = [&](const QByteArray& json) {
            QFile file(request.pathStem() + QStringLiteral(".json"));
            if (file.open(QIODevice::WriteOnly)) {
                file.write(json);
            }
            file.close();
            return ContainerFile::read(request);
        };
        const auto same = [&](const QByteArray& json, const QString& what, int strokes) {
            const ContainerFile file = read(json);
            const QJsonObject whole = QJsonDocument::fromJson(json).object();
            const QJsonArray layers = whole.value(QStringLiteral("layers")).toArray();
            check(file.status == ContainerFile::Status::Ok && !whole.isEmpty()
                      && int(file.layers.size()) == layers.size(), what + ": read");
            int count = 0;
            for (int l = 0; l < std::min<int>(layers.size(), int(file.layers.size())); ++l) {
                const VectorLayer expected = VectorLayer::fromJson(layers.at(l).toObject());
                const QVector<VectorStroke>& a = expected.strokes();
                const QVector<VectorStroke>& b = file.layers[size_t(l)]->strokes();
                check(a.size() == b.size(), what + ": as many strokes");
                for (int i = 0; i < std::min(a.size(), b.size()); ++i, ++count) {
                    check(a[i].id == b[i].id && a[i].color == b[i].color
                              && a[i].baseThickness == b[i].baseThickness
                              && a[i].boundingBox == b[i].boundingBox, what + ": the stroke");
                    check(std::equal(a[i].points.cbegin(), a[i].points.cend(),
                                     b[i].points.cbegin(), b[i].points.cend(),
                                     [](const StrokePoint& p, const StrokePoint& q) {
                                         return p.pos.x() == q.pos.x() && p.pos.y() == q.pos.y()
                                             && p.pressure == q.pressure
                                             && p.timestamp == q.timestamp;
                                     }), what + ": its points");
                }
            }
            check(count == strokes, what + ": every stroke");
            for (const QString& key : whole.keys()) {
                check(key == QLatin1String("layers") || file.json.value(key) == whole.value(key),
                      what + ": the rest");
            }
        };

        // As saved
        Page page;
        page.addLayer(QStringLiteral("Second"));
        QRandomGenerator rng(5);
        for (int i = 0; i < 60; ++i) {
            VectorStroke stroke;
            stroke.id = QStringLiteral("s%1").arg(i);
            stroke.color = QColor(i, 40, 90, i % 5 ? 255 : 120);
            stroke.baseThickness = 0.5 + rng.bounded(9.0);
            for (int k = 0; k < i; ++k) {
                StrokePoint point;
                point.pos = i % 7 ? QPointF(rng.bounded(2000.0) - 500.0, rng.bounded(1e-5))
                                  : QPointF(k, -k);
                point.pressure = rng.bounded(1.0);
                point.timestamp = i % 3 ? 0 : 1766400000000 + k;
                stroke.points.append(point);
            }
            stroke.updateBoundingBox();
            page.layer(i % 2)->addStroke(stroke);
        }
        const QJsonDocument saved(page.toJson());
        same(saved.toJson(QJsonDocument::Compact), QStringLiteral("a saved page"), 60);
        same(saved.toJson(QJsonDocument::Indented), QStringLiteral("an indented one"), 60);

        // One stroke that is written in some other way, between two that are not
        const QByteArray plain = R"({"id":"a","points":[{"p":1,"x":1,"y":2},{"x":3.5e2,"y":-4E-1}]})";
        for (const char* odd :
             {R"([])", R"([{}])", R"([ {"x":1,"y":2}])", R"([{"x":1,"y":2} ])",
              R"([{"x":"1","y":2}])", R"([{"x":null,"y":2,"p":true}])", R"([{"x":1,"y":2,"z":3}])",
              R"([{"y":2,"x":1,"x":5}])", R"([{"x":1,"y":2},7])", R"([[1,2],[3,4]])", R"("text")",
              R"([{"pos":{"x":1},"points":[{"x":1,"y":2}]}])", R"({})"}) {
            same(R"({"layers":[{"id":"l","strokes":[)" + plain + R"(,{"id":"b","points":)" + odd
                     + "}," + plain + R"(]}],"title":"\"points\":[{\"x\":1}]"})",
                 QLatin1String(odd), 3);
        }
        // Points of something else, in either order
        const QByteArray object = R"("objects":[{"points":[{"x":1,"y":2}],"type":"later"}])";
        const QByteArray layers = R"("layers":[{"id":"l","strokes":[)" + plain + "]}]";
        same("{" + layers + "," + object + "}", QStringLiteral("objects last"), 1);
        same("{" + object + "," + layers + "}", QStringLiteral("objects first"), 1);

        for (const QByteArray& damaged : {QByteArray(R"([{"x":1,"y":2},])"),
                                          QByteArray(R"([{"x":1,"y":2,}])"),
                                          QByteArray(R"([{"x":nan,"y":2}])"),
                                          QByteArray(R"([{"x":1e999,"y":2}])"),
                                          QByteArray(R"([{"x":1,"y":2})")}) {
            check(read(R"({"layers":[{"id":"l","strokes":[{"id":"b","points":)" + damaged
                       + "}]}]}").status == ContainerFile::Status::Broken,
                  QStringLiteral("damaged: ") + QString::fromLatin1(damaged));
        }
        return ok;
    }

    static bool testAdoption()
    {
        using Adoption = Document::Adoption;
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("adopt.snb"));
        auto doc = strokedDoc(4);
        doc->page(1)->activeLayer()->strokes()[0].id = QStringLiteral("one");  // or loading makes one up
        InkLine line;
        line.words = {InkWord{QStringLiteral("quiet"), 0, 50}};
        doc->page(1)->inkText.lines = {line};
        doc->page(1)->inkText.engine = QStringLiteral("1 test");
        doc->markPageDirty(1);
        check(doc->savePageOcr(doc->pageUuidAt(1), doc->page(1)) == false, "no bundle, no sidecar");
        check(doc->saveBundle(path), "bundle saved");
        check(doc->savePageOcr(doc->pageUuidAt(1), doc->page(1)), "sidecar saved");
        const auto evictAll = [&] {
            for (int i = 0; i < doc->pageCount(); ++i) {
                doc->evictPage(i);
            }
        };
        evictAll();
        check(doc->pageNeedsFile(1), "an evicted page needs its file");

        // Like the synchronous load
        ContainerRequest request = doc->pageRequest(1);
        check(doc->adopt(request, ContainerFile::read(request)) == Adoption::Loaded
                  && doc->isPageLoaded(1) && !doc->pageNeedsFile(1), "a page is adopted");
        const QJsonObject adopted = doc->page(1)->toJson();
        check(doc->page(1)->inkText.lines == QVector<InkLine>{line},
              "with what its ink says");
        evictAll();
        const QJsonObject loaded = doc->page(1)->toJson();
        for (const QString& key : loaded.keys()) {
            check(loaded.value(key) == adopted.value(key),
                  QStringLiteral("and equals the one page() loads: %1").arg(key));
        }

        // Never over content in memory, not even an unedited one
        request = doc->pageRequest(1);
        Page* inMemory = doc->page(1);
        check(doc->adopt(request, ContainerFile::read(request)) == Adoption::Outdated
                  && doc->page(1) == inMemory, "a page in memory stays");

        // Read, then loaded, edited, saved and evicted before it is adopted
        evictAll();
        request = doc->pageRequest(1);
        ContainerFile old = ContainerFile::read(request);
        doc->page(1)->activeLayer()->addStroke(stroke(QPointF(10, 10), QPointF(90, 90)));
        doc->markPageDirty(1);
        doc->evictPage(1);
        check(doc->adopt(request, std::move(old)) == Adoption::Outdated && !doc->isPageLoaded(1),
              "an old state is not brought back");
        check(doc->page(1)->activeLayer()->strokeCount() == 2, "the edit is there");

        // Another bundle, a deleted page
        evictAll();
        request = doc->pageRequest(2);
        ContainerFile elsewhere = ContainerFile::read(request);
        check(doc->saveBundle(dir.filePath(QStringLiteral("copy.snb"))), "saved as a copy");
        check(doc->adopt(request, std::move(elsewhere)) == Adoption::Outdated,
              "not from the bundle left behind");
        evictAll();
        request = doc->pageRequest(2);
        ContainerFile deleted = ContainerFile::read(request);
        doc->removePage(2);
        check(doc->adopt(request, std::move(deleted)) == Adoption::Outdated, "nor a deleted page");

        // Files that are missing or broken fail as they do when loaded at once
        ContainerRequest none = doc->pageRequest(1);
        QFile::remove(none.pathStem() + QStringLiteral(".json"));
        check(doc->adopt(none, ContainerFile::read(none)) == Adoption::Failed, "a missing file");
        QFile broken(none.pathStem() + QStringLiteral(".json"));
        check(broken.open(QIODevice::WriteOnly) && broken.write("{\"layers\": [") > 0, "damaged");
        broken.close();
        check(doc->adopt(none, ContainerFile::read(none)) == Adoption::Failed, "a damaged file");
        return true;
    }

    static bool testBackgroundLoading()
    {
        QTemporaryDir dir;
        auto doc = Document::createNew(QStringLiteral("Loading"), Document::Mode::Edgeless);
        for (int ty = 0; ty < 9; ++ty) {
            for (int tx = 0; tx < 9; ++tx) {
                if (tx == 4 && ty == 3) {
                    continue;  // a hole: nothing to load there
                }
                doc->getOrCreateTile(tx, ty)->activeLayer()->addStroke(
                    stroke(QPointF(50, 50), QPointF(400, 300)));
            }
        }
        check(doc->saveBundle(dir.filePath(QStringLiteral("loading.snb"))), "bundle saved");
        for (const Document::TileCoord& c : doc->allLoadedTileCoords()) {
            doc->evictTile(c);
        }

        TestCanvas viewWidget;
        DocumentViewport& view = viewWidget.viewport();
        TestCanvas::of(view).resize(800, 600);
        // As with a GPU surface, which this build may not have
        int arrivals = 0;
        view.m_loader = std::make_unique<ContentLoader>([&] { ++arrivals; });
        view.m_residency.setUsesStrokeCaches(false);
        view.setDocument(doc.get());
        view.m_camera.setZoom(1.0);
        view.m_camera.setPan(QPointF(4200, 4200));  // inside tile (4, 4)

        struct Frame final : CanvasRenderer {
            int pending = 0;
            int shown = 0;
            QVector<const Page*> upcoming;
            void beginFrame(const CanvasScene& s, const RenderTarget&) override
            {
                pending = s.pendingContainers;
                upcoming = s.upcoming;
                shown = 0;
                for (const SceneContainer& c : s.containers) {
                    shown += c.container.content ? 1 : 0;
                }
            }
            void drawContainers(const CanvasScene&) override {}
            void drawLiveStroke(const LiveStroke&) override {}
            void drawOverlays(const OverlayList&) override {}
            void endFrame() override {}
            bool supportsSnapshots() const override { return false; }
            void drawCachedFrame(const SnapshotFrame&) override {}
        } frame;
        const auto draw = [&] { view.renderFrame(frame, RenderTarget(), view.rect()); };
        const auto settle = [&] {
            QElapsedTimer timer;
            timer.start();
            do {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                draw();
            } while (!view.m_loader->idle() && timer.elapsed() < 5000);
        };

        const auto unloadAll = [&] {
            view.session()->removeView(&view);  // or it needs them
            for (const Document::TileCoord& c : doc->allLoadedTileCoords()) {
                doc->evictTile(c);
            }
            view.session()->addView(&view);
        };

        draw();
        const int inView = frame.pending;
        check(inView > 0 && frame.shown == 0 && doc->tileCount() == 0,
              "the first frame waits for nothing");
        settle();
        check(frame.pending == 0 && frame.shown == inView, "then its tiles are there");
        check(doc->isTileLoaded({5, 5}) && doc->isTileLoaded({3, 4}), "and the ones around it");
        check(frame.upcoming.size() == doc->tileCount() - inView, "which the renderer hears of");
        const int around = doc->tileCount();
        check(around <= 25, QStringLiteral("and no more than that (%1)").arg(around));

        // Heading right, tiles on the right come before those on the left
        for (int i = 0; i < 4; ++i) {
            view.m_camera.setPan(view.m_camera.pan() + QPointF(5, 0));
            draw();
        }
        unloadAll();
        view.m_loader->clear();
        draw();
        const auto& wanted = view.m_loader->m_wanted;
        const auto placeOf = [&](std::pair<int, int> tile) {
            for (int i = 0; i < wanted.size(); ++i) {
                if (wanted.at(i).tile == tile) {
                    return i;
                }
            }
            return -1;  // being read already
        };
        check(placeOf({5, 4}) < placeOf({3, 4}), "what lies ahead loads first");

        // A long way: residency lets go of what is behind
        settle();
        for (int step = 0; step < 6; ++step) {
            view.m_camera.setPan(view.m_camera.pan() - QPointF(512, 512));
            settle();
            view.evictDistantTiles();
        }
        check(doc->tileCount() <= 36, QStringLiteral("%1 tiles in memory").arg(doc->tileCount()));

        // Nothing arrives for a document that was closed
        view.m_loader->clear();
        unloadAll();
        draw();
        view.setDocument(nullptr);
        arrivals = 0;
        canvasWorkers().waitForDone();
        QCoreApplication::processEvents();
        check(arrivals == 0 && doc->tileCount() == 0, "a closed document gets nothing");
        view.m_loader.reset();
        return true;
    }

    static bool testLongPan()
    {
        QTemporaryDir dir;
        auto doc = Document::createNew(QStringLiteral("LongPan"));
        while (doc->pageCount() < 60) {
            doc->addPage();
        }
        for (int i = 0; i < doc->pageCount(); ++i) {
            doc->page(i)->activeLayer()->addStroke(stroke(QPointF(50, 50), QPointF(400, 300)));
            doc->markPageDirty(i);
        }
        check(doc->saveBundle(dir.filePath(QStringLiteral("pan.snb"))), "bundle saved");
        for (int i = 0; i < doc->pageCount(); ++i) {
            doc->evictPage(i);
        }

        TestCanvas viewWidget;
        DocumentViewport& view = viewWidget.viewport();
        TestCanvas::of(view).resize(800, 600);
        view.m_loader = std::make_unique<ContentLoader>([&] { view.boundLoadedContent(); });
        view.m_residency.setUsesStrokeCaches(false);
        view.setDocument(doc.get());
        TestCanvas::of(view).show();  // or it takes no gestures
        TestCanvas::of(view).setUpdatesEnabled(false);  // its own frames are of the CPU canvas
        QCoreApplication::processEvents();  // it fits the width first
        view.setZoomLevel(0.5);
        struct Frame final : CanvasRenderer {
            void beginFrame(const CanvasScene&, const RenderTarget&) override {}
            void drawContainers(const CanvasScene&) override {}
            void drawLiveStroke(const LiveStroke&) override {}
            void drawOverlays(const OverlayList&) override {}
            void endFrame() override {}
            bool supportsSnapshots() const override { return false; }
            void drawCachedFrame(const SnapshotFrame&) override {}
        } frame;
        view.beginPanGesture();
        view.m_gesture.cachedFrame = QPixmap();  // the GPU canvas takes none
        int most = 0;
        const qreal end = view.pagePosition(50).y();
        for (int step = 0; step < 100; ++step) {
            view.updatePanGesture(QPointF(0, end / 100));
            QElapsedTimer timer;
            timer.start();
            do {
                view.renderFrame(frame, RenderTarget(), view.rect());
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            } while (!view.m_loader->idle() && timer.elapsed() < 5000);
            most = std::max(most, doc->loadedPageCount());
        }
        const int last = view.m_lastPages.second;
        check(last >= 45, QStringLiteral("the pan passed %1 pages").arg(last));
        check(most <= 4 + ContentResidency::kMostPagesAround + 3,  // in view, around, being read
              QStringLiteral("with at most %1 loaded").arg(most));
        check(doc->isPageLoaded(last), "those in view stay");
        view.endPanGesture();
        view.setDocument(nullptr);
        view.m_loader.reset();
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
