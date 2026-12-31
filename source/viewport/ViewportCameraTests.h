#pragma once

// ============================================================================
// ViewportCameraTests - unit tests for ViewportCamera (R1 Phase 1)
// ============================================================================
// Run with: speedynote --test-viewport-camera (debug-output builds)
//
// The camera works in logical pixels only; the device pixel ratio belongs to
// the renderer, so nothing here depends on it.
// ============================================================================

#include "PanMomentum.h"
#include "ViewportCamera.h"
#include "../core/Document.h"
#include "../core/Page.h"

#include <QDebug>
#include <QRandomGenerator>

#include <cmath>
#include <functional>
#include <limits>
#include <memory>

class ViewportCameraTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<bool()> fn; };
        const Test tests[] = {
            {"transform round trips", testTransformRoundTrips},
            {"single-column layout, mixed sizes", testSingleColumnLayout},
            {"two-column layout, mixed sizes", testTwoColumnLayout},
            {"pageAtPoint in gaps and at edges", testPageAtPointGapsAndEdges},
            {"queries match brute force", testQueriesMatchBruteForce},
            {"clamp", testClamp},
            {"scroll fractions", testScrollFractions},
            {"zoomAt keeps the anchor", testZoomAt},
            {"edgeless: transforms only", testEdgeless},
            {"trailing band", testTrailingBand},
            {"current page for view", testCurrentPageForView},
            {"recenter horizontally", testRecenterHorizontally},
            {"centre lock across page layouts", testCenterLock},
            {"centre lock throughout a drag and pinch", testCenterLockGesture},
            {"beside the pages", testBeside},
            {"a row", testRow},
            {"the cover alone", testCover},
            {"from right to left", testRightToLeft},
            {"one page at a time", testSingle},
            {"pages of each group", testGroups},
            {"fitting", testFitZoom},
            {"two if they fit", testWhatFits},
            {"page gap and mode invalidate", testGapAndModeInvalidate},
            {"incremental layout equals full rebuild", testIncrementalLayoutMatchesFull},
            {"gesture frame matches the applied view", testGestureFrameMatchesResult},
            {"coasting: the same way at every frame rate", testMomentum},
            {"flick speed: bunched, sparse and stopped fingers", testFlickVelocity},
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

    static bool near(qreal a, qreal b, qreal tolerance = 1e-9)
    {
        return std::abs(a - b) <= tolerance * qMax<qreal>(1.0, qMax(std::abs(a), std::abs(b)));
    }
    static bool near(QPointF a, QPointF b, qreal tolerance = 1e-9)
    {
        return near(a.x(), b.x(), tolerance) && near(a.y(), b.y(), tolerance);
    }
    static QString str(QPointF p) { return QStringLiteral("(%1, %2)").arg(p.x()).arg(p.y()); }

    /// Paged document with the given page sizes.
    static std::unique_ptr<Document> pagedDoc(const QVector<QSizeF>& sizes)
    {
        auto doc = Document::createNew(QStringLiteral("CameraTest"));
        while (doc->pageCount() < sizes.size()) {
            doc->addPage();
        }
        for (int i = 0; i < sizes.size(); ++i) {
            doc->setPageSize(i, sizes[i]);
        }
        return doc;
    }

    static QVector<QSizeF> randomSizes(int count, quint32 seed)
    {
        QRandomGenerator rng(seed);
        QVector<QSizeF> sizes;
        for (int i = 0; i < count; ++i) {
            sizes.append(QSizeF(300 + rng.bounded(700), 200 + rng.bounded(1100)));
        }
        return sizes;
    }

    static void bind(ViewportCamera& cam, const Document* doc, QSizeF view = QSizeF(800, 600))
    {
        cam.setDocument(doc);
        cam.setViewportSize(view);
    }

    // ----- tests -----

    /// Space for cards: there only if somebody wants it, and never for more than the pages need
    static bool testBeside()
    {
        auto doc = pagedDoc({{600, 800}, {600, 800}});
        ViewportCamera cam, plain;
        bind(cam, doc.get());
        bind(plain, doc.get());
        const auto put = [&cam](qreal zoom, QPointF pan) {
            cam.setZoom(zoom);
            cam.setPan(pan);
            cam.recenterAcross();
            cam.clampPan();
        };
        put(1.0, {0, 0});
        check(near(cam.pan().x(), -100), QStringLiteral("in the middle, %1").arg(cam.pan().x()));
        check(cam.setBeside(0, 300) && !cam.setBeside(0, 300) && cam.hasBeside(), "space at the right");
        put(1.0, {0, 0});
        check(near(cam.pan().x(), 0), QStringLiteral("the page moves aside, all of it can be seen: %1").arg(cam.pan().x()));
        put(0.5, {0, 0});
        check(near(cam.pan().x(), -500), QStringLiteral("there is room for both, and the page stays: %1").arg(cam.pan().x()));
        put(2.0, {5000, 0});
        check(cam.pan().x() + 400 >= 600 && cam.pan().x() + 400 <= 900 + 400, QStringLiteral("one can go there: %1").arg(cam.pan().x()));
        const qreal furthest = cam.pan().x();
        check(cam.scrollFractions().horizontal > 0.9, "that is the end of the scroll bar");
        check(cam.pageAtPoint({700, 100}) < 0, "no page is there");
        put(2.0, {furthest, 0});
        check(near(cam.pan().x(), furthest), "and it stays there");
        check(cam.setBeside(0, 0), "gone");
        for (const qreal zoom : {0.5, 1.0, 2.0}) {
            for (const qreal x : {-900.0, 0.0, 120.0, 4000.0}) {
                put(zoom, {x, 0});
                plain.setZoom(zoom);
                plain.setPan({x, 0});
                plain.recenterAcross();
                plain.clampPan();
                check(near(cam.pan(), plain.pan()), "without it everything is as before");
            }
        }
        return true;
    }

    static bool testTransformRoundTrips()
    {
        auto doc = pagedDoc({{600, 800}, {800, 400}, {500, 500}});
        ViewportCamera cam;
        bind(cam, doc.get());
        const qreal zooms[] = {0.1, 0.25, 0.5, 1.0, 1.7, 3.0, 10.0};
        const QPointF pans[] = {{0, 0}, {-120.5, -33.25}, {431.75, 977.125}};
        const QPointF points[] = {{0, 0}, {13.5, 7.25}, {799, 599}, {400, 300}};
        for (qreal z : zooms) {
            for (QPointF pan : pans) {
                cam.setZoom(z);
                cam.setPan(pan);
                for (QPointF v : points) {
                    const QPointF d = cam.viewportToDocument(v);
                    check(near(d, v / z + pan), QStringLiteral("v->d at zoom %1").arg(z));
                    check(near(cam.documentToViewport(d), v),
                          QStringLiteral("v->d->v at zoom %1: %2").arg(z).arg(str(v)));
                    for (int page = 0; page < 3; ++page) {
                        const QPointF local(37.5, 91.25);
                        const QPointF pv = cam.pageToViewport(page, local);
                        const QPointF back = cam.viewportToDocument(pv) - cam.pagePosition(page);
                        check(near(back, local, 1e-7),
                              QStringLiteral("p->v->p page %1 zoom %2").arg(page).arg(z));
                        const PageHit hit = cam.viewportToPage(pv);
                        check(hit.pageIndex == page && near(hit.pagePoint, local, 1e-7),
                              QStringLiteral("viewportToPage page %1 zoom %2").arg(page).arg(z));
                    }
                }
                const QPointF c = cam.viewportCenterInDocument();
                check(near(c, cam.viewportToDocument(QPointF(400, 300))), "centre in document");
            }
        }
        return true;
    }

    static bool testSingleColumnLayout()
    {
        auto doc = pagedDoc({{600, 800}, {800, 400}, {500, 500}});
        ViewportCamera cam;
        bind(cam, doc.get());
        check(cam.pageGap() == 20, "default gap 20");
        check(cam.pagePosition(0) == QPointF(0, 0), "page 0 top");
        check(cam.pagePosition(1) == QPointF(0, 820), "page 1 top");
        check(cam.pagePosition(2) == QPointF(0, 1240), "page 2 top");
        check(cam.pageRect(1) == QRectF(0, 820, 800, 400), "page 1 rect");
        check(cam.contentSize() == QSizeF(800, 1740), "content size");
        check(cam.pagePosition(-1) == QPointF(0, 0) && cam.pageRect(3).isNull(), "out of range");
        check(near(cam.pageTrackFraction(1), 820.0 / 1740.0), "track fraction");
        check(cam.pageTrackFraction(0) == 0.0 && cam.pageTrackFraction(3) == 1.0, "track ends");
        return true;
    }

    static bool testTwoColumnLayout()
    {
        auto doc = pagedDoc({{600, 800}, {400, 1000}, {500, 300}, {700, 200}, {300, 300}});
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setPageLayout(PageLayout::twoColumns());
        check(cam.pagePosition(0) == QPointF(0, 0), "p0");
        check(cam.pagePosition(1) == QPointF(620, 0), "p1 right of p0 + gap");
        check(cam.pagePosition(2) == QPointF(0, 1020), "p2 below the taller page of row 0");
        check(cam.pagePosition(3) == QPointF(520, 1020), "p3");
        check(cam.pagePosition(4) == QPointF(0, 1340), "p4 alone in the last row");
        check(cam.contentSize() == QSizeF(1220, 1640),
              QStringLiteral("content size %1x%2").arg(cam.contentSize().width())
                  .arg(cam.contentSize().height()));
        return true;
    }

    static bool testPageAtPointGapsAndEdges()
    {
        auto doc = pagedDoc({{600, 800}, {800, 400}, {500, 500}});
        ViewportCamera cam;
        bind(cam, doc.get());
        check(cam.pageAtPoint({10, 10}) == 0, "inside page 0");
        check(cam.pageAtPoint({10, 810}) == -1, "gap between 0 and 1");
        check(cam.pageAtPoint({10, 800}) == 0, "bottom edge of page 0");
        check(cam.pageAtPoint({10, 820}) == 1, "top edge of page 1");
        check(cam.pageAtPoint({700, 100}) == -1, "right of the narrower page 0");
        check(cam.pageAtPoint({700, 900}) == 1, "inside the wider page 1");
        check(cam.pageAtPoint({10, -1}) == -1, "above the first page");
        check(cam.pageAtPoint({10, 1741}) == -1, "below the last page");
        check(cam.nearestPageToPoint({10, 805}) == 0, "gap: nearer page 0");
        check(cam.nearestPageToPoint({10, 816}) == 1, "gap: nearer page 1");
        check(cam.nearestPageToPoint({10, 5000}) == 2, "far below: last page");
        check(cam.pageWithNearestCenter({0, 1000}) == 1, "nearest centre");
        check(cam.lastPageStartingBefore({0, -5}) == -1, "nothing above");
        check(cam.lastPageStartingBefore({0, 820}) == 1, "top at y");

        cam.setPageLayout(PageLayout::twoColumns());
        // Row 0: page 0 (0..600 x 0..800), page 1 (620..1420 x 0..400).
        check(cam.pageAtPoint({610, 100}) == -1, "gap between columns");
        check(cam.pageAtPoint({620, 100}) == 1, "left edge of the right page");
        check(cam.pageAtPoint({700, 600}) == -1, "below the shorter right page");
        check(cam.pageAtPoint({10, 810}) == -1, "row gap");
        check(cam.pageAtPoint({10, 830}) == 2, "page 2 in row 1");
        check(cam.nearestPageToPoint({615, 100}) == 1, "column gap: nearer right page");
        return true;
    }

    struct Arranged {
        PageLayout layout;
        bool rightToLeft;
        QString name() const { return layout.toString() + (rightToLeft ? QStringLiteral(", from the right") : QString()); }
    };
    static QVector<Arranged> allLayouts()
    {
        using Flow = PageLayout::Flow;
        using Across = PageLayout::Across;
        QVector<Arranged> all;
        for (Flow flow : {Flow::Down, Flow::Sideways, Flow::Single}) {
            for (Across across : {Across::One, Across::Two}) {
                for (bool cover : {false, true}) {
                    for (bool rightToLeft : {false, true}) {
                        all.append({{flow, across, cover}, rightToLeft});
                    }
                }
            }
        }
        return all;
    }

    /// Visible pages, page hits and nearest centres against full scans over
    /// a long document with random page sizes, in all layouts.
    static bool testQueriesMatchBruteForce()
    {
        auto doc = pagedDoc(randomSizes(301, 7));
        const int n = doc->pageCount();
        for (const Arranged& arranged : allLayouts()) {
            doc->rightToLeft = arranged.rightToLeft;
            ViewportCamera cam;
            bind(cam, doc.get(), QSizeF(1024, 700));
            cam.setPageLayout(arranged.layout);
            const bool down = cam.flowAxis() == Qt::Vertical;
            const QString in = QStringLiteral(" (%1)").arg(arranged.name());
            // One at a time: all pages exist while one is turned
            cam.setTurning(true);
            const QRectF content = cam.isSingle() ? cam.pageRect(0) | cam.pageRect(n - 1) : cam.contentRect();
            QRandomGenerator rng(11);
            for (int iter = 0; iter < 400; ++iter) {
                const qreal zoom = 0.1 + rng.generateDouble() * 3.0;
                const QPointF pan(content.left() + rng.generateDouble() * content.width() - 300,
                                  rng.generateDouble() * content.height() - 300);
                cam.setZoom(zoom);
                cam.setPan(pan);
                QVector<int> expected;
                const QRectF view = cam.visibleRect();
                for (int i = 0; i < n; ++i) {
                    if (cam.pageRect(i).intersects(view)) {
                        expected.append(i);
                    }
                }
                check(cam.visiblePages() == expected,
                      QStringLiteral("visible pages at pan %1 zoom %2").arg(str(pan)).arg(zoom) + in);

                const QPointF pt(content.left() + rng.generateDouble() * content.width(),
                                 rng.generateDouble() * content.height());
                int hit = -1;
                for (int i = 0; i < n && hit < 0; ++i) {
                    if (cam.pageRect(i).contains(pt)) {
                        hit = i;
                    }
                }
                check(cam.pageAtPoint(pt) == hit, QStringLiteral("pageAtPoint %1").arg(str(pt)) + in);

                int nearest = -1;
                qreal best = std::numeric_limits<qreal>::max();
                for (int i = 0; i < n; ++i) {
                    const qreal d = down ? std::abs(pt.y() - cam.pageRect(i).center().y())
                                         : std::abs(pt.x() - cam.pageRect(i).center().x());
                    if (d < best) {
                        best = d;
                        nearest = i;
                    }
                }
                check(cam.pageWithNearestCenter(pt) == nearest,
                      QStringLiteral("nearest centre %1").arg(str(pt)) + in);
            }
        }
        return true;
    }

    static bool testClamp()
    {
        auto doc = pagedDoc({{600, 800}, {600, 800}});  // content 600 x 1620
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setPan({-10000, -10000});
        cam.clampPan();
        check(cam.pan() == QPointF(-400, -300), "min: half a viewport of overscroll");
        cam.setPan({10000, 10000});
        cam.clampPan();
        // maxX = max(0, 600 - 800 + 400) = 200; maxY = 1620 - 600 + 300 = 1320
        check(cam.pan() == QPointF(200, 1320), QStringLiteral("max %1").arg(str(cam.pan())));
        cam.setZoom(2.0);  // view 400 x 300 in document units
        cam.setPan({10000, 10000});
        cam.clampPan();
        check(cam.pan() == QPointF(400, 1470), QStringLiteral("max at zoom 2: %1").arg(str(cam.pan())));

        ViewportCamera none;
        none.setViewportSize({800, 600});
        none.setPan({50, 50});
        none.clampPan();
        check(none.pan() == QPointF(0, 0), "no document: origin");
        return true;
    }

    static bool testScrollFractions()
    {
        auto doc = pagedDoc(randomSizes(20, 3));
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setZoom(2.0);  // content wider and taller than the view
        check(cam.setVerticalScrollFraction(0.37), "vertical set");
        check(near(cam.scrollFractions().vertical, 0.37), "vertical read back");
        check(cam.setHorizontalScrollFraction(0.8), "horizontal set");
        check(near(cam.scrollFractions().horizontal, 0.8), "horizontal read back");
        check(!cam.setVerticalScrollFraction(0.37), "same position: no change");
        cam.setVerticalScrollFraction(5.0);
        check(near(cam.scrollFractions().vertical, 1.0), "clamped to 1");

        auto small = pagedDoc({{200, 200}});
        ViewportCamera fit;
        bind(fit, small.get());
        check(!fit.setVerticalScrollFraction(0.5), "content fits: no vertical scroll");
        check(fit.scrollFractions().vertical == 0.0, "fits: fraction 0");
        return true;
    }

    static bool testZoomAt()
    {
        auto doc = pagedDoc(randomSizes(30, 5));
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setPan({100, 2000});
        const QPointF anchor(250, 410);
        const QPointF docBefore = cam.viewportToDocument(anchor);
        check(cam.zoomAt(1.6, anchor), "zoom changed");
        check(cam.zoom() == 1.6, "new zoom");
        check(near(cam.viewportToDocument(anchor), docBefore), "anchor fixed");
        check(!cam.zoomAt(1.6, anchor), "same zoom: no change");
        cam.zoomAt(100.0, anchor);
        check(cam.zoom() == ViewportCamera::MAX_ZOOM, "clamped to max");
        cam.zoomAt(0.001, anchor);
        check(cam.zoom() == ViewportCamera::MIN_ZOOM, "clamped to min");
        return true;
    }

    static bool testEdgeless()
    {
        auto doc = Document::createNew(QStringLiteral("CameraEdgeless"), Document::Mode::Edgeless);
        doc->getOrCreateTile(0, 0);
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setZoom(0.5);
        cam.setPan({-5000, 12345});
        cam.clampPan();
        check(cam.pan() == QPointF(-5000, 12345), "edgeless is unbounded");
        check(cam.pagePosition(0) == QPointF(0, 0), "no layout");
        check(cam.pageTrackFraction(0) == -1.0, "no scroll-track layout");
        check(cam.pageWithNearestCenter({0, 10}) == -1 && cam.nearestPageToPoint({1, 1}) == -1,
              "no page search");
        check(cam.trailingBand() == 0.0, "no add-page band");
        check(near(cam.documentToViewport(cam.viewportToDocument({33, 44})), QPointF(33, 44)),
              "transforms round trip");
        check(!cam.recenterAcross(), "no recentring");
        return true;
    }

    static bool testTrailingBand()
    {
        auto doc = pagedDoc({{600, 800}});
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setTrailingBandPixels(48);
        cam.setZoom(2.0);
        check(cam.trailingBand() == 24.0, "band divided by zoom");
        check(cam.contentSize() == QSizeF(600, 824), "band below the last page");
        auto two = pagedDoc({{600, 800}, {600, 800}});
        ViewportCamera cam2;
        bind(cam2, two.get());
        cam2.setTrailingBandPixels(48);
        const qreal before = cam2.pageTrackFraction(1);
        cam2.setZoom(0.5);
        check(cam2.pageTrackFraction(1) == before, "track fraction ignores the band");
        return true;
    }

    static bool testCurrentPageForView()
    {
        auto doc = pagedDoc({{600, 800}, {600, 800}, {600, 800}});
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setPan({0, 820 + 100 - 300});  // centre at y = 920, inside page 1
        check(cam.currentPageForView() == 1, "page under the centre");
        cam.setPan({0, 810 - 300});        // centre in the gap at y = 810
        check(cam.currentPageForView() == 0, "gap: first visible page");
        cam.setPan({0, 5000});              // nothing visible
        check(cam.currentPageForView() == 2, "overscrolled: nearest by centre");
        return true;
    }

    static bool testRecenterHorizontally()
    {
        auto doc = pagedDoc({{600, 800}});
        ViewportCamera cam;
        bind(cam, doc.get());
        check(cam.recenterAcross(), "narrow content: centred");
        check(cam.pan().x() == -100, "centring offset (800 - 600) / 2");
        cam.setZoom(2.0);  // view 400 wide: content wider
        cam.setPanX(500);
        check(cam.recenterAcross() && cam.pan().x() == 200, "clamped to content - view");
        check(!cam.recenterAcross(), "already in range");
        return true;
    }

    static bool testCenterLock()
    {
        auto doc = pagedDoc({{600, 800}, {1000, 1100}, {500, 700}});
        for (bool rtl : {false, true}) {
            doc->rightToLeft = rtl;
            ViewportCamera cam;
            bind(cam, doc.get());
            cam.setPageLayout({PageLayout::Flow::Down, PageLayout::Across::Two, true});
            cam.setBeside(500, 0);
            cam.setZoom(2.0);
            cam.setPan({-20, 15});
            check(!cam.centerLocked(), "free by default");
            cam.setCenterLocked(true);
            const auto centered = [&cam](int group) {
                return near(cam.viewportCenterInDocument().x(), cam.groupRect(group).center().x());
            };
            check(centered(0) && cam.pan().y() == 15, "cover alone, without a blank space or cards");
            check(cam.setVerticalScrollFraction(0.75) && centered(1), "mixed-width spread");
            check(!cam.setHorizontalScrollFraction(0.9) && cam.scrollHandles().horizontal == 1,
                  "no horizontal scroll bar");
            const qreal before = cam.viewportCenterInDocument().y();
            cam.setViewportSize({600, 800});
            cam.keepCenterAcrossResize({800, 600});
            check(centered(1) && near(cam.viewportCenterInDocument().y(), before), "rotation keeps the reading position");
            check(cam.zoomAt(3.0, {50, 200}) && centered(1), "wheel zoom has a centre constraint");

            cam.setPageLayout({PageLayout::Flow::Sideways, PageLayout::Across::One, false});
            cam.setPan(cam.pageRect(1).topLeft());
            cam.recenterAcross();
            check(near(cam.viewportCenterInDocument().y(), 550), "a row scrolls sideways");
            check(!cam.setVerticalScrollFraction(0.5) && cam.scrollHandles().vertical == 1, "cross-axis disabled");
            check(cam.setHorizontalScrollFraction(rtl ? 0.0 : 1.0)
                  && near(cam.viewportCenterInDocument().y(), 350), "another height");

            cam.setPageLayout({PageLayout::Flow::Single, PageLayout::Across::One, false});
            cam.setGroup(0);
            cam.clampPan();
            check(centered(0) && cam.restingPans(0).width() == 0, "single page rests in the middle");
            check(cam.setHorizontalScrollFraction(0.5) && centered(1), "page turns still work");
            check(cam.setVerticalScrollFraction(0.5) && centered(1), "single page can scroll vertically");
            cam.setCenterLocked(false);
            check(cam.restingPans(1).width() > 0, "free again");
        }
        auto canvas = Document::createNew(QStringLiteral("Free"), Document::Mode::Edgeless);
        ViewportCamera free;
        bind(free, canvas.get());
        free.setPan({-2000, 4200});
        free.setCenterLocked(true);
        check(free.pan() == QPointF(-2000, 4200), "edgeless remains unbounded");
        return true;
    }

    static bool testCenterLockGesture()
    {
        auto doc = pagedDoc({{600, 800}, {1000, 1100}});
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setCenterLocked(true);
        const auto checkFrame = [&cam](const ViewGesture& gesture) {
            const QPointF page = cam.pageRect(1).center();
            const QRectF frame = ViewportCamera::gestureFrameRect(gesture, cam.viewportSize());
            const qreal snapshotX = frame.left() + (page.x() - gesture.startPan.x()) * gesture.targetZoom;
            ViewportCamera live = cam;
            live.showGesture(gesture);
            check(near(snapshotX, 400) && near(live.documentToViewport(page).x(), 400), "both previews stay centred");
            cam.applyGesture(gesture, ViewportCamera::MIN_ZOOM);
            check(near(cam.pan(), live.pan()) && near(cam.zoom(), live.zoom()), "no snap when released");
        };
        ViewGesture pan = cam.beginGesture(ViewGesture::Pan);
        cam.updatePanGesture(pan, {-80, 840});
        checkFrame(pan);
        check(near(cam.pan().y(), 840), "vertical motion preserved");
        ViewGesture pinch = cam.beginGesture(ViewGesture::Zoom, {190, 60});
        cam.updateZoomGesture(pinch, 1.5, {50, 100});
        cam.updateZoomGesture(pinch, 1.2, {110, 120});
        checkFrame(pinch);
        check(near(cam.zoom(), 1.8) && near(cam.viewportToDocument({110, 120}).y(), 900),
              "free zoom and vertical anchor");
        return true;
    }

    static bool testRow()
    {
        auto doc = pagedDoc({{600, 800}, {800, 400}, {500, 500}});
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setPageLayout({PageLayout::Flow::Sideways, PageLayout::Across::Two, true});
        check(cam.pagesAcross() == 1, "a row has no pairs");
        check(cam.pageRect(1) == QRectF(620, 0, 800, 400) && cam.pagePosition(2) == QPointF(1440, 0), "in one row");
        check(cam.contentRect() == QRectF(0, 0, 1940, 800), "content");
        check(cam.flowAxis() == Qt::Horizontal, "axis");
        check(near(cam.pageTrackFraction(1), 620.0 / 1940.0), "track");
        cam.setTrailingBandPixels(100);
        cam.setZoom(2.0);
        check(cam.contentSize() == QSizeF(1990, 800), "the button is beside the last page");
        return true;
    }

    static bool testCover()
    {
        auto doc = pagedDoc({{600, 800}, {500, 700}, {400, 900}, {600, 800}});
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setPageLayout({PageLayout::Flow::Down, PageLayout::Across::Two, true});
        check(cam.pagePosition(0) == QPointF(520, 0), "the cover is on the right");
        check(cam.pagePosition(1) == QPointF(0, 820) && cam.pagePosition(2) == QPointF(520, 820), "then pairs");
        check(cam.pagePosition(3) == QPointF(0, 1740), "the last one");
        check(cam.contentSize() == QSizeF(1120, 2540), "content");
        doc->rightToLeft = true;
        check(cam.pageRect(0).right() == -520 && cam.pageRect(2).right() == -520, "on the left, from the right");
        doc->rightToLeft = false;
        cam.setPageLayout({PageLayout::Flow::Single, PageLayout::Across::Two, true});
        check(cam.groupRect(0) == QRectF(0, 0, 600, 800), "one at a time: just the cover");
        return true;
    }

    static bool testRightToLeft()
    {
        auto doc = pagedDoc({{600, 800}, {800, 400}, {500, 500}});
        doc->rightToLeft = true;
        ViewportCamera cam;
        bind(cam, doc.get());
        check(cam.pagePosition(1) == QPointF(0, 820) && !cam.isMirrored(), "one column is as before");
        cam.setPageLayout({PageLayout::Flow::Sideways, PageLayout::Across::One, false});
        check(cam.pageRect(0) == QRectF(-600, 0, 600, 800) && cam.pageRect(1) == QRectF(-1420, 0, 800, 400),
              "to the left");
        check(cam.contentRect() == QRectF(-1940, 0, 1940, 800), "content");
        check(cam.pageTrackFraction(0) == 1.0 && cam.pageTrackFraction(3) == 0.0, "the track from its right end");
        const QRectF before = cam.pageRect(2);
        doc->addPage();
        cam.invalidateLayoutFrom(3);
        check(cam.pageRect(2) == before, "a page at the end moves no other");
        for (qreal f : {0.0, 0.3, 1.0}) {
            cam.setHorizontalScrollFraction(f);
            check(near(cam.scrollFractions().horizontal, f, 1e-6), QStringLiteral("scroll bar at %1").arg(f));
        }
        cam.setHorizontalScrollFraction(1.0);
        check(cam.visiblePages().contains(0), "its right end is the first page");
        cam.setPageLayout(PageLayout::twoColumns());
        check(cam.pageRect(1).right() < cam.pageRect(0).left(), "the first of a pair is on the right");
        return true;
    }

    static bool testSingle()
    {
        auto doc = pagedDoc({{600, 800}, {600, 800}, {2000, 300}, {600, 800}});
        for (bool rightToLeft : {false, true}) {
            doc->rightToLeft = rightToLeft;
            ViewportCamera cam;
            bind(cam, doc.get());  // 800 x 600
            cam.setPageLayout({PageLayout::Flow::Single, PageLayout::Across::One, false});
            for (qreal zoom : {0.3, 0.5, 1.0, 3.0}) {
                cam.setZoom(zoom);
                for (int page = 0; page < 4; ++page) {
                    cam.setGroup(page);
                    cam.setPan(cam.pageRect(page).topLeft());
                    cam.clampPan();
                    const QString in = QStringLiteral(" page %1 at %2, %3").arg(page).arg(zoom).arg(rightToLeft);
                    check(cam.visiblePages() == QVector<int>{page} && cam.currentPageForView() == page, "only" + in);
                    check(cam.contentRect() == cam.pageRect(page), "content" + in);
                    const QRectF view = cam.visibleRect();
                    if (cam.pageRect(page).width() <= view.width()) {
                        check(near(view.center().x(), cam.pageRect(page).center().x(), 1e-6), "in the middle" + in);
                    }
                    check(cam.pageAtPoint(cam.pageRect(qMin(3, page + 1)).center()) == (page == 3 ? 3 : -1),
                          "others are not there" + in);
                    // Where the view rests, the next page of that size is out of sight
                    cam.setTurning(true);
                    if (page == 0) {
                        check(cam.visiblePages() == QVector<int>{0}, "just out of sight" + in);
                    }
                    cam.setTurning(false);
                    // Another zoom: the same point of the page stays under it
                    const QPointF at = view.center() - cam.pageRect(page).topLeft();
                    cam.zoomAt(zoom * 1.5, {400, 300});
                    const QPointF then = cam.visibleRect().center() - cam.pageRect(page).topLeft();
                    check(cam.group() == page && (cam.pageRect(page).width() <= view.width() || near(at.x(), then.x(), 1e-6)),
                          "zoomed in place" + in);
                    cam.setZoom(zoom);
                    cam.clampPan();
                }
            }
            cam.setHorizontalScrollFraction(rightToLeft ? 0.0 : 1.0);
            check(cam.group() == 3, "the scroll bar goes through the pages");
            check(cam.scrollHandles().horizontal == 0.25, "a quarter each");
        }
        return true;
    }

    static bool testGroups()
    {
        for (int count : {1, 2, 3, 6, 7}) {
            auto doc = pagedDoc(randomSizes(count, 5));
            for (const Arranged& arranged : allLayouts()) {
                doc->rightToLeft = arranged.rightToLeft;
                ViewportCamera cam;
                bind(cam, doc.get());
                cam.setPageLayout(arranged.layout);
                int page = 0;
                for (int group = 0; group < cam.groupCount(); ++group) {
                    check(cam.firstPageOf(group) == page && cam.lastPageOf(group) >= page, "no page left out");
                    for (; page <= cam.lastPageOf(group); ++page) {
                        check(cam.groupOf(page) == group, "and back");
                    }
                    check(cam.lastPageOf(group) - cam.firstPageOf(group) < cam.pagesAcross(), "no more than fit");
                }
                check(page == count, QStringLiteral("%1 pages (%2)").arg(count).arg(arranged.name()));
            }
        }
        return true;
    }

    static bool testFitZoom()
    {
        auto doc = pagedDoc({{600, 800}, {600, 800}, {600, 800}});
        ViewportCamera cam;
        bind(cam, doc.get());
        check(near(cam.fitZoom(PageFit::Width, 0), 800 * 0.96 / 600), "width");
        check(near(cam.fitZoom(PageFit::Page, 0), 600 * 0.9 / 800), "page");
        check(cam.fitZoom(PageFit::None, 0) == 0.0, "none");
        cam.setPageLayout({PageLayout::Flow::Single, PageLayout::Across::Two, true});
        check(near(cam.fitZoom(PageFit::Width, 1), 800 * 0.96 / 1220), "both of them");
        check(near(cam.fitZoom(PageFit::Width, 0), cam.fitZoom(PageFit::Width, 1)), "the cover is as large");
        check(near(cam.fitZoom(PageFit::Width, 1, 1), 800 * 0.96 / 600), "as if alone");
        return true;
    }

    static bool testWhatFits()
    {
        auto doc = pagedDoc({{400, 600}, {400, 600}});
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setPageLayout({PageLayout::Flow::Down, PageLayout::Across::WhatFits, false});
        check(cam.pagesAcross() == 1, "until the host says so");
        check(!cam.twoFitAcross(1.0), "800 px < 2 * 400 + 20");
        cam.setViewportSize({820, 600});
        check(cam.twoFitAcross(1.0), "820 px fits two columns");
        check(!cam.twoFitAcross(1.5), "zoomed in: one column");
        check(cam.setTwoAcross(true) && cam.pagesAcross() == 2 && cam.pagePosition(1).x() == 420, "two");
        check(!cam.setTwoAcross(true), "already two");
        cam.setPageLayout(PageLayout::column());
        check(cam.pagesAcross() == 1, "one page whatever fits");
        return true;
    }

    static bool testGapAndModeInvalidate()
    {
        auto doc = pagedDoc({{600, 800}, {600, 800}});
        ViewportCamera cam;
        bind(cam, doc.get());
        check(cam.pagePosition(1).y() == 820, "gap 20");
        check(cam.setPageGap(50) && cam.pagePosition(1).y() == 850, "gap 50 relayouts");
        check(!cam.setPageGap(50), "same gap: no change");
        cam.setPageGap(-5);
        check(cam.pageGap() == 0 && cam.pagePosition(1).y() == 800, "negative gap is 0");
        check(cam.setPageLayout(PageLayout::twoColumns()) && cam.pagePosition(1) == QPointF(600, 0),
              "mode relayouts");
        return true;
    }

    /// A document point drawn in the gesture's transformed snapshot must land
    /// where the camera puts it once the gesture is applied (no clamping on
    /// an edgeless canvas), for pinches with a moving centre and for pans.
    static bool testGestureFrameMatchesResult()
    {
        auto doc = Document::createNew(QStringLiteral("CameraGesture"), Document::Mode::Edgeless);
        doc->getOrCreateTile(0, 0);
        ViewportCamera cam;
        bind(cam, doc.get());
        cam.setZoom(1.3);
        cam.setPan({250, -80});
        const QSizeF frame(800, 600);
        const QPointF docPts[] = {{300, 0}, {700.5, 310.25}, {-40, 512}};

        auto checkLanding = [&](const ViewGesture& g, const QString& what) {
            const QRectF r = ViewportCamera::gestureFrameRect(g, frame);
            const qreal scale = r.width() / frame.width();
            QPointF shown[3];
            for (int i = 0; i < 3; ++i) {
                // Where the point was in the snapshot, mapped through the frame rect
                const QPointF inSnapshot = (docPts[i] - g.startPan) * g.startZoom;
                shown[i] = r.topLeft() + inSnapshot * scale;
            }
            ViewportCamera after = cam;
            after.applyGesture(g, ViewportCamera::MIN_ZOOM);
            // Renderers without snapshots draw the live view instead
            ViewportCamera live = cam;
            live.showGesture(g);
            for (int i = 0; i < 3; ++i) {
                check(near(live.documentToViewport(docPts[i]), shown[i], 1e-7),
                      QStringLiteral("%1: point %2 live view differs from the snapshot").arg(what).arg(i));
                check(near(after.documentToViewport(docPts[i]), shown[i], 1e-7),
                      QStringLiteral("%1: point %2 shown %3, lands %4").arg(what).arg(i)
                          .arg(str(shown[i])).arg(str(after.documentToViewport(docPts[i]))));
            }
        };

        ViewGesture pinch = cam.beginGesture(ViewGesture::Zoom, {400, 300});
        check(pinch.active() && pinch.startZoom == 1.3 && pinch.startPan == QPointF(250, -80),
              "begin snapshots zoom and pan");
        cam.updateZoomGesture(pinch, 1.25, {420, 290});
        cam.updateZoomGesture(pinch, 1.1, {455, 270});
        checkLanding(pinch, QStringLiteral("pinch"));
        cam.updateZoomGesture(pinch, 0.4, {380, 330});
        checkLanding(pinch, QStringLiteral("pinch out"));

        ViewGesture pan = cam.beginGesture(ViewGesture::Pan);
        cam.updatePanGesture(pan, {35.5, -12});
        cam.updatePanGesture(pan, {-200, 64.25});
        checkLanding(pan, QStringLiteral("pan"));

        ViewGesture huge = cam.beginGesture(ViewGesture::Zoom, {0, 0});
        cam.updateZoomGesture(huge, 1000.0, {0, 0});
        check(huge.targetZoom == ViewportCamera::MAX_ZOOM, "pinch bounded to max");
        ViewportCamera bounded = cam;
        ViewGesture small = cam.beginGesture(ViewGesture::Zoom, {0, 0});
        cam.updateZoomGesture(small, 0.1, {0, 0});
        bounded.applyGesture(small, 0.5);
        check(bounded.zoom() == 0.5, "apply honours the host's minimum");
        return true;
    }

    /// After each kind of change, invalidateLayoutFrom() must leave exactly
    /// the layout a full rebuild produces (bitwise: same arithmetic order).
    static bool testIncrementalLayoutMatchesFull()
    {
        for (const Arranged& arranged : allLayouts()) {
            const PageLayout mode = arranged.layout;
            auto doc = pagedDoc(randomSizes(120, 21));
            doc->rightToLeft = arranged.rightToLeft;
            ViewportCamera inc;
            bind(inc, doc.get());
            inc.setPageLayout(mode);
            inc.contentSize();  // build

            auto compare = [&](const QString& step) {
                ViewportCamera full;
                bind(full, doc.get());
                full.setPageLayout(mode);
                bool same = inc.contentSize() == full.contentSize();
                for (int i = 0; i < doc->pageCount() && same; ++i) {
                    same = inc.pagePosition(i) == full.pagePosition(i);
                }
                check(same, QStringLiteral("%1 (%2)").arg(step)
                                .arg(arranged.name()));
            };

            QRandomGenerator rng(99);
            for (int step = 0; step < 60; ++step) {
                const int count = doc->pageCount();
                switch (step % 5) {
                    case 0: {  // resize one page
                        const int i = rng.bounded(count);
                        doc->setPageSize(i, QSizeF(300 + rng.bounded(700), 200 + rng.bounded(1100)));
                        inc.invalidateLayoutFrom(i);
                        compare(QStringLiteral("resize %1").arg(i));
                        break;
                    }
                    case 1: {  // insert in the middle
                        const int i = rng.bounded(count + 1);
                        doc->insertPage(i);
                        doc->setPageSize(i, QSizeF(300 + rng.bounded(700), 200 + rng.bounded(1100)));
                        inc.invalidateLayoutFrom(i);
                        compare(QStringLiteral("insert at %1").arg(i));
                        break;
                    }
                    case 2: {  // remove
                        const int i = rng.bounded(count);
                        doc->removePage(i);
                        inc.invalidateLayoutFrom(i);
                        compare(QStringLiteral("remove %1").arg(i));
                        break;
                    }
                    case 3: {  // append
                        doc->addPage();
                        inc.invalidateLayoutFrom(doc->pageCount() - 1);
                        compare(QStringLiteral("append"));
                        break;
                    }
                    case 4: {  // two changes before one query
                        const int a = rng.bounded(count);
                        const int b = rng.bounded(count);
                        doc->setPageSize(a, QSizeF(450, 650));
                        inc.invalidateLayoutFrom(a);
                        doc->setPageSize(b, QSizeF(820, 300));
                        inc.invalidateLayoutFrom(b);
                        compare(QStringLiteral("resize %1 and %2").arg(a).arg(b));
                        break;
                    }
                }
            }
            // Removing the last page: the stale tail beyond the new count goes.
            doc->removePage(doc->pageCount() - 1);
            inc.invalidateLayoutFrom(doc->pageCount());
            compare(QStringLiteral("remove last"));
        }
        return true;
    }

    static bool testMomentum()
    {
        const QPointF velocity(0.6, -1.8);
        // As the 16 ms timer before R5 did it
        QPointF timer, v = velocity;
        QVector<QPointF> timerWay;
        for (;;) {
            v *= 0.92;
            if (std::hypot(v.x(), v.y()) < PanMomentum::MIN_VELOCITY) {
                break;
            }
            timerWay.append(timer += v * 16.0);
        }
        // Frames of 60, 90, 120 and 144 Hz, of a slow device, and any others
        QRandomGenerator rng(5);
        const QVector<std::pair<QString, std::function<qreal()>>> screens = {
            {QStringLiteral("60 Hz"), [] { return 1000.0 / 60; }},
            {QStringLiteral("90 Hz"), [] { return 1000.0 / 90; }},
            {QStringLiteral("120 Hz"), [] { return 1000.0 / 120; }},
            {QStringLiteral("144 Hz"), [] { return 1000.0 / 144; }},
            {QStringLiteral("20 Hz"), [] { return 50.0; }},
            {QStringLiteral("60 Hz, some missed"), [&] { return (1 + rng.bounded(3)) * 1000.0 / 60; }},
            {QStringLiteral("any"), [&] { return rng.bounded(40.0); }},
        };
        QPointF end;
        qreal duration = 0.0;
        for (const auto& [name, next] : screens) {
            PanMomentum m;
            check(m.start(velocity), name + QStringLiteral(": starts"));
            QPointF pan;
            qreal ms = 0.0;
            bool forward = true;
            while (m.active() && ms < 5000.0) {
                const qreal dt = next();
                const QPointF step = m.advance(dt);
                forward = forward && QPointF::dotProduct(step, velocity) >= 0.0;
                pan += step;
                ms += dt;
            }
            check(forward, name + QStringLiteral(": never backwards"));
            check(m.advance(16.0).isNull(), name + QStringLiteral(": at rest it stays there"));
            if (duration == 0.0) {
                end = pan;
                duration = ms;
            }
            check(near(pan.x(), end.x()) && near(pan.y(), end.y()),
                  QStringLiteral("%1: ends at %2, not %3").arg(name, str(pan), str(end)));
            check(std::abs(ms - duration) < 51.0,
                  QStringLiteral("%1: takes %2 ms, not %3").arg(name).arg(ms).arg(duration));
        }
        // The timer dropped its last, too slow step
        check(QLineF(end, timer).length() < 16.0 * PanMomentum::MIN_VELOCITY,
              QStringLiteral("ends at %1, the timer at %2").arg(str(end), str(timer)));
        PanMomentum m;
        m.start(velocity);
        QPointF pan;
        for (int i = 0; i < timerWay.size(); ++i) {
            pan += m.advance(16.0);
            check(QLineF(pan, timerWay[i]).length() < 1e-3,
                  QStringLiteral("at %1 ms at %2, the timer at %3")
                      .arg(16 * (i + 1)).arg(str(pan), str(timerWay[i])));
        }

        check(!m.start(QPointF(0.03, 0.03)) && !m.active(), "too slow to coast");
        check(m.advance(16.0).isNull(), "and does not move");
        m.start(velocity);
        check(m.advance(-5.0).isNull(), "a clock that goes back moves nothing");
        PanMomentum other;
        other.start(velocity);
        check(near(m.advance(3000.0).y(), other.advance(100.0).y()) && m.active(),
              "a stall continues the movement");
        m.stop();
        check(!m.active() && m.advance(16.0).isNull(), "stopped");
        return true;
    }

    static bool testFlickVelocity()
    {
        // Two pixels per ms upwards. What time each event has is up to the caller.
        const auto flick = [](int count, qreal hz, const std::function<qint64(qreal)>& stamp) {
            FlickVelocity f;
            for (int i = 0; i < count; ++i) {
                const qreal t = i * 1000.0 / hz;
                f.add(1000 + stamp(t), QPointF(0, -2.0 * t));
            }
            return -f.at(1000 + stamp((count - 1) * 1000.0 / hz) + 2).y();
        };
        const auto exact = [](qreal t) { return qRound64(t); };
        // Read once per frame, 1 ms after another: what the GUI thread sees while it draws
        const auto bunched = [](qreal frame) {
            return [frame](qreal t) { return qint64(std::ceil(t / frame) * frame + std::fmod(t, frame) / 8); };
        };
        for (const qreal hz : {60.0, 120.0, 240.0, 480.0}) {
            const int count = int(0.15 * hz);
            const qreal fine = flick(count, hz, exact);
            check(std::abs(fine - 2.0) < 0.1, QStringLiteral("%1 Hz: %2").arg(hz).arg(fine));
            for (const qreal frame : {16.7, 33.3}) {
                const qreal v = flick(count, hz, bunched(frame));
                check(v > 1.3 && v < 3.0,
                      QStringLiteral("%1 Hz in bunches of %2 ms: %3").arg(hz).arg(frame).arg(v));
            }
        }
        FlickVelocity f;
        check(f.at(1000).isNull(), "no finger, no speed");
        f.add(1000, QPointF(0, 0));
        check(f.at(1001).isNull(), "a tap has none");
        f.add(1000, QPointF(0, -8));
        check(f.at(1001).isNull(), "nor two places at one time");
        f.add(1008, QPointF(0, -16));
        check(near(f.at(1009).y(), -2.0), "a short flick counts");
        check(f.at(1400).isNull(), "a finger that rests before it lifts");
        f.add(1400, QPointF(0, -17));
        f.add(1408, QPointF(0, -17));
        check(near(f.at(1410).y(), 0.0), "what was before the rest is forgotten");
        f.clear();
        check(f.at(1410).isNull(), "cleared");
        return true;
    }
};
