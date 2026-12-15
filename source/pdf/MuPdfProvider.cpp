// ============================================================================
// MuPdfProvider - MuPDF implementation of PdfProvider
// ============================================================================

#include "MuPdfProvider.h"

#include "MuPdfLocks.h"

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <QDebug>
#include <QFile>
#include <QElapsedTimer>
#include <QMutexLocker>
#include <cstdio>

// CJK detection shared with PdfSearchEngine / DocumentViewport / OCR engines
// so the "one PdfTextBox per CJK glyph" rule below stays consistent with the
// space-joining heuristics used elsewhere.
#include "../ocr/OcrTextBlock.h"

// ============================================================================
// Construction / Destruction
// ============================================================================

static constexpr size_t SN_MUPDF_STORE_MAX = 32 << 20; // 32 MiB

MuPdfProvider::MuPdfProvider(const QString& pdfPath)
    : m_path(pdfPath)
{
    // Create MuPDF context. BUG-Q003: the shared lock handlers are mandatory —
    // MuPDF's OpenJPEG/HarfBuzz/FreeType globals are only safe when every
    // context in the process serialises through the same mutexes.
    m_ctx = fz_new_context(nullptr, snMuPdfLocks(), SN_MUPDF_STORE_MAX);
    if (!m_ctx) {
        qWarning() << "MuPdfProvider: Failed to create MuPDF context";
        return;
    }
    
    // Resample images with MuPDF's filtered scaler when enlarging too, not only
    // when shrinking (MuPDF's default). Otherwise upscaled images go through
    // the affine painter, which steps source coordinates from each clip's
    // origin: with R2 tiles, an image enlarged by an exact factor can shift by
    // one device pixel at a tile edge (measured: a 2x photo cover). The scaler
    // samples relative to the image, so tiles stitch bit-identically; the
    // visual result is indistinguishable (compared at 4-10x).
    // Limited to destinations up to 8 MP: for images MuPDF cannot clip-scale
    // (rotated ones) the scaler allocates the whole destination, which at
    // extreme zoom must not happen. Larger ones keep MuPDF's default policy.
    fz_tune_image_scale(m_ctx, [](void*, int dstW, int dstH, int srcW, int srcH) -> int {
        constexpr qint64 kMaxUpscaleDestPixels = 8LL * 1024 * 1024;
        if (dstW < srcW && dstH < srcH) {
            return 1;  // MuPDF's default: always filter downscales
        }
        return qint64(dstW) * qint64(dstH) <= kMaxUpscaleDestPixels ? 1 : 0;
    }, nullptr);

    // Register document handlers (PDF, XPS, etc.)
    fz_try(m_ctx) {
        fz_register_document_handlers(m_ctx);
    }
    fz_catch(m_ctx) {
        qWarning() << "MuPdfProvider: Failed to register document handlers";
        fz_drop_context(m_ctx);
        m_ctx = nullptr;
        return;
    }
    
    // Open the document
    QByteArray pathUtf8 = pdfPath.toUtf8();
    fz_try(m_ctx) {
        m_doc = fz_open_document(m_ctx, pathUtf8.constData());
    }
    fz_catch(m_ctx) {
        qWarning() << "MuPdfProvider: Failed to open" << pdfPath 
                   << "-" << fz_caught_message(m_ctx);
        // FIX: Drop context to prevent memory leak when document fails to open
        fz_drop_context(m_ctx);
        m_ctx = nullptr;
        return;
    }
    
    // Cache page count
    fz_try(m_ctx) {
        m_pageCount = fz_count_pages(m_ctx, m_doc);
    }
    fz_catch(m_ctx) {
        qWarning() << "MuPdfProvider: Failed to get page count";
        m_pageCount = 0;
    }
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "MuPdfProvider: Loaded" << pdfPath << "with" << m_pageCount << "pages";
    #endif
}

MuPdfProvider::~MuPdfProvider()
{
    // Display lists hold references into the document and context.
    if (m_ctx) {
        clearDisplayListsLocked();
    }
    if (m_doc) {
        fz_drop_document(m_ctx, m_doc);
        m_doc = nullptr;
    }
    if (m_ctx) {
        fz_drop_context(m_ctx);
        m_ctx = nullptr;
    }
}

// ============================================================================
// Document Info
// ============================================================================

bool MuPdfProvider::isValid() const
{
    return m_ctx != nullptr && m_doc != nullptr && m_pageCount > 0;
}

bool MuPdfProvider::isLocked() const
{
    if (!m_doc) return false;
    
    // Check if document needs password
    int needs = fz_needs_password(m_ctx, m_doc);
    return needs != 0;
}

int MuPdfProvider::pageCount() const
{
    return m_pageCount;
}

QString MuPdfProvider::title() const
{
    return getMetadata("info:Title");
}

QString MuPdfProvider::author() const
{
    return getMetadata("info:Author");
}

QString MuPdfProvider::subject() const
{
    return getMetadata("info:Subject");
}

QString MuPdfProvider::filePath() const
{
    return m_path;
}

QString MuPdfProvider::getMetadata(const char* key) const
{
    if (!isValid()) return QString();
    
    char buf[256] = {0};
    fz_try(m_ctx) {
        fz_lookup_metadata(m_ctx, m_doc, key, buf, sizeof(buf));
    }
    fz_catch(m_ctx) {
        return QString();
    }
    
    return QString::fromUtf8(buf);
}

// ============================================================================
// Outline (Table of Contents)
// ============================================================================

bool MuPdfProvider::hasOutline() const
{
    if (!isValid()) return false;
    
    fz_outline* ol = nullptr;
    fz_try(m_ctx) {
        ol = fz_load_outline(m_ctx, m_doc);
    }
    fz_catch(m_ctx) {
        return false;
    }
    
    bool has = (ol != nullptr);
    if (ol) {
        fz_drop_outline(m_ctx, ol);
    }
    return has;
}

QVector<PdfOutlineItem> MuPdfProvider::outline() const
{
    if (!isValid()) return {};
    
    fz_outline* ol = nullptr;
    fz_try(m_ctx) {
        ol = fz_load_outline(m_ctx, m_doc);
    }
    fz_catch(m_ctx) {
        return {};
    }
    
    QVector<PdfOutlineItem> result = convertOutline(ol);
    
    if (ol) {
        fz_drop_outline(m_ctx, ol);
    }
    
    return result;
}

QVector<PdfOutlineItem> MuPdfProvider::convertOutline(fz_outline* ol) const
{
    QVector<PdfOutlineItem> items;
    
    while (ol) {
        PdfOutlineItem item;
        QString rawTitle = QString::fromUtf8(ol->title ? ol->title : "");
        QString cleaned;
        cleaned.reserve(rawTitle.size());
        for (const QChar ch : rawTitle) {
            if (ch.isPrint() && ch != QChar(0xFFFD)) {
                cleaned.append(ch);
            }
        }
        item.title = cleaned.trimmed();
        item.isOpen = ol->is_open;
        
        // Get destination page
        if (ol->page.page >= 0) {
            item.targetPage = ol->page.page;
        } else {
            item.targetPage = -1;
        }
        
        // Convert children recursively
        if (ol->down) {
            item.children = convertOutline(ol->down);
        }
        
        items.append(item);
        ol = ol->next;
    }
    
    return items;
}

// ============================================================================
// Page Info
// ============================================================================

QSizeF MuPdfProvider::pageSize(int pageIndex) const
{
    QMutexLocker locker(&m_mutex);
    
    if (!isValid() || pageIndex < 0 || pageIndex >= m_pageCount) {
        return QSizeF();
    }
    
    PageBox bounds;
    if (!pageBoundsLocked(pageIndex, &bounds)) {
        return QSizeF();
    }
    return QSizeF(bounds.x1 - bounds.x0, bounds.y1 - bounds.y0);
}

bool MuPdfProvider::pageBoundsLocked(int pageIndex, PageBox* out) const
{
    fz_rect r = fz_empty_rect;
    const auto done = [&] {
        *out = PageBox{r.x0, r.y0, r.x1, r.y1};
        return true;
    };
    // PDF: read the page box from the page object. This is the same
    // computation fz_bound_page() does (pdf_bound_page -> the page object's
    // CropBox/MediaBox, Rotate and UserUnit), so the result is identical, but
    // it skips fz_load_page(), which also loads annotations and links.
    // Document::createPagesForPdf() asks for every page's size on the GUI
    // thread: 260 -> 95 ms for a 3651-page PDF on a Celeron N4000.
    if (pdf_document* pdf = pdf_specifics(m_ctx, m_doc)) {
        bool ok = true;
        fz_try(m_ctx) {
            fz_rect box;
            fz_matrix ctm;
            pdf_page_obj_transform(m_ctx, pdf_lookup_page_obj(m_ctx, pdf, pageIndex), &box, &ctm);
            r = fz_transform_rect(box, ctm);
        }
        fz_catch(m_ctx) {
            ok = false;
        }
        if (ok) {
            return done();
        }
        // Fall through: let a full page load try (it may repair the file).
    }

    fz_page* page = nullptr;
    fz_var(page);
    fz_try(m_ctx) {
        page = fz_load_page(m_ctx, m_doc, pageIndex);
        r = fz_bound_page(m_ctx, page);
    }
    fz_always(m_ctx) {
        fz_drop_page(m_ctx, page);
    }
    fz_catch(m_ctx) {
        return false;
    }
    return done();
}

// ============================================================================
// Rendering
// ============================================================================

namespace {

/**
 * @brief The pixel/axis budget for a single rasterisation.
 *
 * Guards the raster backend against pathological page or region geometries.
 * It is applied to whatever is being rasterised -- a whole page in the
 * non-tiled path, one visible region in the tiled path -- so the tiled path can
 * afford a much higher DPI without ever approaching this ceiling.
 */
constexpr int    kMaxRasterAxis   = 30000;              // raster-backend safe
constexpr qint64 kMaxRasterPixels = 64LL * 1024 * 1024; // ~64 MP (~256 MB BGRA)

bool rasterWithinBudget(int width, int height)
{
    if (width <= 0 || height <= 0)
        return false;
    if (width > kMaxRasterAxis || height > kMaxRasterAxis)
        return false;
    return qint64(width) * qint64(height) <= kMaxRasterPixels;
}

/**
 * @brief Copy a BGRA MuPDF pixmap row by row into a fresh QImage.
 *
 * Fills @p out and throws (via fz_throw) on failure, so it must be called
 * inside an fz_try block -- it cannot return a value early without skipping the
 * enclosing fz_always cleanup.
 */
void pixmapToQImageInto(fz_context* ctx, fz_pixmap* pix, QImage& out)
{
    const int width = fz_pixmap_width(ctx, pix);
    const int height = fz_pixmap_height(ctx, pix);
    const int stride = fz_pixmap_stride(ctx, pix);
    unsigned char* samples = fz_pixmap_samples(ctx, pix);

    // Verify data is valid before copy
    if (!samples || stride < width * 4) {
        qWarning() << "MuPdfProvider: Invalid pixmap data - samples:" << (samples ? "valid" : "null")
                   << "stride:" << stride << "expected:" << (width * 4);
        fz_throw(ctx, FZ_ERROR_GENERIC, "Invalid pixmap data");
    }

    // Use Format_ARGB32 which matches BGRA byte order on little-endian (ARM)
    out = QImage(width, height, QImage::Format_ARGB32);
    if (out.isNull()) {
        qWarning() << "MuPdfProvider: Failed to allocate QImage" << width << "x" << height;
        fz_throw(ctx, FZ_ERROR_GENERIC, "Failed to allocate QImage");
    }

    // Copy row by row, using QImage's bytesPerLine for destination stride
    for (int y = 0; y < height; ++y) {
        unsigned char* dst = out.scanLine(y);
        const unsigned char* src = samples + y * stride;
        // Use memmove instead of memcpy for safety with potential overlap/alignment
        memmove(dst, src, width * 4);
    }
}

} // namespace

QImage MuPdfProvider::renderPageToImage(int pageIndex, qreal dpi) const
{
    // Thread safety: MuPDF context is not thread-safe, so we need to serialize access
    // This is especially important on Android where main thread sync renders can
    // overlap with background async renders (BUG-A006)
    QMutexLocker locker(&m_mutex);
    
    if (!isValid() || pageIndex < 0 || pageIndex >= m_pageCount) {
        return QImage();
    }
    
    // Additional safety check for context
    if (!m_ctx || !m_doc) {
        qWarning() << "MuPdfProvider: Context or document is null";
        return QImage();
    }
    
    // Scale factor: PDF points are 72 dpi
    float scale = dpi / 72.0f;
    
    fz_page* page = nullptr;
    fz_pixmap* pix = nullptr;
    fz_device* dev = nullptr;
    QImage result;
    
    fz_try(m_ctx) {
        // Load page
        page = fz_load_page(m_ctx, m_doc, pageIndex);
        if (!page) {
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Failed to load page %d", pageIndex);
        }
        
        // Create transformation matrix
        fz_matrix ctm = fz_scale(scale, scale);
        
        // Get page bounds at this scale
        fz_rect bounds = fz_bound_page(m_ctx, page);
        fz_irect bbox = fz_round_rect(fz_transform_rect(bounds, ctm));
        
        // Bounds guard. Render DPI is already capped upstream (effectivePdfDpi()
        // caps at 300 DPI), so a full-page render is inherently memory-bounded by
        // the page's physical size. We only reject degenerate bounds and
        // genuinely pathological (poster-sized) pages here. The previous per-axis
        // 10000 px limit wrongly blanked tall/narrow pages (e.g. 2112 x 10328) at
        // >120% zoom; we keep full resolution so clarity is preserved.
        const int imgWidth  = bbox.x1 - bbox.x0;
        const int imgHeight = bbox.y1 - bbox.y0;
        if (!rasterWithinBudget(imgWidth, imgHeight)) {
            qWarning() << "MuPdfProvider: Invalid page bounds" << imgWidth << "x" << imgHeight;
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Invalid page bounds");
        }
        
        // Create pixmap (BGRA for Qt compatibility)
        pix = fz_new_pixmap_with_bbox(m_ctx, fz_device_bgr(m_ctx), bbox, nullptr, 1);
        if (!pix) {
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Failed to create pixmap");
        }
        fz_clear_pixmap_with_value(m_ctx, pix, 255); // White background
        
        // Render page to pixmap
        dev = fz_new_draw_device(m_ctx, ctm, pix);
        if (!dev) {
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Failed to create draw device");
        }
        fz_run_page(m_ctx, page, dev, fz_identity, nullptr);
        fz_close_device(m_ctx, dev);
        fz_drop_device(m_ctx, dev);
        dev = nullptr;
        
        // Convert to QImage
        pixmapToQImageInto(m_ctx, pix, result);
    }
    fz_always(m_ctx) {
        // Drop the device here too: a throw from fz_run_page() used to leak it.
        if (dev) fz_drop_device(m_ctx, dev);
        if (pix) fz_drop_pixmap(m_ctx, pix);
        if (page) fz_drop_page(m_ctx, page);
    }
    fz_catch(m_ctx) {
        qWarning() << "MuPdfProvider: Render failed for page" << pageIndex 
                   << "-" << fz_caught_message(m_ctx);
        return QImage();
    }
    
    return result;
}

QImage MuPdfProvider::renderPageRegionToImage(int pageIndex, qreal dpi,
                                              const QRectF& clipRegionPt) const
{
    // Same serialisation rules as the whole-page render: one MuPDF context is
    // not thread-safe, and tiles are rendered on worker threads while the main
    // thread may render synchronously.
    QMutexLocker locker(&m_mutex);

    if (!isValid() || pageIndex < 0 || pageIndex >= m_pageCount) {
        return QImage();
    }
    if (clipRegionPt.width() <= 0.0 || clipRegionPt.height() <= 0.0) {
        return QImage();
    }
    if (!m_ctx || !m_doc) {
        qWarning() << "MuPdfProvider: Context or document is null";
        return QImage();
    }

    const float scale = static_cast<float>(dpi / 72.0);

    fz_page* page = nullptr;
    fz_pixmap* pix = nullptr;
    fz_device* dev = nullptr;
    QImage result;

    fz_try(m_ctx) {
        page = fz_load_page(m_ctx, m_doc, pageIndex);
        if (!page) {
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Failed to load page %d", pageIndex);
        }

        // fz_bound_page() returns the page rectangle in MuPDF page space, which
        // is Y-down; our clip is relative to that rectangle's top-left corner.
        const fz_rect bounds = fz_bound_page(m_ctx, page);
        fz_rect clip = fz_make_rect(
            bounds.x0 + static_cast<float>(clipRegionPt.x()),
            bounds.y0 + static_cast<float>(clipRegionPt.y()),
            bounds.x0 + static_cast<float>(clipRegionPt.x() + clipRegionPt.width()),
            bounds.y0 + static_cast<float>(clipRegionPt.y() + clipRegionPt.height()));
        clip = fz_intersect_rect(clip, bounds);
        if (fz_is_empty_rect(clip)) {
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Clip region is empty or outside the page");
        }

        // Scale first, then shift the requested region's top-left corner onto
        // the origin -- so the pixmap only ever holds that region.
        fz_matrix ctm = fz_scale(scale, scale);
        ctm.e -= clip.x0 * scale;
        ctm.f -= clip.y0 * scale;

        const fz_irect bbox = fz_round_rect(fz_transform_rect(clip, ctm));
        const int imgWidth  = bbox.x1 - bbox.x0;
        const int imgHeight = bbox.y1 - bbox.y0;
        // The budget applies to this region instead of the whole page, which is
        // exactly why the tiled path can render far above the whole-page DPI cap.
        if (!rasterWithinBudget(imgWidth, imgHeight)) {
            qWarning() << "MuPdfProvider: Region too large" << imgWidth << "x" << imgHeight
                       << "at" << dpi << "DPI";
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Region exceeds the raster budget");
        }

        pix = fz_new_pixmap_with_bbox(m_ctx, fz_device_bgr(m_ctx), bbox, nullptr, 1);
        if (!pix) {
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Failed to create pixmap");
        }
        fz_clear_pixmap_with_value(m_ctx, pix, 255); // White background

        dev = fz_new_draw_device(m_ctx, ctm, pix);
        if (!dev) {
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Failed to create draw device");
        }
        fz_run_page(m_ctx, page, dev, fz_identity, nullptr);
        fz_close_device(m_ctx, dev);
        fz_drop_device(m_ctx, dev);
        dev = nullptr;

        pixmapToQImageInto(m_ctx, pix, result);
    }
    fz_always(m_ctx) {
        if (dev) fz_drop_device(m_ctx, dev);
        if (pix) fz_drop_pixmap(m_ctx, pix);
        if (page) fz_drop_page(m_ctx, page);
    }
    fz_catch(m_ctx) {
        qWarning() << "MuPdfProvider: Region render failed for page" << pageIndex
                   << "at" << dpi << "DPI -" << fz_caught_message(m_ctx);
        return QImage();
    }

    return result;
}

// ============================================================================
// Store Management
// ============================================================================

void MuPdfProvider::trimStore() const
{
    QMutexLocker locker(&m_mutex);
    if (m_ctx) {
        // Display lists keep fonts/images referenced, so release them first or
        // the store cannot actually shrink.
        clearDisplayListsLocked();
        fz_shrink_store(m_ctx, 0);
    }
}

// ============================================================================
// Tiled Rendering (R2)
// ============================================================================

struct MuPdfProvider::RenderCookie {
    fz_cookie cookie = {};
};

void MuPdfProvider::clearDisplayListsLocked() const
{
    for (const CachedDisplayList& entry : m_displayLists) {
        fz_drop_display_list(m_ctx, entry.list);
    }
    m_displayLists.clear();
    m_prewarmedPage = -1;
    m_prewarmedScale = 0.0f;
}

namespace {

// Full decodes larger than this are left to MuPDF's sub-area path: they would
// not fit the per-context store (32 MiB) anyway, and a poster-sized image must
// not be decoded whole just to avoid a sub-pixel resampling difference.
constexpr qint64 kMaxPrewarmBytes = 24LL * 1024 * 1024;

void prewarmImage(fz_context* ctx, fz_image* image, fz_matrix ctm)
{
    if (!image || image->w <= 0 || image->h <= 0) {
        return;
    }
    // Same matrix the draw device hands to fz_get_pixmap_from_image() (it
    // grid-fits non-Type3 images), hence the same l2factor and store key.
    fz_matrix m = fz_gridfit_matrix(0, ctm);

    // Mirror MuPDF's l2factor choice to estimate the decoded size up front.
    const float dw = std::sqrt(m.a * m.a + m.b * m.b);
    const float dh = std::sqrt(m.c * m.c + m.d * m.d);
    int l2 = 0;
    while ((image->w >> (l2 + 1)) >= dw + 2 && (image->h >> (l2 + 1)) >= dh + 2 && l2 < 6) {
        ++l2;
    }
    const qint64 bytes = qint64(image->w >> l2) * qint64(image->h >> l2) * qMax<int>(image->n, 1);
    if (bytes > kMaxPrewarmBytes) {
        return;
    }

    fz_pixmap* pix = nullptr;
    fz_var(pix);
    int w = 0;
    int h = 0;
    fz_try(ctx) {
        pix = fz_get_pixmap_from_image(ctx, image, nullptr, &m, &w, &h);
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, pix);  // the store keeps its own reference
    }
    fz_catch(ctx) {
        // Not fatal: tiles fall back to sub-area decoding.
        qWarning() << "MuPdfProvider: image prewarm failed -" << fz_caught_message(ctx);
    }
}

struct ImagePrewarmer {
    fz_device super;  // must be first member
    int images = 0;           // trace only
    double sourcePixels = 0;  // trace only: source image pixels seen
};

void notePrewarm(fz_device* dev, const fz_image* image)
{
    auto* p = reinterpret_cast<ImagePrewarmer*>(dev);
    ++p->images;
    p->sourcePixels += double(image->w) * image->h;
}

void prewarm_fill_image(fz_context* ctx, fz_device* dev, fz_image* image, fz_matrix ctm,
                        float, fz_color_params)
{
    notePrewarm(dev, image);
    prewarmImage(ctx, image, ctm);
}

void prewarm_fill_image_mask(fz_context* ctx, fz_device* dev, fz_image* image, fz_matrix ctm,
                             fz_colorspace*, const float*, float, fz_color_params)
{
    notePrewarm(dev, image);
    prewarmImage(ctx, image, ctm);
}

/// SPEEDYNOTE_TILE_TRACE=1: per-step timings of renderTile() on stderr.
bool tileTraceOn()
{
    static const bool on = qEnvironmentVariableIntValue("SPEEDYNOTE_TILE_TRACE") != 0;
    return on;
}

} // namespace

void MuPdfProvider::prewarmImagesLocked(fz_display_list* list, int pageIndex, float scale,
                                        float originX, float originY, RenderCookie* rc) const
{
    if (m_prewarmedPage == pageIndex && m_prewarmedScale == scale) {
        return;
    }

    // fz_new_derived_device macro internally references a bare 'ctx' variable
    fz_context* ctx = m_ctx;
    fz_device* dev = nullptr;
    fz_var(dev);
    fz_try(ctx) {
        ImagePrewarmer* prewarmer = fz_new_derived_device(ctx, ImagePrewarmer);
        prewarmer->super.fill_image      = prewarm_fill_image;
        prewarmer->super.fill_image_mask = prewarm_fill_image_mask;
        dev = &prewarmer->super;
        prewarmer->images = 0;
        prewarmer->sourcePixels = 0;
        // The page's device origin (as for tiles; only the fractional part
        // matters to grid fitting, and tile offsets are whole pixels).
        fz_matrix ctm = fz_scale(scale, scale);
        ctm.e -= originX;
        ctm.f -= originY;
        fz_run_display_list(ctx, list, dev, ctm, fz_infinite_rect, rc ? &rc->cookie : nullptr);
        fz_close_device(ctx, dev);
        m_trace.images = prewarmer->images;
        m_trace.imageMp = prewarmer->sourcePixels / 1.0e6;
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
    }
    fz_catch(ctx) {
        qWarning() << "MuPdfProvider: prewarm failed for page" << pageIndex
                   << "-" << fz_caught_message(ctx);
        return;
    }
    if (!(rc && rc->cookie.abort)) {
        m_prewarmedPage = pageIndex;
        m_prewarmedScale = scale;
    }
}

fz_display_list* MuPdfProvider::displayListLocked(int pageIndex, QRectF* boundsPt,
                                                  RenderCookie* rc) const
{
    // Cache hit: move to the front and hand out a new reference.
    for (int i = 0; i < m_displayLists.size(); ++i) {
        if (m_displayLists[i].pageIndex == pageIndex) {
            CachedDisplayList entry = m_displayLists.takeAt(i);
            m_displayLists.prepend(entry);
            *boundsPt = entry.boundsPt;
            m_trace.listHit = true;
            return fz_keep_display_list(m_ctx, entry.list);
        }
    }
    m_trace.listHit = false;
    QElapsedTimer stepTimer;
    stepTimer.start();

    fz_page* page = nullptr;
    fz_display_list* list = nullptr;
    fz_device* dev = nullptr;
    fz_rect bounds = fz_empty_rect;
    fz_var(page);
    fz_var(list);
    fz_var(dev);

    fz_try(m_ctx) {
        page = fz_load_page(m_ctx, m_doc, pageIndex);
        bounds = fz_bound_page(m_ctx, page);
        m_trace.loadMs = stepTimer.nsecsElapsed() / 1.0e6;
        list = fz_new_display_list(m_ctx, bounds);
        dev = fz_new_list_device(m_ctx, list);
        // The cookie lets a cancelled tile stop while the page is still being
        // interpreted, which is the expensive part for complex pages.
        fz_run_page(m_ctx, page, dev, fz_identity, rc ? &rc->cookie : nullptr);
        fz_close_device(m_ctx, dev);
        m_trace.interpretMs = stepTimer.nsecsElapsed() / 1.0e6 - m_trace.loadMs;
    }
    fz_always(m_ctx) {
        fz_drop_device(m_ctx, dev);
        fz_drop_page(m_ctx, page);
    }
    fz_catch(m_ctx) {
        fz_drop_display_list(m_ctx, list);
        qWarning() << "MuPdfProvider: display list failed for page" << pageIndex
                   << "-" << fz_caught_message(m_ctx);
        return nullptr;
    }

    if (rc && rc->cookie.abort) {
        fz_drop_display_list(m_ctx, list);
        return nullptr;
    }

    *boundsPt = QRectF(bounds.x0, bounds.y0, bounds.x1 - bounds.x0, bounds.y1 - bounds.y0);

    // A list from an incomplete interpretation (progressive loading) is still
    // usable once, but must not be replayed for later tiles.
    if (rc && rc->cookie.incomplete) {
        return list;
    }

    CachedDisplayList entry;
    entry.pageIndex = pageIndex;
    entry.list = list;
    entry.boundsPt = *boundsPt;
    m_displayLists.prepend(entry);
    while (m_displayLists.size() > kDisplayListCacheSize) {
        fz_drop_display_list(m_ctx, m_displayLists.takeLast().list);
    }
    return fz_keep_display_list(m_ctx, list);
}

void MuPdfProvider::warmUp() const
{
    QMutexLocker locker(&m_mutex);
    if (!isValid() || m_pageTreeLoaded) {
        return;
    }
    m_pageTreeLoaded = true;
    // R2 Task 4.9: the first page lookup on a fresh fz_document builds MuPDF's
    // page-tree map, walking every page object: 90 ms for the 3651-page EN-TXT
    // on a Celeron N4000 (23 ms for 735 pages), paid by the first tile. Any
    // lookup builds the whole map, so look up page 0 here, off the critical
    // path. (pdf_load_page_tree() is a no-op since MuPDF 1.2x: the map is
    // built "just in time", i.e. on that first lookup.)
    if (pdf_document* pdf = pdf_specifics(m_ctx, m_doc)) {
        fz_try(m_ctx) {
            pdf_lookup_page_obj(m_ctx, pdf, 0);
        }
        fz_catch(m_ctx) {
            qWarning() << "MuPdfProvider: page tree warm-up failed -" << fz_caught_message(m_ctx);
        }
    }
}

QSize MuPdfProvider::pageSizeAtScale(int pageIndex, qreal scale) const
{
    QMutexLocker locker(&m_mutex);
    if (!isValid() || pageIndex < 0 || pageIndex >= m_pageCount || scale <= 0.0) {
        return QSize();
    }

    fz_rect bounds = fz_empty_rect;
    bool found = false;
    for (const CachedDisplayList& entry : m_displayLists) {
        if (entry.pageIndex == pageIndex) {
            bounds = fz_make_rect(entry.boundsPt.left(), entry.boundsPt.top(),
                                  entry.boundsPt.right(), entry.boundsPt.bottom());
            found = true;
            break;
        }
    }
    if (!found) {
        PageBox box;
        if (!pageBoundsLocked(pageIndex, &box)) {
            return QSize();
        }
        bounds = fz_make_rect(box.x0, box.y0, box.x1, box.y1);
    }

    // Exactly the rounding renderTile() and renderPageToImage() use.
    const float s = static_cast<float>(scale);
    const fz_irect box = fz_round_rect(fz_transform_rect(bounds, fz_scale(s, s)));
    return QSize(box.x1 - box.x0, box.y1 - box.y0);
}

QImage MuPdfProvider::renderTile(const PdfTileRequest& req, PdfRenderCancel* cancel) const
{
    // Each tile worker owns its own provider, so this lock is uncontended in
    // the tiled path; it still protects the GUI thread's provider instance.
    QMutexLocker locker(&m_mutex);

    if (!isValid() || req.pageIndex < 0 || req.pageIndex >= m_pageCount
        || req.scale <= 0.0 || req.deviceRect.isEmpty()) {
        return QImage();
    }

    RenderCookie rc;
    if (cancel && !cancel->attach(&rc.cookie.abort)) {
        return QImage();  // Cancelled before it started.
    }
    struct DetachOnExit {
        PdfRenderCancel* token;
        ~DetachOnExit() { if (token) token->detach(); }
    } detachOnExit{cancel};

    m_trace = TileTrace();
    QElapsedTimer stepTimer;
    stepTimer.start();

    QRectF boundsPt;
    fz_display_list* list = displayListLocked(req.pageIndex, &boundsPt, &rc);
    if (!list) {
        return QImage();
    }
    const double listMs = stepTimer.nsecsElapsed() / 1.0e6;

    const float s = static_cast<float>(req.scale);
    const fz_rect bounds = fz_make_rect(boundsPt.left(), boundsPt.top(),
                                        boundsPt.right(), boundsPt.bottom());
    const fz_irect pageBox = fz_round_rect(fz_transform_rect(bounds, fz_scale(s, s)));
    const QRect pageDevice(0, 0, pageBox.x1 - pageBox.x0, pageBox.y1 - pageBox.y0);
    const QRect rect = req.deviceRect.intersected(pageDevice);
    if (rect.isEmpty() || !rasterWithinBudget(rect.width(), rect.height())) {
        fz_drop_display_list(m_ctx, list);
        return QImage();
    }

    const double prewarmStart = stepTimer.nsecsElapsed() / 1.0e6;
    prewarmImagesLocked(list, req.pageIndex, s, static_cast<float>(pageBox.x0),
                        static_cast<float>(pageBox.y0), &rc);
    const double prewarmMs = stepTimer.nsecsElapsed() / 1.0e6 - prewarmStart;
    if (rc.cookie.abort) {
        fz_drop_display_list(m_ctx, list);
        return QImage();
    }

    // Render straight into the QImage's memory: MuPDF's BGRA with alpha is
    // 0xAARRGGBB on little-endian, i.e. Qt's 32-bit layout. The pixmap is
    // cleared to opaque white and everything is composited over it, so every
    // pixel keeps alpha 255 -- exactly what Format_RGB32 (0xffRRGGBB)
    // requires. Tiles are opaque, so QPainter blits them as plain copies
    // instead of blending (Q1.5 = A).
    QImage image(rect.size(), QImage::Format_RGB32);
    if (image.isNull() || image.bytesPerLine() != rect.width() * 4) {
        fz_drop_display_list(m_ctx, list);
        qWarning() << "MuPdfProvider: Failed to allocate tile" << rect.size();
        return QImage();
    }

    fz_pixmap* pix = nullptr;
    fz_device* dev = nullptr;
    fz_var(pix);
    fz_var(dev);

    fz_try(m_ctx) {
        // Tile pixel (0,0) is page device pixel (rect.x, rect.y). The page
        // device origin is pageBox's corner, exactly as in renderPageToImage(),
        // so tiles and whole-page renders sample the same pixel grid.
        const fz_irect tileBox = fz_make_irect(0, 0, rect.width(), rect.height());
        pix = fz_new_pixmap_with_bbox_and_data(m_ctx, fz_device_bgr(m_ctx), tileBox,
                                               nullptr, 1, image.bits());
        fz_clear_pixmap_with_value(m_ctx, pix, 255);

        fz_matrix ctm = fz_scale(s, s);
        ctm.e -= static_cast<float>(pageBox.x0 + rect.x());
        ctm.f -= static_cast<float>(pageBox.y0 + rect.y());

        dev = fz_new_draw_device(m_ctx, fz_identity, pix);
        // The scissor (device space) lets the list skip every node outside
        // this tile -- the reason a 20-tile page costs far less than 20 pages.
        fz_run_display_list(m_ctx, list, dev, ctm, fz_rect_from_irect(tileBox), &rc.cookie);
        fz_close_device(m_ctx, dev);
    }
    fz_always(m_ctx) {
        fz_drop_device(m_ctx, dev);
        fz_drop_pixmap(m_ctx, pix);  // Does not free image.bits().
        fz_drop_display_list(m_ctx, list);
    }
    fz_catch(m_ctx) {
        qWarning() << "MuPdfProvider: Tile render failed for page" << req.pageIndex
                   << "rect" << rect << "scale" << req.scale << "-" << fz_caught_message(m_ctx);
        return QImage();
    }

    if (rc.cookie.abort) {
        return QImage();  // Cancelled mid-render: the image is incomplete.
    }
    if (tileTraceOn()) {
        const double totalMs = stepTimer.nsecsElapsed() / 1.0e6;
        fprintf(stderr,
                "  mupdf p%d %dx%d: list %s %.1f ms (load %.1f, interpret %.1f) | "
                "prewarm %.1f ms (%d img, %.1f MP) | raster %.1f ms | total %.1f ms\n",
                req.pageIndex, rect.width(), rect.height(), m_trace.listHit ? "hit" : "built",
                listMs, m_trace.loadMs, m_trace.interpretMs, prewarmMs, m_trace.images,
                m_trace.imageMp, totalMs - prewarmStart - prewarmMs, totalMs);
    }
    return image;
}

// ============================================================================
// Image Region Detection (for dark-mode inversion masking)
// ============================================================================

// Minimal fz_device that records bounding boxes of raster images.
// All other callbacks (text, paths, shading) are left as defaults (no-ops).

// Collects the device-space rect of every image as raw floats. imageRegions()
// converts them to pixel QRects; imageRegionsPt() keeps them in points.
struct ImageCollector {
    fz_device super;            // must be first member
    QVector<fz_rect>* rects;
};

static void img_collect_fill_image(fz_context*, fz_device* dev_,
    fz_image*, fz_matrix ctm, float, fz_color_params)
{
    auto* dev = reinterpret_cast<ImageCollector*>(dev_);
    dev->rects->append(fz_transform_rect(fz_unit_rect, ctm));
}

static void img_collect_fill_image_mask(fz_context*, fz_device* dev_,
    fz_image*, fz_matrix ctm, fz_colorspace*, const float*, float, fz_color_params)
{
    auto* dev = reinterpret_cast<ImageCollector*>(dev_);
    dev->rects->append(fz_transform_rect(fz_unit_rect, ctm));
}

QVector<QRectF> MuPdfProvider::imageRegionsPt(int pageIndex) const
{
    QMutexLocker locker(&m_mutex);
    QVector<QRectF> result;
    if (!isValid() || pageIndex < 0 || pageIndex >= m_pageCount) {
        return result;
    }

    QRectF boundsPt;
    fz_display_list* list = displayListLocked(pageIndex, &boundsPt, nullptr);
    if (!list) {
        return result;
    }

    // fz_new_derived_device macro internally references a bare 'ctx' variable
    fz_context* ctx = m_ctx;
    QVector<fz_rect> rects;
    fz_device* dev = nullptr;
    fz_var(dev);

    fz_try(ctx) {
        ImageCollector* collector = fz_new_derived_device(ctx, ImageCollector);
        collector->super.fill_image      = img_collect_fill_image;
        collector->super.fill_image_mask = img_collect_fill_image_mask;
        collector->rects = &rects;
        dev = &collector->super;
        fz_run_display_list(ctx, list, dev, fz_identity, fz_infinite_rect, nullptr);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_display_list(ctx, list);
    }
    fz_catch(ctx) {
        qWarning() << "MuPdfProvider: imageRegionsPt failed for page" << pageIndex
                   << "-" << fz_caught_message(ctx);
        return {};
    }

    // Page space -> relative to the page's top-left corner (bounds are usually
    // at 0,0, but not for every PDF).
    result.reserve(rects.size());
    for (const fz_rect& r : rects) {
        result.append(QRectF(r.x0 - boundsPt.left(), r.y0 - boundsPt.top(),
                             r.x1 - r.x0, r.y1 - r.y0));
    }
    return result;
}

QVector<QRect> MuPdfProvider::imageRegions(int pageIndex, qreal dpi) const
{
    QMutexLocker locker(&m_mutex);
    QVector<QRect> result;

    if (!isValid() || pageIndex < 0 || pageIndex >= m_pageCount)
        return result;

    float scale = dpi / 72.0f;
    fz_matrix ctm = fz_scale(scale, scale);
    fz_page* page = nullptr;

    // fz_new_derived_device macro internally references a bare 'ctx' variable
    fz_context* ctx = m_ctx;

    fz_device* dev = nullptr;
    QVector<fz_rect> rects;

    fz_try(ctx) {
        page = fz_load_page(ctx, m_doc, pageIndex);

        // Create a lightweight device that only records image positions
        ImageCollector* collector =
            fz_new_derived_device(ctx, ImageCollector);
        collector->super.fill_image      = img_collect_fill_image;
        collector->super.fill_image_mask = img_collect_fill_image_mask;
        collector->rects = &rects;

        dev = &collector->super;
        fz_run_page(ctx, page, dev, ctm, nullptr);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx) {
        if (dev) fz_drop_device(ctx, dev);
        if (page) fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        qWarning() << "MuPdfProvider: imageRegions failed for page" << pageIndex
                   << "-" << fz_caught_message(ctx);
        return result;
    }

    // Same pixel rounding as before the collector stored floats.
    result.reserve(rects.size());
    for (const fz_rect& r : rects) {
        result.append(QRect(
            static_cast<int>(r.x0), static_cast<int>(r.y0),
            static_cast<int>(r.x1 - r.x0 + 0.5f),
            static_cast<int>(r.y1 - r.y0 + 0.5f)));
    }
    return result;
}

// ============================================================================
// Text Selection
// ============================================================================

QVector<PdfTextBox> MuPdfProvider::textBoxes(int pageIndex) const
{
    QMutexLocker locker(&m_mutex);
    
    if (!isValid() || pageIndex < 0 || pageIndex >= m_pageCount) {
        return {};
    }
    
    QVector<PdfTextBox> boxes;
    fz_page* page = nullptr;
    fz_stext_page* textPage = nullptr;
    
    fz_try(m_ctx) {
        page = fz_load_page(m_ctx, m_doc, pageIndex);
        
        // Extract text with positions
        fz_stext_options opts = {0};
        textPage = fz_new_stext_page_from_page(m_ctx, page, &opts);
        
        // Iterate through text blocks.
        //
        // Emission invariant (consumers rely on this):
        //   One PdfTextBox == one whitespace-delimited Latin token
        //                  OR one CJK glyph.
        //   box.charBoundingBoxes.size() == box.text.length() in both cases.
        //
        // Why per-CJK-char boxes: CJK scripts have no spaces, so the old
        // "flush on whitespace" loop emitted one giant box per visual line,
        // which collapsed text selection (DocumentViewport::findCharacterAtPoint,
        // updateSelectedTextAndRects_Pdf) and search highlights
        // (PdfSearchEngine::searchPage match-rect union) down to line granularity.
        // Splitting each CJK glyph into its own box restores character precision
        // without affecting Latin word semantics (double-click word, triple-click
        // line still work). PdfSearchEngine's synthetic-space insertion is
        // CJK-aware so multi-char CJK searches still match across the split.
        for (fz_stext_block* block = textPage->first_block; block; block = block->next) {
            if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
            
            for (fz_stext_line* line = block->u.t.first_line; line; line = line->next) {
                // In-progress Latin word state. CJK glyphs are emitted
                // inline (one box per glyph) and don't touch these.
                QString word;
                QRectF wordRect;
                QVector<QRectF> wordChars;
                
                auto flushWord = [&]() {
                    if (word.isEmpty()) return;
                    PdfTextBox box;
                    box.text = word;
                    box.boundingBox = wordRect;
                    box.charBoundingBoxes = wordChars;
                    boxes.append(box);
                    word.clear();
                    wordRect = QRectF();
                    wordChars.clear();
                };
                
                for (fz_stext_char* ch = line->first_char; ch; ch = ch->next) {
                    // Get character rectangle
                    fz_rect r = fz_rect_from_quad(ch->quad);
                    QRectF charRect(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
                    
                    QChar qch(ch->c);
                    if (qch.isSpace()) {
                        flushWord();
                    } else if (isCjkLikeChar(qch)) {
                        // Flush any pending Latin word first so the per-glyph
                        // CJK box appears in reading order.
                        flushWord();
                        PdfTextBox cjkBox;
                        cjkBox.text = QString(qch);
                        cjkBox.boundingBox = charRect;
                        cjkBox.charBoundingBoxes = { charRect };
                        boxes.append(cjkBox);
                    } else {
                        word += qch;
                        wordChars.append(charRect);
                        if (wordRect.isNull()) {
                            wordRect = charRect;
                        } else {
                            wordRect = wordRect.united(charRect);
                        }
                    }
                }
                
                // Save trailing Latin word in line (CJK already emitted inline)
                flushWord();
            }
        }
    }
    fz_always(m_ctx) {
        if (textPage) fz_drop_stext_page(m_ctx, textPage);
        if (page) fz_drop_page(m_ctx, page);
    }
    fz_catch(m_ctx) {
        qWarning() << "MuPdfProvider: Text extraction failed for page" << pageIndex;
        return {};
    }
    
    return boxes;
}

// ============================================================================
// Links
// ============================================================================

QVector<PdfLink> MuPdfProvider::links(int pageIndex) const
{
    QMutexLocker locker(&m_mutex);
    
    if (!isValid() || pageIndex < 0 || pageIndex >= m_pageCount) {
        return {};
    }
    
    QVector<PdfLink> result;
    fz_page* page = nullptr;
    fz_link* links = nullptr;
    
    fz_try(m_ctx) {
        page = fz_load_page(m_ctx, m_doc, pageIndex);
        links = fz_load_links(m_ctx, page);
        
        // Get page bounds for normalization
        fz_rect pageBounds = fz_bound_page(m_ctx, page);
        qreal pageWidth = pageBounds.x1 - pageBounds.x0;
        qreal pageHeight = pageBounds.y1 - pageBounds.y0;
        
        for (fz_link* link = links; link; link = link->next) {
            PdfLink pdfLink;
            
            // Normalize link area to 0-1 range
            pdfLink.area = QRectF(
                (link->rect.x0 - pageBounds.x0) / pageWidth,
                (link->rect.y0 - pageBounds.y0) / pageHeight,
                (link->rect.x1 - link->rect.x0) / pageWidth,
                (link->rect.y1 - link->rect.y0) / pageHeight
            );
            
            // Parse URI
            if (link->uri) {
                QString uri = QString::fromUtf8(link->uri);
                
                if (uri.startsWith("http://") || uri.startsWith("https://") ||
                    uri.startsWith("mailto:") || uri.startsWith("file://")) {
                    // External link
                    pdfLink.type = PdfLinkType::Uri;
                    pdfLink.uri = uri;
                } else if (uri.startsWith("#")) {
                    // Internal link - MuPDF uses "#<page_number>" format (1-based)
                    // or "#<named_destination>"
                    QString fragment = uri.mid(1);
                    bool ok = false;
                    int pageNum = fragment.toInt(&ok);
                    if (ok && pageNum > 0) {
                        // Direct page number link (1-based, convert to 0-based)
                        pdfLink.type = PdfLinkType::Goto;
                        pdfLink.targetPage = pageNum - 1;
                    } else {
                        // Named destination - try to resolve
                        float xp, yp;
                        fz_location loc = fz_resolve_link(m_ctx, m_doc, link->uri, &xp, &yp);
                        if (loc.page >= 0) {
                            pdfLink.type = PdfLinkType::Goto;
                            pdfLink.targetPage = loc.page;
                        }
                    }
                } else {
                    // Other format - try to resolve as destination name
                    float xp, yp;
                    fz_location loc = fz_resolve_link(m_ctx, m_doc, link->uri, &xp, &yp);
                    if (loc.page >= 0) {
                        pdfLink.type = PdfLinkType::Goto;
                        pdfLink.targetPage = loc.page;
                    }
                }
            }
            
            if (pdfLink.type != PdfLinkType::None) {
                result.append(pdfLink);
            }
        }
    }
    fz_always(m_ctx) {
        if (links) fz_drop_link(m_ctx, links);
        if (page) fz_drop_page(m_ctx, page);
    }
    fz_catch(m_ctx) {
        qWarning() << "MuPdfProvider: Link extraction failed for page" << pageIndex;
        return {};
    }
    
    return result;
}

