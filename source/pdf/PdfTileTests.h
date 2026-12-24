#pragma once

// ============================================================================
// PdfTileTests - provider-level tests for R2 tiled PDF rendering
// ============================================================================
// Run with:  speedynote --test-pdf-tiles [--pdf-corpus <dir>]
//
// Always runs against a small PDF generated at test time. When a corpus
// directory is given (--pdf-corpus, or the SPEEDYNOTE_TEST_PDF_DIR environment
// variable), every *.pdf in it is also tested on sampled pages. Corpus PDFs
// are never committed (they are copyrighted real-world documents); without a
// corpus those checks report SKIPPED, not passed.
//
// Checks (see docs/private/R2_PDF_TILES_SUBPLAN.md, Task 1.4):
//  - Stitching: a page assembled from 512 px tiles matches the same page
//    rendered as one tile: identical, or seamless (noise-level mean
//    difference and no step at tile edges; see checkPageAtScale()).
//  - Direct: renderTile() of the whole page matches renderPageToImage()
//    (different MuPDF code path: display list vs direct run) within 2/255.
//  - pageSizeAtScale() equals the size renderPageToImage() produces.
//  - Edge tiles are clipped to the page; tiles outside the page are null.
//  - A cancelled token returns null without rendering; cancelling mid-render
//    is safe.
//  - imageRegionsPt(): empty for vector pages, found on image pages, and
//    consistent with the pixel-space imageRegions().
// ============================================================================

#include "MuPdfProvider.h"
#include "MuPdfLocks.h"
#include "PdfTileCache.h"
#include "PdfTileWorker.h"
#include "ThreadPdfProviders.h"

#include <QCoreApplication>
#include <QThread>

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <map>
#include <thread>

namespace PdfTileTests {

constexpr int kTileSize = 512;
// Stitching bounds (levels out of 255); see checkPageAtScale() for why tiles
// are compared for seams rather than bit-identity.
constexpr double kMaxMeanDiff = 1.0;
constexpr double kMaxSeamExcess = 2.0;

struct Tally {
    int passed = 0;
    int failed = 0;
    int skipped = 0;

    void pass(const QString& what) { ++passed; qDebug().noquote() << "  PASS" << what; }
    void fail(const QString& what) { ++failed; qDebug().noquote() << "  FAIL" << what; }
    void skip(const QString& what) { ++skipped; qDebug().noquote() << "  SKIP" << what; }
    void check(bool ok, const QString& what) { ok ? pass(what) : fail(what); }
};

// ----------------------------------------------------------------------------
// Synthetic fixture
// ----------------------------------------------------------------------------

/**
 * Two pages of different size with text, fractional-coordinate shapes and
 * hairlines -- enough to expose seams and half-pixel offsets between tiles.
 * @param variant 1 adds a large black block to page 1, so tests can tell two
 *        otherwise identical files (or a replaced file) apart.
 */
inline bool writeSyntheticPdf(const QString& path, int variant = 0)
{
    fz_context* ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }

    bool ok = true;
    pdf_document* doc = nullptr;
    fz_font* font = nullptr;
    fz_buffer* contents = nullptr;
    pdf_obj* resources = nullptr;
    pdf_obj* page = nullptr;
    pdf_obj* fontObj = nullptr;  // new reference from pdf_add_simple_font()
    fz_var(doc);
    fz_var(font);
    fz_var(contents);
    fz_var(resources);
    fz_var(page);
    fz_var(fontObj);

    fz_try(ctx) {
        doc = pdf_create_document(ctx);
        font = fz_new_base14_font(ctx, "Helvetica");
        fontObj = pdf_add_simple_font(ctx, doc, font, PDF_SIMPLE_ENCODING_LATIN);
        resources = pdf_new_dict(ctx, doc, 1);
        pdf_obj* fonts = pdf_dict_put_dict(ctx, resources, PDF_NAME(Font), 1);
        pdf_dict_puts(ctx, fonts, "F1", fontObj);

        // --- Page 1: Letter, dense text + shapes -----------------------------
        contents = fz_new_buffer(ctx, 8192);
        fz_append_string(ctx, contents, "BT /F1 10.5 Tf 13.3 TL 36.25 760.4 Td\n");
        for (int i = 0; i < 52; ++i) {
            fz_append_printf(ctx, contents,
                "(%02d The quick brown fox jumps over the lazy dog 0123456789 iIl1|) Tj T*\n", i);
        }
        fz_append_string(ctx, contents, "ET\n");
        fz_append_string(ctx, contents,
            "0.2 0.4 0.8 rg 123.37 101.61 211.5 87.25 re f\n"
            "0.9 0.3 0.1 rg 300.1 400.7 m 380.4 520.2 l 260.3 515.9 l h f\n"
            "0 G 0.25 w 30.5 30.5 m 581.5 761.5 l S\n"
            "0 G 0.1 w 30 400.33 m 582 400.33 l S\n"
            "0.1 0.6 0.2 RG 2.2 w 450 300 m 450 355.2 494.8 400 550 400 c "
            "605.2 400 650 355.2 650 300 c S\n");
        if (variant == 1) {
            fz_append_string(ctx, contents, "0 g 20 420 560 360 re f\n");
        }
        page = pdf_add_page(ctx, doc, fz_make_rect(0, 0, 612, 792), 0, resources, contents);
        pdf_insert_page(ctx, doc, -1, page);
        pdf_drop_obj(ctx, page);
        page = nullptr;
        fz_drop_buffer(ctx, contents);
        contents = nullptr;

        // --- Page 2: a different, non-integer size ---------------------------
        contents = fz_new_buffer(ctx, 1024);
        fz_append_string(ctx, contents,
            "BT /F1 18 Tf 20.5 250.25 Td (Second page, odd size) Tj ET\n"
            "0.5 g 10.25 10.75 380.5 60.5 re f\n");
        page = pdf_add_page(ctx, doc, fz_make_rect(0, 0, 401.3, 287.7), 0, resources, contents);
        pdf_insert_page(ctx, doc, -1, page);

        const QByteArray utf8 = path.toUtf8();
        pdf_save_document(ctx, doc, utf8.constData(), nullptr);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, page);
        pdf_drop_obj(ctx, fontObj);
        pdf_drop_obj(ctx, resources);
        fz_drop_buffer(ctx, contents);
        fz_drop_font(ctx, font);
        pdf_drop_document(ctx, doc);
    }
    fz_catch(ctx) {
        qWarning() << "PdfTileTests: failed to write synthetic PDF:" << fz_caught_message(ctx);
        ok = false;
    }

    fz_drop_context(ctx);
    return ok;
}

// ----------------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------------

struct DiffStats {
    int maxDiff = 0;
    qint64 differing = 0;
    double meanDiff = 0.0;  ///< mean absolute channel difference over all pixels
};

/// Mean absolute RGB step across the line between column/row (pos-1) and pos.
inline double stepAcross(const QImage& img, bool vertical, int pos)
{
    double sum = 0;
    const int n = vertical ? img.height() : img.width();
    for (int i = 0; i < n; ++i) {
        const QRgb a = vertical ? img.pixel(pos - 1, i) : img.pixel(i, pos - 1);
        const QRgb b = vertical ? img.pixel(pos, i) : img.pixel(i, pos);
        sum += std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b))
             + std::abs(qBlue(a) - qBlue(b));
    }
    return n > 0 ? sum / (3.0 * n) : 0.0;
}

/**
 * Worst "seam excess" over all internal tile boundaries: how much larger the
 * step across a boundary is in the stitched page than in the single render.
 * A real seam (gap, offset, mismatched content) shows up as a large excess;
 * resampling noise inside tiles does not.
 */
inline double worstSeamExcess(const QImage& stitched, const QImage& single, int tileSize)
{
    double worst = 0;
    for (int x = tileSize; x < stitched.width(); x += tileSize) {
        worst = std::max(worst, stepAcross(stitched, true, x) - stepAcross(single, true, x));
    }
    for (int y = tileSize; y < stitched.height(); y += tileSize) {
        worst = std::max(worst, stepAcross(stitched, false, y) - stepAcross(single, false, y));
    }
    return worst;
}

inline DiffStats diffImages(const QImage& aIn, const QImage& bIn)
{
    DiffStats stats;
    const QImage a = aIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QImage b = bIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = std::min(a.width(), b.width());
    const int h = std::min(a.height(), b.height());
    double sum = 0;
    for (int y = 0; y < h; ++y) {
        const QRgb* ra = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const QRgb* rb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            if (ra[x] == rb[x]) {
                continue;
            }
            ++stats.differing;
            const int dr = std::abs(qRed(ra[x]) - qRed(rb[x]));
            const int dg = std::abs(qGreen(ra[x]) - qGreen(rb[x]));
            const int db = std::abs(qBlue(ra[x]) - qBlue(rb[x]));
            const int da = std::abs(qAlpha(ra[x]) - qAlpha(rb[x]));
            sum += (dr + dg + db) / 3.0;
            stats.maxDiff = std::max({stats.maxDiff, dr, dg, db, da});
        }
    }
    if (w > 0 && h > 0) {
        stats.meanDiff = sum / (double(w) * h);
    }
    return stats;
}

inline QString label(const QString& doc, int page, qreal scale)
{
    return QStringLiteral("%1 p%2 @%3").arg(doc).arg(page + 1).arg(scale);
}

// ----------------------------------------------------------------------------
// Per-page checks
// ----------------------------------------------------------------------------

/// Stitched 512 px tiles == one whole-page tile, and whole-page tile ~= renderPageToImage().
inline void checkPageAtScale(const MuPdfProvider& pdf, int pageIndex, qreal scale,
                             const QString& doc, Tally& t)
{
    const QString what = label(doc, pageIndex, scale);
    const QSize pageDevice = pdf.pageSizeAtScale(pageIndex, scale);
    if (pageDevice.isEmpty()) {
        t.fail(what + ": pageSizeAtScale() is empty");
        return;
    }
    if (qint64(pageDevice.width()) * pageDevice.height() > 48LL * 1024 * 1024) {
        t.skip(what + ": page too large for a whole-page reference render");
        return;
    }

    QElapsedTimer timer;
    timer.start();
    PdfTileRequest whole;
    whole.pageIndex = pageIndex;
    whole.scale = scale;
    whole.deviceRect = QRect(QPoint(0, 0), pageDevice);
    const QImage single = pdf.renderTile(whole);
    const qint64 singleMs = timer.elapsed();
    if (single.isNull() || single.size() != pageDevice) {
        t.fail(what + QStringLiteral(": whole-page tile is %1x%2, expected %3x%4")
                          .arg(single.width()).arg(single.height())
                          .arg(pageDevice.width()).arg(pageDevice.height()));
        return;
    }

    // Stitch.
    timer.restart();
    QImage stitched(pageDevice, QImage::Format_ARGB32_Premultiplied);
    stitched.fill(Qt::magenta);  // any gap shows up as a large difference
    bool sizesOk = true;
    int tiles = 0;
    {
        QPainter painter(&stitched);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        for (int ty = 0; ty * kTileSize < pageDevice.height(); ++ty) {
            for (int tx = 0; tx * kTileSize < pageDevice.width(); ++tx) {
                PdfTileRequest req;
                req.pageIndex = pageIndex;
                req.scale = scale;
                req.deviceRect = QRect(tx * kTileSize, ty * kTileSize, kTileSize, kTileSize);
                const QImage tile = pdf.renderTile(req);
                const QSize expected = req.deviceRect.intersected(whole.deviceRect).size();
                if (tile.size() != expected) {
                    sizesOk = false;
                }
                painter.drawImage(req.deviceRect.topLeft(), tile);
                ++tiles;
            }
        }
    }
    const qint64 tilesMs = timer.elapsed();
    t.check(sizesOk, what + ": every tile has its clipped size");

    const DiffStats seam = diffImages(stitched, single);
    if (seam.differing > 0) {
        // Where are the differences? Distance (px) to the nearest tile edge.
        const QImage a = stitched.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const QImage b = single.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        int buckets[5] = {};  // 0, 1, 2, 3-7, 8+
        QImage diffMap(pageDevice, QImage::Format_RGB32);
        diffMap.fill(Qt::white);
        for (int y = 0; y < pageDevice.height(); ++y) {
            const QRgb* ra = reinterpret_cast<const QRgb*>(a.constScanLine(y));
            const QRgb* rb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
            for (int x = 0; x < pageDevice.width(); ++x) {
                if (ra[x] == rb[x]) continue;
                diffMap.setPixel(x, y, qRgb(255, 0, 0));
                const int dx = std::min(x % kTileSize, kTileSize - 1 - x % kTileSize);
                const int dy = std::min(y % kTileSize, kTileSize - 1 - y % kTileSize);
                const int d = std::min(dx, dy);
                ++buckets[d == 0 ? 0 : d == 1 ? 1 : d == 2 ? 2 : d < 8 ? 3 : 4];
            }
        }
        qDebug().noquote() << QStringLiteral("  INFO %1: differing px by distance to tile edge "
                                             "0:%2 1:%3 2:%4 3-7:%5 8+:%6")
                                  .arg(what).arg(buckets[0]).arg(buckets[1]).arg(buckets[2])
                                  .arg(buckets[3]).arg(buckets[4]);
        const QString dumpDir = qEnvironmentVariable("SPEEDYNOTE_TILE_DEBUG_DIR");
        if (!dumpDir.isEmpty()) {
            const QString base = QDir(dumpDir).filePath(
                QStringLiteral("%1_p%2_s%3").arg(doc).arg(pageIndex + 1).arg(scale));
            stitched.save(base + "_tiles.png");
            single.save(base + "_single.png");
            diffMap.save(base + "_diff.png");
        }
    }
    // Tiles are NOT bit-identical to a whole-page render in general, because
    // MuPDF clips geometry relative to each tile's pixmap, so thin lines
    // crossing a tile edge get slightly different anti-aliasing (synthetic
    // hairline: max 23/255). Images no longer differ: the provider pre-decodes
    // each page's images whole (prewarmImagesLocked) and filters upscales, so
    // every tile samples the same pixmap -- except images too large to
    // pre-decode (> 24 MiB). None of this is visible (checked at 8-10x). What
    // users can see is a SEAM at a tile edge, or a misplaced tile -- so that
    // is what is asserted:
    //  - mean absolute difference stays at noise level (an offset tile or a
    //    gap -- magenta fill -- raises it far above 1 level), and
    //  - no tile boundary has a larger step across it than the single render.
    const double excess = worstSeamExcess(stitched, single, kTileSize);
    const bool exact = seam.differing == 0;
    const bool seamless = seam.meanDiff <= kMaxMeanDiff && excess <= kMaxSeamExcess;
    t.check(exact || seamless,
            what + QStringLiteral(": %1 stitched tiles vs one tile: %2  "
                                  "[one tile %3 ms, tiles %4 ms]")
                       .arg(tiles)
                       .arg(exact ? QStringLiteral("identical")
                                  : QStringLiteral("mean diff %1, max %2/255, seam excess %3")
                                        .arg(seam.meanDiff, 0, 'f', 3)
                                        .arg(seam.maxDiff)
                                        .arg(excess, 0, 'f', 2))
                       .arg(singleMs).arg(tilesMs));

    // Direct path. Only compared where the float DPI round-trips exactly, so
    // the two paths use bit-identical transforms.
    const qreal dpi = scale * 72.0;
    if (static_cast<float>(dpi / 72.0) == static_cast<float>(scale)) {
        const QImage direct = pdf.renderPageToImage(pageIndex, dpi);
        if (direct.size() != pageDevice) {
            t.fail(what + QStringLiteral(": pageSizeAtScale %1x%2 != renderPageToImage %3x%4")
                              .arg(pageDevice.width()).arg(pageDevice.height())
                              .arg(direct.width()).arg(direct.height()));
        } else {
            t.pass(what + ": pageSizeAtScale() == renderPageToImage() size");
            const DiffStats d = diffImages(direct, single);
            t.check(d.maxDiff <= 2,
                    what + QStringLiteral(": tile path ~= renderPageToImage (%1 px differ, max %2)")
                               .arg(d.differing).arg(d.maxDiff));
        }
    }
}

inline void checkEdgesAndCancel(const MuPdfProvider& pdf, int pageIndex,
                                const QString& doc, Tally& t)
{
    const qreal scale = 1.5;
    const QString what = label(doc, pageIndex, scale);
    const QSize pageDevice = pdf.pageSizeAtScale(pageIndex, scale);

    PdfTileRequest edge;
    edge.pageIndex = pageIndex;
    edge.scale = scale;
    edge.deviceRect = QRect(pageDevice.width() - 100, pageDevice.height() - 60, kTileSize, kTileSize);
    t.check(pdf.renderTile(edge).size() == QSize(100, 60), what + ": corner tile clipped to 100x60");

    // Q1.5 = A: tiles are Format_RGB32, so QPainter blits them as copies.
    // RGB32 requires every alpha byte to be 0xff; a stray non-opaque pixel
    // would leak into the backing store on the copy path.
    {
        PdfTileRequest first;
        first.pageIndex = pageIndex;
        first.scale = scale;
        first.deviceRect = QRect(0, 0, kTileSize, kTileSize);
        const QImage tile = pdf.renderTile(first);
        bool opaque = !tile.isNull();
        for (int y = 0; opaque && y < tile.height(); ++y) {
            const auto* line = reinterpret_cast<const QRgb*>(tile.constScanLine(y));
            for (int x = 0; x < tile.width(); ++x) {
                if (qAlpha(line[x]) != 255) {
                    opaque = false;
                    break;
                }
            }
        }
        t.check(tile.format() == QImage::Format_RGB32 && opaque,
                what + ": tile is Format_RGB32 with every alpha byte 0xff");
    }

    PdfTileRequest outside = edge;
    outside.deviceRect = QRect(pageDevice.width() + 10, 0, kTileSize, kTileSize);
    t.check(pdf.renderTile(outside).isNull(), what + ": tile outside the page is null");

    PdfTileRequest invalid = edge;
    invalid.pageIndex = pdf.pageCount();
    t.check(pdf.renderTile(invalid).isNull(), what + ": out-of-range page is null");

    // Cancelled before start: must not render at all.
    PdfRenderCancel token;
    token.cancel();
    PdfTileRequest first;
    first.pageIndex = pageIndex;
    first.scale = 4.0;
    first.deviceRect = QRect(0, 0, kTileSize, kTileSize);
    QElapsedTimer timer;
    timer.start();
    const QImage cancelled = pdf.renderTile(first, &token);
    const qint64 ms = timer.elapsed();
    t.check(cancelled.isNull() && ms < 5,
            what + QStringLiteral(": pre-cancelled tile returns null in %1 ms").arg(ms));

    // Cancelled mid-render (from another thread): must not crash; the result
    // is either null (aborted) or a complete tile (finished first).
    pdf.trimStore();  // drop the display list so the render has work to do
    PdfRenderCancel midToken;
    PdfTileRequest big = first;
    big.scale = 6.0;
    big.deviceRect = QRect(QPoint(0, 0), pdf.pageSizeAtScale(pageIndex, 6.0)).intersected(QRect(0, 0, 4096, 4096));
    std::atomic<bool> started{false};
    std::thread canceller([&] {
        while (!started.load()) {
            std::this_thread::yield();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        midToken.cancel();
    });
    started = true;
    const QImage mid = pdf.renderTile(big, &midToken);
    canceller.join();
    t.check(mid.isNull() || mid.size() == big.deviceRect.size(),
            what + QStringLiteral(": mid-render cancel is safe (%1)")
                       .arg(mid.isNull() ? "aborted" : "finished first"));
}

inline void checkImageRegions(const MuPdfProvider& pdf, int pageIndex,
                              const QString& doc, bool expectImages, Tally& t)
{
    const QString what = label(doc, pageIndex, 2.0);
    const QVector<QRectF> pt = pdf.imageRegionsPt(pageIndex);
    if (!expectImages) {
        t.check(pt.isEmpty(), what + ": vector page has no image regions");
        return;
    }
    if (pt.isEmpty()) {
        t.fail(what + ": expected image regions, found none");
        return;
    }

    const QSizeF size = pdf.pageSize(pageIndex);
    qreal area = 0;
    for (const QRectF& r : pt) {
        area += r.intersected(QRectF(QPointF(0, 0), size)).width()
              * r.intersected(QRectF(QPointF(0, 0), size)).height();
    }
    const qreal coverage = area / (size.width() * size.height());

    // Consistency with the pixel-space API at 144 DPI (scale 2).
    const QVector<QRect> px = pdf.imageRegions(pageIndex, 144.0);
    bool consistent = px.size() == pt.size();
    for (int i = 0; consistent && i < pt.size(); ++i) {
        const QRectF scaled(pt[i].x() * 2, pt[i].y() * 2, pt[i].width() * 2, pt[i].height() * 2);
        consistent = std::abs(scaled.x() - px[i].x()) <= 2 && std::abs(scaled.y() - px[i].y()) <= 2
                  && std::abs(scaled.width() - px[i].width()) <= 2
                  && std::abs(scaled.height() - px[i].height()) <= 2;
    }
    t.check(consistent, what + QStringLiteral(": %1 image region(s), %2% of the page%3, "
                                              "consistent with imageRegions()")
                                   .arg(pt.size()).arg(qRound(coverage * 100))
                                   .arg(coverage >= 0.9 ? " (image-only page)" : ""));
}

/// Informational: display-list reuse should make tiles after the first cheap.
inline void reportDisplayListReuse(const MuPdfProvider& pdf, int pageIndex, const QString& doc)
{
    pdf.trimStore();
    QElapsedTimer timer;
    qint64 times[4] = {};
    for (int i = 0; i < 4; ++i) {
        PdfTileRequest req;
        req.pageIndex = pageIndex;
        req.scale = 2.0;
        req.deviceRect = QRect((i % 2) * kTileSize, (i / 2) * kTileSize, kTileSize, kTileSize);
        timer.start();
        pdf.renderTile(req);
        times[i] = timer.nsecsElapsed() / 1000;
    }
    qDebug().noquote() << QStringLiteral("  INFO %1 p%2: first tile %3 us, next tiles %4 / %5 / %6 us")
                              .arg(doc).arg(pageIndex + 1)
                              .arg(times[0]).arg(times[1]).arg(times[2]).arg(times[3]);
}

// ----------------------------------------------------------------------------
// Documents
// ----------------------------------------------------------------------------

inline void testSynthetic(Tally& t)
{
    qDebug() << "--- Synthetic fixture ---";
    QTemporaryDir dir;
    const QString path = dir.filePath("synthetic.pdf");
    if (!dir.isValid() || !writeSyntheticPdf(path)) {
        t.fail("synthetic: could not create the fixture PDF");
        return;
    }
    MuPdfProvider pdf(path);
    if (!pdf.isValid() || pdf.pageCount() != 2) {
        t.fail("synthetic: fixture did not open with 2 pages");
        return;
    }
    for (int page = 0; page < 2; ++page) {
        for (qreal scale : {1.0, 2.0, 4.17}) {
            checkPageAtScale(pdf, page, scale, "synthetic", t);
        }
        checkImageRegions(pdf, page, "synthetic", false, t);
    }
    checkEdgesAndCancel(pdf, 0, "synthetic", t);
    reportDisplayListReuse(pdf, 0, "synthetic");
}

/// Pick pages that exercise the document: ends, middle, each distinct page
/// size, and the page with the largest image area.
inline QVector<int> samplePages(const MuPdfProvider& pdf, int* imagePage, int* distinctSizes)
{
    const int n = pdf.pageCount();
    QVector<int> pages = {0, n / 2, n - 1};

    std::map<std::pair<int, int>, int> sizes;  // size (half points) -> first page
    const int sizeStep = std::max(1, n / 150);
    for (int i = 0; i < n; i += sizeStep) {
        const QSizeF s = pdf.pageSize(i);
        const auto key = std::make_pair(qRound(s.width() * 2), qRound(s.height() * 2));
        if (sizes.find(key) == sizes.end()) {
            sizes[key] = i;
        }
    }
    *distinctSizes = static_cast<int>(sizes.size());
    int extra = 0;
    for (const auto& entry : sizes) {
        if (extra++ >= 3) break;
        pages.append(entry.second);
    }

    *imagePage = -1;
    qreal bestArea = 0;
    const int imageStep = std::max(1, n / 30);
    for (int i = 0; i < n; i += imageStep) {
        qreal area = 0;
        for (const QRectF& r : pdf.imageRegionsPt(i)) {
            area += r.width() * r.height();
        }
        if (area > bestArea) {
            bestArea = area;
            *imagePage = i;
        }
    }
    if (*imagePage >= 0) {
        pages.append(*imagePage);
    }

    std::sort(pages.begin(), pages.end());
    pages.erase(std::unique(pages.begin(), pages.end()), pages.end());
    return pages;
}

/// Pages whose bounds are not just the MediaBox: rotations, an offset
/// CropBox, a CropBox partly outside the MediaBox, a non-zero MediaBox origin
/// and UserUnit.
inline bool writeOddBoxesPdf(const QString& path)
{
    fz_context* ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    bool ok = true;
    pdf_document* doc = nullptr;
    fz_var(doc);
    fz_try(ctx) {
        doc = pdf_create_document(ctx);
        struct Spec { fz_rect media; int rotate; fz_rect crop; float userUnit; };
        const Spec specs[] = {
            {fz_make_rect(0, 0, 612, 792), 90, fz_empty_rect, 0},
            {fz_make_rect(0, 0, 595.28f, 841.89f), 270, fz_make_rect(10.5f, 20.25f, 300.75f, 400.125f), 0},
            {fz_make_rect(-100, -50, 500, 700), 180, fz_empty_rect, 0},
            {fz_make_rect(0, 0, 400, 300), 0, fz_make_rect(-20, 50, 350, 600), 0},
            {fz_make_rect(0, 0, 200, 100), 0, fz_empty_rect, 2.5f},
        };
        for (const Spec& spec : specs) {
            pdf_obj* resources = pdf_new_dict(ctx, doc, 1);
            fz_buffer* contents = fz_new_buffer(ctx, 64);
            fz_append_string(ctx, contents, "0 g 20 20 50 50 re f\n");
            pdf_obj* page = pdf_add_page(ctx, doc, spec.media, spec.rotate, resources, contents);
            if (!fz_is_empty_rect(spec.crop)) {
                pdf_dict_put_rect(ctx, page, PDF_NAME(CropBox), spec.crop);
            }
            if (spec.userUnit > 0) {
                pdf_dict_put_real(ctx, page, PDF_NAME(UserUnit), spec.userUnit);
            }
            pdf_insert_page(ctx, doc, -1, page);
            pdf_drop_obj(ctx, page);
            pdf_drop_obj(ctx, resources);
            fz_drop_buffer(ctx, contents);
        }
        const QByteArray utf8 = path.toUtf8();
        pdf_save_document(ctx, doc, utf8.constData(), nullptr);
    }
    fz_always(ctx) {
        pdf_drop_document(ctx, doc);
    }
    fz_catch(ctx) {
        ok = false;
    }
    fz_drop_context(ctx);
    return ok;
}

/// pageSize()/pageSizeAtScale() read the page box without loading the page;
/// they must equal fz_load_page() + fz_bound_page() bit for bit, on every page.
inline void checkPageBoundsExact(const QString& path, const QString& doc, Tally& t)
{
    fz_context* ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    if (!ctx) {
        t.fail(doc + ": page bounds: no MuPDF context");
        return;
    }
    fz_register_document_handlers(ctx);
    QVector<fz_rect> exact;
    fz_document* fzdoc = nullptr;
    fz_var(fzdoc);
    fz_try(ctx) {
        const QByteArray utf8 = path.toUtf8();
        fzdoc = fz_open_document(ctx, utf8.constData());
        const int n = fz_count_pages(ctx, fzdoc);
        exact.reserve(n);
        for (int i = 0; i < n; ++i) {
            fz_page* page = fz_load_page(ctx, fzdoc, i);
            exact.append(fz_bound_page(ctx, page));
            fz_drop_page(ctx, page);
        }
    }
    fz_always(ctx) {
        fz_drop_document(ctx, fzdoc);
    }
    fz_catch(ctx) {
        exact.clear();
    }
    fz_drop_context(ctx);

    MuPdfProvider pdf(path);  // fresh: no cached display list answers for it
    if (exact.isEmpty() || exact.size() != pdf.pageCount()) {
        t.fail(doc + ": page bounds: could not load reference bounds");
        return;
    }
    int sizeMismatch = 0;
    int scaleMismatch = 0;
    for (int i = 0; i < exact.size(); ++i) {
        const fz_rect& r = exact[i];
        if (pdf.pageSize(i) != QSizeF(r.x1 - r.x0, r.y1 - r.y0)) {
            ++sizeMismatch;
        }
        for (const float s : {1.0f, 1.37f, 4.17f}) {
            const fz_irect box = fz_round_rect(fz_transform_rect(r, fz_scale(s, s)));
            if (pdf.pageSizeAtScale(i, s) != QSize(box.x1 - box.x0, box.y1 - box.y0)) {
                ++scaleMismatch;
            }
        }
    }
    t.check(sizeMismatch == 0 && scaleMismatch == 0,
            QStringLiteral("%1: pageSize/pageSizeAtScale equal fz_bound_page on all %2 pages "
                           "(%3 size, %4 scaled mismatches)")
                .arg(doc).arg(exact.size()).arg(sizeMismatch).arg(scaleMismatch));
}

inline void testCorpus(Tally& t)
{
    const QString dirPath = qEnvironmentVariable("SPEEDYNOTE_TEST_PDF_DIR");
    if (dirPath.isEmpty()) {
        t.skip("corpus: no --pdf-corpus / SPEEDYNOTE_TEST_PDF_DIR given");
        return;
    }
    const QStringList files = QDir(dirPath).entryList({"*.pdf", "*.PDF"}, QDir::Files, QDir::Name);
    if (files.isEmpty()) {
        t.skip("corpus: no PDFs in " + dirPath);
        return;
    }

    for (const QString& file : files) {
        const QString doc = file.left(24);
        qDebug().noquote() << "--- Corpus:" << file << "---";

        QElapsedTimer timer;
        timer.start();
        MuPdfProvider pdf(QDir(dirPath).filePath(file));
        const qint64 openMs = timer.elapsed();
        if (!pdf.isValid()) {
            t.fail(doc + ": failed to open");
            continue;
        }
        qDebug().noquote() << QStringLiteral("  INFO %1 pages, opened in %2 ms")
                                  .arg(pdf.pageCount()).arg(openMs);

        int imagePage = -1;
        int distinctSizes = 0;
        timer.restart();
        const QVector<int> pages = samplePages(pdf, &imagePage, &distinctSizes);
        qDebug().noquote() << QStringLiteral("  INFO %1 distinct page size(s); sampled pages %2 (%3 ms)")
                                  .arg(distinctSizes)
                                  .arg([&] { QStringList s; for (int p : pages) s << QString::number(p + 1); return s.join(','); }())
                                  .arg(timer.elapsed());

        for (int page : pages) {
            for (qreal scale : {1.0, 2.0, 4.17}) {
                checkPageAtScale(pdf, page, scale, doc, t);
            }
        }
        if (imagePage >= 0) {
            checkImageRegions(pdf, imagePage, doc, true, t);
        } else {
            qDebug().noquote() << "  INFO no image regions found on sampled pages";
        }
        checkEdgesAndCancel(pdf, pages.first(), doc, t);
        reportDisplayListReuse(pdf, pages.last(), doc);
        checkPageBoundsExact(QDir(dirPath).filePath(file), doc, t);
    }
}

/// One A0 poster page (2384 x 3370 pt) with marks in its four corners.
inline bool writeBigPagePdf(const QString& path)
{
    fz_context* ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    bool ok = true;
    pdf_document* doc = nullptr;
    fz_buffer* contents = nullptr;
    pdf_obj* resources = nullptr;
    pdf_obj* page = nullptr;
    fz_var(doc);
    fz_var(contents);
    fz_var(resources);
    fz_var(page);
    fz_try(ctx) {
        doc = pdf_create_document(ctx);
        resources = pdf_new_dict(ctx, doc, 1);
        contents = fz_new_buffer(ctx, 512);
        fz_append_string(ctx, contents,
            "0 g 10 10 100 100 re f 2274 10 100 100 re f "
            "10 3260 100 100 re f 2274 3260 100 100 re f\n");
        page = pdf_add_page(ctx, doc, fz_make_rect(0, 0, 2384, 3370), 0, resources, contents);
        pdf_insert_page(ctx, doc, -1, page);
        const QByteArray utf8 = path.toUtf8();
        pdf_save_document(ctx, doc, utf8.constData(), nullptr);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, page);
        pdf_drop_obj(ctx, resources);
        fz_drop_buffer(ctx, contents);
        pdf_drop_document(ctx, doc);
    }
    fz_catch(ctx) {
        ok = false;
    }
    fz_drop_context(ctx);
    return ok;
}

/// Task 4.6: posters at high zoom -- tiles stay small, so MuPDF's raster
/// budget is never hit and corner tiles render with the right size.
inline void testBigPage(Tally& t)
{
    qDebug() << "--- Big page (A0 poster) ---";
    QTemporaryDir dir;
    const QString path = dir.filePath("poster.pdf");
    if (!writeBigPagePdf(path)) {
        t.fail("big page: could not create the fixture");
        return;
    }
    MuPdfProvider pdf(path);
    const qreal scale = 10.0;  // ~ zoom 750% at DPR 1: a 23840 x 33700 px page
    const QSize pageDevice = pdf.pageSizeAtScale(0, scale);
    t.check(pageDevice == QSize(23840, 33700),
            QStringLiteral("A0 page at scale 10 is %1x%2 device px")
                .arg(pageDevice.width()).arg(pageDevice.height()));

    // The far-corner tile: clipped size and the corner mark present.
    PdfTileRequest corner;
    corner.pageIndex = 0;
    corner.scale = scale;
    corner.deviceRect = QRect((pageDevice.width() / 512) * 512, (pageDevice.height() / 512) * 512, 512, 512);
    QElapsedTimer timer;
    timer.start();
    const QImage tile = pdf.renderTile(corner);
    const qint64 ms = timer.elapsed();
    const QSize expected = corner.deviceRect.intersected(QRect(QPoint(0, 0), pageDevice)).size();
    t.check(tile.size() == expected,
            QStringLiteral("far-corner tile renders clipped to %1x%2 (%3 ms)")
                .arg(expected.width()).arg(expected.height()).arg(ms));
    // PDF space is y-up: the mark at PDF (2274..2374, 10..110) is the
    // bottom-right corner, i.e. device x 22740..23740, y 32600..33600 at
    // scale 10. The tile at (22784, 32768) lies inside it.
    PdfTileRequest mark;
    mark.pageIndex = 0;
    mark.scale = scale;
    mark.deviceRect = QRect(22784, 32768, 512, 512);
    const QImage markTile = pdf.renderTile(mark);
    t.check(!markTile.isNull() && qGray(markTile.pixel(200, 200)) < 64,
            "bottom-right corner mark is rendered (dark) in its tile");
}

/// Task 4.9: page affinity in the scheduler.
inline void testPageAffinity(Tally& t)
{
    qDebug() << "--- Page affinity ---";
    PdfTileScheduler s;
    s.setPageAffinity(true);
    auto job = [](int page, int tx, int priority) {
        PdfTileJob j;
        j.key.path = "doc.pdf";
        j.key.page = page;
        j.key.scaleKey = 7;
        j.key.tx = tx;
        j.key.ty = 0;
        j.priority = priority;
        j.requester = 1;
        return j;
    };
    int threadA = 0;
    int threadB = 0;
    s.enqueue(job(5, 0, 1));
    s.enqueue(job(5, 1, 2));
    PdfTileJob popped;
    std::shared_ptr<PdfRenderCancel> cancel;
    s.popNext(&popped, &cancel, &threadA);  // A takes page 5
    t.check(!s.popNext(&popped, &cancel, &threadB),
            "thread B does not start page 5 while thread A renders it");
    s.enqueue(job(9, 0, 3));
    t.check(s.popNext(&popped, &cancel, &threadB) && popped.key.page == 9,
            "thread B takes another page instead");
    s.finished(popped.key);
    t.check(s.popNext(&popped, &cancel, &threadA) && popped.key.page == 5,
            "thread A continues with its own page");

    PdfTileScheduler off;
    off.setPageAffinity(false);
    off.enqueue(job(5, 0, 1));
    off.enqueue(job(5, 1, 2));
    off.popNext(&popped, &cancel, &threadA);
    t.check(off.popNext(&popped, &cancel, &threadB),
            "with affinity off, both threads take the same page");
}

// ============================================================================
// Phase 2: PdfTileCache core
// ============================================================================

/// Pure geometry: our page/tile math agrees with what MuPDF renders.
inline void testCacheGeometry(Tally& t)
{
    qDebug() << "--- Cache geometry ---";
    QTemporaryDir dir;
    const QString path = dir.filePath("synthetic.pdf");
    if (!writeSyntheticPdf(path)) {
        t.fail("geometry: could not create the fixture PDF");
        return;
    }
    MuPdfProvider pdf(path);

    bool sizesMatch = true;
    QString firstMismatch;
    for (int page = 0; page < pdf.pageCount(); ++page) {
        for (qreal requested : {0.37, 1.0, 1.3333333, 2.0, 2.6666667, 4.17, 9.5}) {
            const qreal s = PdfTileCache::scaleForKey(PdfTileCache::scaleKeyFor(requested));
            const QSize ours = PdfTileCache::pageDeviceSize(pdf.pageSize(page), s);
            const QSize mupdf = pdf.pageSizeAtScale(page, s);
            if (ours != mupdf && firstMismatch.isEmpty()) {
                sizesMatch = false;
                firstMismatch = QStringLiteral(" (p%1 @%2: %3x%4 vs %5x%6)")
                                    .arg(page + 1).arg(s).arg(ours.width()).arg(ours.height())
                                    .arg(mupdf.width()).arg(mupdf.height());
            }
        }
    }
    t.check(sizesMatch, "pageDeviceSize() == MuPDF pageSizeAtScale() at 7 scales" + firstMismatch);

    const qreal s = 2.6666667;
    const qreal back = PdfTileCache::scaleForKey(PdfTileCache::scaleKeyFor(s));
    t.check(std::abs(back - s) / s < 1e-6, "scale key round-trips within 1e-6");

    // Tiles cover the page exactly once.
    const QSize page(1633, 2113);
    qint64 area = 0;
    bool inside = true;
    for (int ty = 0; ty * PdfTileCache::kTileSize < page.height(); ++ty) {
        for (int tx = 0; tx * PdfTileCache::kTileSize < page.width(); ++tx) {
            const QRect r = PdfTileCache::tileDeviceRect(tx, ty, page);
            area += qint64(r.width()) * r.height();
            inside &= QRect(QPoint(0, 0), page).contains(r);
        }
    }
    t.check(inside && area == qint64(page.width()) * page.height(),
            "tile grid covers the page exactly once");

    const QRect range = PdfTileCache::tileRangeFor(QRectF(100.5, 600.2, 700, 300), page);
    t.check(range == QRect(0, 1, 2, 1),
            QStringLiteral("tileRangeFor(fractional rect) = cols %1-%2, rows %3-%4")
                .arg(range.left()).arg(range.right()).arg(range.top()).arg(range.bottom()));
    t.check(PdfTileCache::tileRangeFor(QRectF(-50, -50, 10, 10), page).isNull(),
            "tileRangeFor(rect outside the page) is empty");
}

/// Eviction order and pinning, with a fake clock.
inline void testStoreEviction(Tally& t)
{
    qDebug() << "--- Store eviction ---";
    qint64 fakeNow = 100000;
    PdfTileStore store;
    store.setClock([&fakeNow] { return fakeNow; });
    const qint64 tileBytes = 100 * 100 * 4;
    store.setBudgets(4 * tileBytes, 4 * tileBytes);

    QPixmap pm(100, 100);
    pm.fill(Qt::white);
    auto key = [](qint64 sk, int tx, quint8 style) {
        PdfTileKey k;
        k.path = "doc.pdf";
        k.page = 0;
        k.scaleKey = sk;
        k.tx = tx;
        k.ty = 0;
        k.style = style;
        return k;
    };
    const qint64 current = 2000;
    const qint64 stale = 1000;
    store.markPageCurrent("doc.pdf", 0, current, PdfTileStyle::Light);

    const PdfTileKey a = key(current, 0, PdfTileStyle::Light);
    const PdfTileKey b = key(current, 1, PdfTileStyle::Light);
    const PdfTileKey staleScale = key(stale, 0, PdfTileStyle::Light);
    const PdfTileKey wrongStyle = key(current, 2, PdfTileStyle::DarkInvertAll);
    store.insert(a, pm);
    store.insert(b, pm);
    store.insert(staleScale, pm);
    store.insert(wrongStyle, pm);
    t.check(store.count(false) == 4 && store.bytes(false) == 4 * tileBytes, "4 tiles fill the budget exactly");

    fakeNow += 2 * PdfTileStore::kPinMs;  // nothing pinned any more
    store.markPageCurrent("doc.pdf", 0, current, PdfTileStyle::Light);
    store.find(a, true);  // a is now the most recently used current tile
    fakeNow += 2 * PdfTileStore::kPinMs;
    store.markPageCurrent("doc.pdf", 0, current, PdfTileStyle::Light);

    store.insert(key(current, 3, PdfTileStyle::Light), pm);
    t.check(!store.contains(wrongStyle) && store.contains(staleScale),
            "over budget: the wrong-style tile goes first");
    fakeNow += 2 * PdfTileStore::kPinMs;
    store.insert(key(current, 4, PdfTileStyle::Light), pm);
    t.check(!store.contains(staleScale), "then the stale-scale tile");
    fakeNow += 2 * PdfTileStore::kPinMs;
    store.markPageCurrent("doc.pdf", 0, current, PdfTileStyle::Light);
    store.insert(key(current, 5, PdfTileStyle::Light), pm);
    t.check(!store.contains(b) && store.contains(a),
            "then the least recently used current tile (b), not the touched one (a)");

    // Pinning: everything just used is on screen; the budget overshoots.
    for (int i = 0; i < 4; ++i) {
        store.find(key(current, 2 + i, PdfTileStyle::Light), true);
    }
    store.find(a, true);
    store.insert(key(current, 9, PdfTileStyle::Light), pm);
    t.check(store.count(false) == 5 && store.bytes(false) > store.detailBudget(),
            "pinned tiles are never evicted (budget overshoots instead)");
    t.check(store.pinnedBytes(false) == 5 * tileBytes, "pinnedBytes() counts the 5 on-screen tiles");

    // A prefetched tile arrives unpinned: with everything else on screen it is
    // the one that goes, so prefetching can never push the budget further.
    const PdfTileKey prefetched = key(current, 10, PdfTileStyle::Light);
    store.insert(prefetched, pm, false);
    t.check(!store.contains(prefetched) && store.count(false) == 5,
            "an unpinned (prefetch) insert does not grow an overshooting store");

    // Keeping an image warm (neighbour bases) refreshes its LRU order but does
    // not pin it: only images actually drawn count as on screen.
    {
        PdfTileStore warm;
        warm.setClock([&fakeNow] { return fakeNow; });
        warm.setBudgets(2 * tileBytes, 2 * tileBytes);
        const PdfTileKey x = key(current, 20, PdfTileStyle::Light);
        const PdfTileKey y = key(current, 21, PdfTileStyle::Light);
        warm.insert(x, pm);
        warm.insert(y, pm);
        fakeNow += 2 * PdfTileStore::kPinMs;
        warm.find(x, true, false);  // kept warm
        warm.find(y, true);         // drawn
        warm.insert(key(current, 22, PdfTileStyle::Light), pm, false);
        t.check(!warm.contains(x) && warm.contains(y),
                "a warm (unpinned) touch can be evicted; a drawn (pinned) one cannot");
    }

    fakeNow += 2 * PdfTileStore::kPinMs;
    store.trim();
    t.check(store.count(false) == 0, "trim() drops everything not pinned");
}

/// Queue order, de-duplication, generations, staleness and cancellation.
inline void testScheduler(Tally& t)
{
    qDebug() << "--- Scheduler ---";
    qint64 fakeNow = 0;
    PdfTileScheduler s;
    s.setClock([&fakeNow] { return fakeNow; });
    auto job = [](int tx, int priority, quintptr requester = 1) {
        PdfTileJob j;
        j.key.path = "doc.pdf";
        j.key.page = 0;
        j.key.scaleKey = 7;
        j.key.tx = tx;
        j.key.ty = 0;
        j.priority = priority;
        j.requester = requester;
        return j;
    };

    s.enqueue(job(0, 5));
    s.enqueue(job(1, 1));
    s.enqueue(job(2, 3));
    const bool dedup = !s.enqueue(job(2, 0));  // refresh: becomes most urgent
    t.check(dedup && s.queued() == 3, "re-requesting a queued tile refreshes it instead of duplicating");

    PdfTileJob popped;
    std::shared_ptr<PdfRenderCancel> cancel;
    QVector<int> order;
    while (s.popNext(&popped, &cancel)) {
        order.append(popped.key.tx);
        s.finished(popped.key);
    }
    t.check(order == QVector<int>({2, 1, 0}), "jobs run in priority order (refreshed priority counts)");

    s.enqueue(job(0, 1, 1));
    s.enqueue(job(1, 1, 2));
    s.bumpGeneration(1);
    s.popNext(&popped, &cancel);
    t.check(s.queued() == 0 && popped.requester == 2,
            "bumpGeneration drops only that viewport's queued jobs");
    s.finished(popped.key);

    s.enqueue(job(3, 1));
    fakeNow += PdfTileScheduler::kStaleRequestMs + 1;
    const quint64 dropsBefore = s.staleDrops();
    t.check(!s.popNext(&popped, &cancel) && s.staleDrops() == dropsBefore + 1,
            "requests nobody refreshed for kStaleRequestMs are dropped, not rendered");

    s.enqueue(job(4, 1, 1));
    s.popNext(&popped, &cancel);
    t.check(s.isPending(popped.key) && !s.enqueue(job(4, 1, 1)),
            "an in-flight tile is not queued again");
    s.bumpGeneration(1);
    t.check(cancel->isCancelled(), "bumpGeneration aborts the viewport's in-flight render");
    s.finished(popped.key);
    t.check(!s.isPending(popped.key), "finished() clears the in-flight record");
}

template <typename Pred>
bool waitFor(Pred pred, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!pred()) {
        if (timer.elapsed() > timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(1);
    }
    return true;
}

/// Open file descriptors of this process on @p path (Linux; -1 elsewhere).
inline int openHandlesOn(const QString& path)
{
#ifdef Q_OS_LINUX
    const QString target = QFileInfo(path).canonicalFilePath();
    QDir fds(QStringLiteral("/proc/self/fd"));
    int n = 0;
    for (const QString& fd : fds.entryList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::System)) {
        if (QFileInfo(fds.filePath(fd)).symLinkTarget() == target) {
            ++n;
        }
    }
    return n;
#else
    Q_UNUSED(path)
    return -1;
#endif
}

/// Worker threads keep the PDF open between jobs; closePdfFiles() must
/// close it in idle threads at once (Windows cannot delete or replace an open
/// file), and the next job must simply reopen it.
inline void testReleasePdfFiles(Tally& t)
{
    qDebug() << "--- Releasing worker file handles ---";
    if (openHandlesOn(QCoreApplication::applicationFilePath()) < 0) {
        t.skip("file handles: /proc/self/fd not available on this platform");
        return;
    }
    QTemporaryDir dir;
    const QString path = dir.filePath("handles.pdf");
    if (!writeSyntheticPdf(path)) {
        t.fail("file handles: could not create the fixture PDF");
        return;
    }
    MuPdfProvider pdf(path);
    PdfPageRef ref;
    ref.pdfPath = path;
    ref.pdfPage = 0;
    ref.pageSizePt = pdf.pageSize(0);
    pdf.trimStore();
    const int ownHandles = openHandlesOn(path);  // the provider above

    PdfTileCache cache;
    const quintptr view = 0xC;
    cache.setViewportSize(view, QSize(800, 600));
    const QRectF visible(0, 0, 600, 400);
    using Policy = PdfTileCache::RequestPolicy;
    auto settle = [&](qreal scale) {
        return waitFor([&] {
            return cache.planPage(view, ref, scale, PdfTileStyle::Light, visible, Policy::Full).complete
                   && cache.stats().queued == 0 && cache.stats().inFlight == 0;
        }, 10000);
    };
    t.check(settle(2.0), "file handles: tiles render");
    t.check(openHandlesOn(path) > ownHandles, "file handles: the worker keeps the PDF open while idle");

    ThreadPdfProviders::closePdfFiles(path);
    t.check(openHandlesOn(path) == ownHandles,
            QStringLiteral("file handles: closePdfFiles() closes them in idle threads (%1 open, %2 expected)")
                .arg(openHandlesOn(path)).arg(ownHandles));

    t.check(settle(3.0), "file handles: the next job reopens the PDF and renders");

    // A thread in the middle of a job keeps its provider until the job ends,
    // then closes it by itself (the thumbnail renderer's pattern).
    ThreadPdfProviders::closePdfFiles(path);  // idle tile workers: closed now
    std::atomic<int> stage{0};
    std::thread job([&] {
        {
            const ThreadPdfProviders::Use use;
            PdfProvider* provider = ThreadPdfProviders::get(path);
            const bool opened = provider && provider->isValid() && provider->pageCount() == 2;
            stage.store(opened ? 1 : -1);
            while (stage.load() == 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        stage.store(3);
        // The thread stays alive (its set registered) until told to exit.
        while (stage.load() != 4) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    while (stage.load() == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const bool openedInJob = stage.load() == 1;
    ThreadPdfProviders::closePdfFiles(path);
    const bool keptWhileBusy = openHandlesOn(path) > ownHandles;
    stage.store(2);
    while (stage.load() != 3) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const bool closedAfterJob = openHandlesOn(path) == ownHandles;
    stage.store(4);
    job.join();
    t.check(openedInJob && keptWhileBusy,
            "file handles: a busy thread keeps its provider until its job ends");
    t.check(closedAfterJob, "file handles: ...and closes it when the job ends");
}

/// R1 Phase 3: page sizes read on the workers, so the GUI thread never
/// builds MuPDF's page map (it walks every page object of the file).
inline void testPageSizesFromWorkers(Tally& t)
{
    qDebug() << "--- Page sizes from the workers ---";
    QTemporaryDir dir;
    const QString path = dir.filePath("synthetic.pdf");
    if (!writeSyntheticPdf(path)) {
        t.fail("page sizes: could not create the fixture PDF");
        return;
    }
    MuPdfProvider pdf(path);  // reference sizes
    PdfTileCache cache;
    using Size = PdfTileCache::PageSize;

    QVector<int> announced;
    QObject::connect(&cache, &PdfTileCache::tilesReady, &cache,
                     [&](const QString& p, int page) {
                         if (p == path) announced.append(page);
                     });

    QSizeF size;
    t.check(cache.pageSizePt(path, 1, &size) == Size::Pending, "page sizes: first lookup is pending");
    const bool known = waitFor([&] { return cache.pageSizePt(path, 1, &size) == Size::Known; }, 10000);
    t.check(known && size == pdf.pageSize(1),
            "page sizes: the size arrives and matches the provider's");
    t.check(announced.contains(1) && announced.contains(0),
            "page sizes: tilesReady announces every page of the block");
    const int jobsBefore = cache.stats().queued + cache.stats().inFlight;
    t.check(cache.pageSizePt(path, 0, &size) == Size::Known && size == pdf.pageSize(0)
                && cache.stats().queued + cache.stats().inFlight == jobsBefore,
            "page sizes: the rest of the block comes with it, no new job");
    t.check(cache.pageSizePt(path, 2, &size) == Size::Unavailable
                && cache.pageSizePt(path, 900, &size) == Size::Unavailable,
            "page sizes: past the last page is unavailable at once");

    const QString missing = dir.filePath("missing.pdf");
    cache.pageSizePt(missing, 0, &size);
    t.check(waitFor([&] { return cache.pageSizePt(missing, 0, &size) == Size::Unavailable; }, 10000),
            "page sizes: an unopenable file resolves to unavailable, not pending forever");

    cache.dropPdf(path);
    t.check(cache.pageSizePt(path, 1, &size) == Size::Pending,
            "page sizes: dropPdf() forgets them (a replaced file is read again)");
    waitFor([&] { return cache.pageSizePt(path, 1, &size) == Size::Known; }, 10000);
    t.check(cache.stats().guiThreadRenders == 0, "page sizes: never read on the GUI thread");
}

/// The whole pipeline with real worker threads.
inline void testCacheEndToEnd(Tally& t)
{
    qDebug() << "--- Cache end to end ---";
    QTemporaryDir dir;
    const QString path = dir.filePath("synthetic.pdf");
    if (!writeSyntheticPdf(path)) {
        t.fail("end-to-end: could not create the fixture PDF");
        return;
    }
    MuPdfProvider pdf(path);
    PdfTileCache cache;
    const quintptr viewA = 0xA;
    const quintptr viewB = 0xB;
    cache.setViewportSize(viewA, QSize(1600, 1000));

    PdfPageRef ref;
    ref.pdfPath = path;
    ref.pdfPage = 0;
    ref.pageSizePt = pdf.pageSize(0);
    const QRectF visible(0, 0, 1000, 700);
    using Policy = PdfTileCache::RequestPolicy;

    // A viewport re-plans on every tilesReady; emulate that.
    auto settle = [&](quintptr view, qreal scale, quint8 style, int timeoutMs = 10000) {
        return waitFor([&] {
            const auto plan = cache.planPage(view, ref, scale, style, visible, Policy::Full);
            return plan.complete && !plan.base.isNull() && !plan.baseIsPlaceholder;
        }, timeoutMs);
    };

    // Task 4.9: warming up opens the PDF on the workers but renders/stores nothing.
    cache.warmUp(path);
    const bool warmed = waitFor([&] { return cache.stats().queued == 0 && cache.stats().inFlight == 0; }, 10000);
    QCoreApplication::processEvents();
    t.check(warmed && cache.stats().detailTiles == 0 && cache.stats().baseImages == 0
                && cache.stats().rendered == 0,
            "warmUp() opens the PDF without rendering or storing anything");

    const auto first = cache.planPage(viewA, ref, 2.0, PdfTileStyle::Light, visible, Policy::Full);
    t.check(first.exact.isEmpty() && first.base.isNull() && !first.complete,
            "first plan: nothing resident yet, work queued");

    QElapsedTimer timer;
    timer.start();
    const bool arrived = settle(viewA, 2.0, PdfTileStyle::Light);
    const qint64 arrivedMs = timer.elapsed();
    t.check(arrived, QStringLiteral("tiles and base arrive (%1 ms)").arg(arrivedMs));

    const auto plan = cache.planPage(viewA, ref, 2.0, PdfTileStyle::Light, visible, Policy::Full);
    const QRect range = PdfTileCache::tileRangeFor(visible, PdfTileCache::pageDeviceSize(ref.pageSizePt, 2.0));
    t.check(plan.exact.size() == range.width() * range.height(),
            QStringLiteral("plan has all %1 visible exact tiles").arg(range.width() * range.height()));

    if (!plan.exact.isEmpty()) {
        PdfTileRequest req;
        req.pageIndex = 0;
        req.scale = PdfTileCache::scaleForKey(PdfTileCache::scaleKeyFor(2.0));
        req.deviceRect = plan.exact.first().first;
        const DiffStats d = diffImages(plan.exact.first().second.toImage(), pdf.renderTile(req));
        t.check(d.differing == 0, "a cached tile is identical to a direct renderTile()");
    }

    // Zoom: old tiles become placeholders until the new scale arrives.
    const auto zoomed = cache.planPage(viewA, ref, 2.5, PdfTileStyle::Light, visible, Policy::Full);
    t.check(!zoomed.complete && !zoomed.placeholders.isEmpty() && !zoomed.base.isNull(),
            QStringLiteral("after a zoom: %1 placeholder tile(s) + base until new tiles arrive")
                .arg(zoomed.placeholders.size()));
    t.check(settle(viewA, 2.5, PdfTileStyle::Light), "new-scale tiles arrive");

    // With tiles at 2.0 and 2.5 resident, zooming to 3.0 uses only the closer
    // 2.5 tiles: they cover the view, so the 2.0 ones are neither drawn nor
    // touched (touching pins them and kept whole zoom histories resident).
    {
        const auto third = cache.planPage(viewA, ref, 3.0, PdfTileStyle::Light, visible, Policy::Full);
        const qreal f = PdfTileCache::scaleForKey(PdfTileCache::scaleKeyFor(3.0))
                        / PdfTileCache::scaleForKey(PdfTileCache::scaleKeyFor(2.5));
        const QRectF visibleAt25(0, 0, visible.width() / f, visible.height() / f);
        const QRect covering = PdfTileCache::tileRangeFor(
            visibleAt25, PdfTileCache::pageDeviceSize(ref.pageSizePt, 2.5));
        t.check(third.placeholders.size() == covering.width() * covering.height(),
                QStringLiteral("placeholders come only from the closest covering scale (%1, expected %2)")
                    .arg(third.placeholders.size())
                    .arg(covering.width() * covering.height()));
        t.check(settle(viewA, 3.0, PdfTileStyle::Light), "3.0 tiles arrive");
        cache.planPage(viewA, ref, 2.5, PdfTileStyle::Light, visible, Policy::Full);  // back to 2.5
    }

    // Dark mode: light tiles are placeholders; dark tiles are inverted.
    const auto dark = cache.planPage(viewA, ref, 2.5, PdfTileStyle::DarkInvertAll, visible, Policy::Full);
    t.check(!dark.complete && !dark.placeholders.isEmpty() && dark.baseIsPlaceholder,
            "after a dark-mode switch: light tiles and base stand in");
    t.check(settle(viewA, 2.5, PdfTileStyle::DarkInvertAll), "dark tiles arrive");
    {
        const auto darkPlan = cache.planPage(viewA, ref, 2.5, PdfTileStyle::DarkInvertAll, visible, Policy::Full);
        // Tile (0,0) starts with the page's white top-left margin.
        const QImage img = darkPlan.exact.isEmpty() ? QImage() : darkPlan.exact.first().second.toImage();
        t.check(!img.isNull() && qGray(img.pixel(5, 5)) < 64,
                "dark tiles are inverted (white margin renders dark)");
        t.check(!darkPlan.exact.isEmpty() && !darkPlan.exact.first().second.hasAlphaChannel(),
                "dark tiles stay opaque after inversion");
    }

    // A second viewport on the same document shares the tiles.
    const int residentBefore = cache.stats().detailTiles;
    const auto shared = cache.planPage(viewB, ref, 2.5, PdfTileStyle::DarkInvertAll, visible, Policy::Full);
    t.check(shared.complete && cache.stats().detailTiles == residentBefore,
            "a second viewport reuses the resident tiles (nothing re-rendered)");

    // Zoomed out far enough, the base image is the final image.
    const auto small = cache.planPage(viewA, ref, 0.5, PdfTileStyle::DarkInvertAll, QRectF(0, 0, 400, 400), Policy::Full);
    t.check(small.baseIsFinal && small.complete && small.exact.isEmpty(),
            "page smaller than the base image: base is final, no tiles");

    const PdfTileCache::Stats stats = cache.stats();
    qDebug().noquote() << QStringLiteral("  INFO rendered %1, mean %2 ms, %3 thread(s), stale drops %4, "
                                         "aborts %5, detail %6 KB / %7 KB")
                              .arg(stats.rendered).arg(stats.meanRenderMs, 0, 'f', 2)
                              .arg(stats.workerThreads).arg(stats.staleDrops).arg(stats.aborts)
                              .arg(stats.detailBytes / 1024).arg(stats.detailBudget / 1024);
    t.check(stats.guiThreadRenders == 0, "no render ran on the GUI thread");

    cache.dropPdf(path);
    const auto dropped = cache.planPage(viewA, ref, 2.5, PdfTileStyle::DarkInvertAll, visible, Policy::None);
    t.check(dropped.exact.isEmpty() && dropped.base.isNull() && cache.stats().detailTiles == 0,
            "dropPdf() forgets every tile of that PDF");
    cache.removeViewport(viewA);
    cache.removeViewport(viewB);
}

inline bool runAllTests()
{
    qDebug() << "";
    qDebug() << "========================================";
    qDebug() << "   PDF Tile Rendering Tests (R2)";
    qDebug() << "========================================";

    QElapsedTimer timer;
    timer.start();
    Tally t;
    testSynthetic(t);
    testCorpus(t);
    testCacheGeometry(t);
    testStoreEviction(t);
    testScheduler(t);
    testCacheEndToEnd(t);
    testPageSizesFromWorkers(t);
    testReleasePdfFiles(t);
    testBigPage(t);
    testPageAffinity(t);
    {
        qDebug() << "--- Page bounds without loading the page ---";
        QTemporaryDir dir;
        const QString odd = dir.filePath("odd-boxes.pdf");
        if (writeOddBoxesPdf(odd)) {
            checkPageBoundsExact(odd, QStringLiteral("odd boxes"), t);
        } else {
            t.fail("odd boxes: could not create the fixture PDF");
        }
        const QString synthetic = dir.filePath("synthetic.pdf");
        if (writeSyntheticPdf(synthetic)) {
            checkPageBoundsExact(synthetic, QStringLiteral("synthetic"), t);
        }
    }

    qDebug() << "";
    qDebug().noquote() << QStringLiteral("Passed %1, failed %2, skipped %3 (%4 s)")
                              .arg(t.passed).arg(t.failed).arg(t.skipped)
                              .arg(timer.elapsed() / 1000.0, 0, 'f', 1);
    qDebug() << (t.failed == 0 ? "✅ PDF tile tests passed" : "❌ PDF tile tests failed");
    qDebug() << "========================================";
    return t.failed == 0;
}

} // namespace PdfTileTests
