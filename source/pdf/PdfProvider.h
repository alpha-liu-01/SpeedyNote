#pragma once

// ============================================================================
// PdfProvider - Abstract interface for PDF operations
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.2.2)
//
// This abstraction layer enables:
// - Swapping PDF backends (currently MuPDF on all platforms)
// - Future extensibility for other backends if needed
// - Easier testing with mock providers
//
// As of v1.2.2, SpeedyNote uses MuPDF exclusively on all platforms for
// consistent rendering and to eliminate symbol conflicts.
//
// Design: Uses simple data structs instead of passing backend-specific types.
// This ensures any implementation can provide the same interface.
//
// Scope: reading only. Writing PDFs (export: MuPdfExporter; bundled mini-PDFs:
// PdfMaterializer) uses MuPDF directly and is not behind this interface.
//
// Implementing another backend -- the contracts callers rely on (details on
// each method below):
//  1. Coordinates: PDF points (1/72 in), origin at the page's top-left corner,
//     Y down, with the page's rotation and crop box applied (the page as a
//     viewer shows it). pageSize() is that page's size.
//  2. Pixel geometry: renderPageToImage(), renderTile() and pageSizeAtScale()
//     must round a page to device pixels identically, or tile grids and
//     whole-page renders misalign.
//  3. Tiles (renderTile): opaque Format_RGB32, page content over white;
//     seamless when stitched. Honour PdfRenderCancel if the engine can stop
//     a render midway.
//  4. Text (textBoxes): one box per whitespace-delimited Latin token or per
//     CJK character, with one character rect per QChar. Text selection and
//     search depend on this granularity (see PdfTextBox).
//  5. Threads: every method may be called from any thread, so an instance
//     serialises its own engine access. Parallel rendering does not share
//     instances: each background thread opens its own provider per file
//     (ThreadPdfProviders), so instances need no shared state -- but they do
//     keep the file open, which ThreadPdfProviders::closePdfFiles() releases.
//  6. Optional, but slow or degraded without: a per-page cache so the ~20
//     tiles of a page do not each re-read it (MuPDF: display lists), warmUp(),
//     and imageRegionsPt() (without it, dark mode inverts photos too).
// ============================================================================

#include <QString>
#include <QSizeF>
#include <QRect>
#include <QRectF>
#include <QPointF>
#include <QImage>
#include <QPixmap>
#include <QVector>
#include <QMutex>
#include <QMutexLocker>
#include <cmath>
#include <memory>

/**
 * @brief Simple data struct for a text box in a PDF page.
 * 
 * Represents a single word/text fragment with its bounding box.
 * Used for text selection features.
 */
/**
 * @brief One unit of selectable/searchable text on a PDF page.
 *
 * Granularity contract (text selection and search rely on it):
 * - One box per whitespace-delimited Latin token (a word), OR one box per
 *   CJK character (isCjkLikeChar() in ocr/OcrTextBlock.h). CJK scripts have no
 *   spaces; a box per line would collapse selection and search highlights to
 *   line precision.
 * - Boxes come in reading order; whitespace is not emitted. Search joins
 *   adjacent boxes with a synthetic space except between CJK characters.
 * - charBoundingBoxes has one rect per QChar of text
 *   (charBoundingBoxes.size() == text.length()). Consumers fall back to
 *   boundingBox when it is missing, at word precision.
 *
 * Coordinates: points relative to the page's top-left corner, Y down (the
 * same frame as imageRegionsPt() and pageSize(); a backend whose page space
 * has another origin subtracts it).
 */
struct PdfTextBox {
    QString text;           ///< The text content (a word, or one CJK character)
    QRectF boundingBox;     ///< Union of the character rects, in points
    QVector<QRectF> charBoundingBoxes;  ///< One rect per QChar of text (see above)
};

/**
 * @brief Types of PDF links.
 */
enum class PdfLinkType {
    None,           ///< Unknown or unsupported link type
    Goto,           ///< Internal link to another page
    Uri,            ///< External URL
    Execute,        ///< Execute action (usually ignored)
    Browse          ///< Browse action
};

/// PDF points (72 per inch) and page units (96 per inch).
namespace PdfUnits {
constexpr qreal kPdfToPage = 96.0 / 72.0;
constexpr qreal kPageToPdf = 72.0 / 96.0;
}  // namespace PdfUnits

/**
 * @brief Simple data struct for a link in a PDF page.
 */
struct PdfLink {
    PdfLinkType type = PdfLinkType::None;
    /// Hotspot as fractions of the page's width/height (0..1), measured from
    /// the page's top-left corner, Y down.
    QRectF area;
    int targetPage = -1;    ///< Target page number for Goto links (0-based)
    QString uri;            ///< URI for external links
};

/**
 * @brief Simple data struct for an outline (TOC) item.
 * 
 * Used by OutlinePanel to display PDF table of contents and enable
 * navigation to specific locations within the document.
 */
struct PdfOutlineItem {
    QString title;                          ///< Display title
    int targetPage = -1;                    ///< Target page (0-based), -1 if none
    
    /**
     * @brief Target position within the page (normalized 0.0-1.0).
     * 
     * PDF coordinates: (0,0) is bottom-left, (1,1) is top-right.
     * Value of -1 means "not specified" for that axis.
     * If both x and y are -1, scroll to top of page.
     */
    QPointF targetPosition = QPointF(-1, -1);
    
    /**
     * @brief Suggested zoom level for this destination.
     * 
     * Value of -1 means "keep current zoom".
     * Typical values: 1.0 = 100%, 2.0 = 200%, etc.
     */
    qreal targetZoom = -1;
    
    bool isOpen = false;                    ///< Whether item is expanded by default
    QVector<PdfOutlineItem> children;       ///< Child items

    /**
     * @brief Owning PDF source id (OUT1 multi-source outline).
     *
     * Empty for a raw provider outline; populated only by
     * Document::aggregatedOutline() so navigation/availability can resolve the
     * entry against the correct source. Empty also denotes the primary source.
     * When set, @ref targetPage is stored in the source's ORIGINAL page space.
     */
    QString sourceId;
};

/**
 * @brief Thread-safe cancellation token for one asynchronous render (R2 tiles).
 *
 * The scheduler calls cancel() from any thread. A backend that can stop work
 * already in progress attach()es its own abort flag for the duration of the
 * render, so cancel() also raises that flag. For MuPDF this is
 * fz_cookie::abort, which MuPDF documents as "set from another thread to abort
 * the operation" and polls while interpreting the page. The backend's own code
 * asks isCancelled() rather than reading that flag: cancel() writes it from
 * another thread, under this token's mutex.
 */
class PdfRenderCancel {
public:
    void cancel()
    {
        QMutexLocker locker(&m_mutex);
        m_cancelled = true;
        if (m_backendAbort) {
            *m_backendAbort = 1;
        }
    }

    bool isCancelled() const
    {
        QMutexLocker locker(&m_mutex);
        return m_cancelled;
    }

    /// Backend use: link @p backendAbort to this token until detach().
    /// Returns false (and links nothing) if the token is already cancelled.
    bool attach(int* backendAbort)
    {
        QMutexLocker locker(&m_mutex);
        if (m_cancelled) {
            return false;
        }
        m_backendAbort = backendAbort;
        return true;
    }

    void detach()
    {
        QMutexLocker locker(&m_mutex);
        m_backendAbort = nullptr;
    }

private:
    mutable QMutex m_mutex;
    bool m_cancelled = false;
    int* m_backendAbort = nullptr;
};

/**
 * @brief One tile of a page, in device pixels (R2 tiled rendering).
 *
 * The page is rasterised at @c scale device pixels per PDF point; its device
 * extent is pageSizeAtScale(pageIndex, scale), with (0,0) at the page's
 * top-left corner. @c deviceRect selects a rectangle of that extent.
 */
struct PdfTileRequest {
    int pageIndex = -1;
    qreal scale = 1.0;          ///< Device pixels per PDF point (= dpi / 72).
    QRect deviceRect;           ///< Tile rect in page device pixels at @c scale.
};

/**
 * @brief Abstract interface for reading PDF documents.
 *
 * Currently implemented by MuPdfProvider (MuPDF, all platforms). See the
 * contracts at the top of this file before adding another backend; obtain
 * instances through create().
 */
class PdfProvider {
public:
    virtual ~PdfProvider() = default;
    
    // ===== Document Info =====
    
    /**
     * @brief Check if the PDF was loaded successfully.
     * @return True if a valid PDF is loaded.
     */
    virtual bool isValid() const = 0;
    
    /**
     * @brief Check if the PDF is password-protected and locked.
     * @return True if the PDF requires a password.
     */
    virtual bool isLocked() const = 0;
    
    /**
     * @brief Get the total number of pages.
     * @return Page count, or 0 if invalid.
     */
    virtual int pageCount() const = 0;
    
    /**
     * @brief Get the PDF title from metadata.
     * @return Title string, or empty if not available.
     */
    virtual QString title() const = 0;
    
    /**
     * @brief Get the PDF author from metadata.
     * @return Author string, or empty if not available.
     */
    virtual QString author() const = 0;
    
    /**
     * @brief Get the PDF subject from metadata.
     * @return Subject string, or empty if not available.
     */
    virtual QString subject() const = 0;
    
    /**
     * @brief Get the file path this provider was loaded from.
     * @return The PDF file path.
     */
    virtual QString filePath() const = 0;
    
    // ===== Outline (Table of Contents) =====
    
    /**
     * @brief Get the PDF outline (table of contents).
     * @return List of top-level outline items (may be empty).
     */
    virtual QVector<PdfOutlineItem> outline() const = 0;
    
    /**
     * @brief Check if the PDF has an outline.
     * @return True if outline is available.
     */
    virtual bool hasOutline() const = 0;
    
    // ===== Page Info =====
    
    /**
     * @brief Get the size of a page in points (1/72 inch).
     * @param pageIndex 0-based page index.
     * @return Page size in points, or empty QSizeF if invalid.
     *
     * The page as displayed: crop box, rotation and UserUnit applied. Called
     * for every page when a notebook opens, so it should not need to load or
     * interpret the page (MuPdfProvider reads the page dictionary only).
     */
    virtual QSizeF pageSize(int pageIndex) const = 0;
    
    // ===== Rendering =====
    
    /**
     * @brief Render a page to a QImage.
     * @param pageIndex 0-based page index.
     * @param dpi Resolution in dots per inch.
     * @return Rendered image, or null QImage on error.
     * 
     * Used for thumbnails and export. Pixel (0,0) is the page's top-left
     * corner; the size is the page at dpi/72 rounded exactly as
     * pageSizeAtScale(pageIndex, dpi / 72). Blank areas are opaque white.
     * Implementations should apply appropriate antialiasing and text hinting.
     */
    virtual QImage renderPageToImage(int pageIndex, qreal dpi) const = 0;
    
    /**
     * @brief Render a page to a QPixmap.
     * @param pageIndex 0-based page index.
     * @param dpi Resolution in dots per inch.
     * @return Rendered pixmap, or null QPixmap on error.
     * 
     * Default implementation converts from renderPageToImage().
     * Subclasses may override for better performance.
     */
    virtual QPixmap renderPageToPixmap(int pageIndex, qreal dpi) const {
        QImage img = renderPageToImage(pageIndex, dpi);
        return img.isNull() ? QPixmap() : QPixmap::fromImage(img);
    }

    // ===== Image Region Detection (for dark-mode inversion masking) =====

    /**
     * @brief Get bounding rectangles of raster images on a page.
     * @param pageIndex 0-based page index.
     * @param dpi Rendering DPI (rects are returned in pixel coordinates at this DPI).
     * @return List of image bounding rectangles in pixel coordinates.
     *
     * Used by the dark-mode lightness inversion to skip image regions so
     * that photos / screenshots are not colour-mangled.
     * Default implementation returns an empty list (no masking).
     */
    virtual QVector<QRect> imageRegions(int pageIndex, qreal dpi) const {
        Q_UNUSED(pageIndex); Q_UNUSED(dpi);
        return {};
    }

    /**
     * @brief Raster image rectangles of a page in PDF points (R2 dark mode).
     *
     * Same detection as imageRegions(), but resolution-independent: rects are
     * in points relative to the page's top-left corner, so a tile renderer can
     * compute them once per page and scale/clip them to every tile.
     */
    virtual QVector<QRectF> imageRegionsPt(int pageIndex) const {
        Q_UNUSED(pageIndex);
        return {};
    }

    // ===== Tiled Rendering (R2) =====

    /**
     * @brief Prepare for fast access to any page (tile worker warm-up).
     *
     * Called once on a tile worker's own provider, before its first tile.
     * MuPDF builds its page-tree index, so the first tile of a far page in a
     * large PDF does not walk the page tree in a cold context. Not done for
     * every provider: on the GUI thread it would lengthen document opening.
     */
    virtual void warmUp() const {}

    /**
     * @brief Device-pixel extent of a page rasterised at @p scale.
     *
     * Tile grids must be laid out against exactly this size so the last
     * column/row matches what the backend renders: it must equal the size
     * renderPageToImage() produces at scale * 72 DPI, and the page extent
     * renderTile() clips to. The default mirrors MuPDF's fz_round_rect() for
     * a page whose bounds start at (0,0); override it if the engine rounds
     * differently.
     */
    virtual QSize pageSizeAtScale(int pageIndex, qreal scale) const {
        const QSizeF ps = pageSize(pageIndex);
        if (ps.isEmpty() || scale <= 0.0) {
            return QSize();
        }
        return QSize(static_cast<int>(std::ceil(ps.width() * scale - 0.001)),
                     static_cast<int>(std::ceil(ps.height() * scale - 0.001)));
    }

    /**
     * @brief Render one tile of a page (R2 tiled rendering).
     * @param req Page, scale and the tile rect in page device pixels.
     * @param cancel Optional token; a cancelled render returns a null image.
     * @return An opaque Format_RGB32 image (page content over white) of exactly
     *         req.deviceRect ∩ QRect({0,0}, pageSizeAtScale()), or a null
     *         image on error, cancellation, or a rect outside the page.
     *
     * Contract:
     * - Seamless: a page assembled from tiles matches the same page rendered
     *   as a single tile at the same scale, with no offsets and no visible
     *   step at tile edges (anti-aliasing of geometry crossing an edge may
     *   differ slightly; see PdfTileTests). Tile pixel (0,0) is page device
     *   pixel req.deviceRect.topLeft(), on the same grid as renderPageToImage().
     * - Opaque: every pixel's alpha is 0xff (Format_RGB32 requires it); the
     *   viewport blits tiles as plain copies.
     * - Cancellation: check @p cancel before starting; if the engine can stop
     *   midway, attach() its abort flag for the duration (see PdfRenderCancel)
     *   and return a null image when cancelled.
     * - Called on background threads, typically ~20 times per page at one
     *   scale: cache per-page work (MuPdfProvider keeps display lists).
     */
    virtual QImage renderTile(const PdfTileRequest& req,
                              PdfRenderCancel* cancel = nullptr) const = 0;

    // ===== Store Management =====

    /**
     * @brief Shrink the internal resource cache to free memory.
     *
     * MuPDF keeps decoded images and fonts in an internal store.  Call this
     * after rendering to release that memory when the application already
     * caches the result at a higher level (e.g. QPixmap thumbnail cache).
     */
    virtual void trimStore() const {}

    // ===== Text Selection =====
    
    /**
     * @brief Get all text boxes on a page.
     * @param pageIndex 0-based page index.
     * @return List of text boxes with their positions.
     * 
     * Follows the PdfTextBox granularity contract (a box per word or per CJK
     * character, one rect per character, reading order). Coordinates are in
     * points, Y down (see PdfTextBox). Called on worker threads by search.
     */
    virtual QVector<PdfTextBox> textBoxes(int pageIndex) const = 0;
    
    /**
     * @brief Check if text extraction is supported.
     * @return True if textBoxes() returns useful data.
     */
    virtual bool supportsTextExtraction() const = 0;
    
    // ===== Links =====
    
    /**
     * @brief Get all links on a page.
     * @param pageIndex 0-based page index.
     * @return List of links with their hotspot areas.
     * 
     * Areas are fractions of the page size from its top-left corner, Y down
     * (see PdfLink::area). Goto targets are 0-based page indices.
     */
    virtual QVector<PdfLink> links(int pageIndex) const = 0;
    
    /**
     * @brief Check if link extraction is supported.
     * @return True if links() returns useful data.
     */
    virtual bool supportsLinks() const = 0;
    
    // ===== Factory =====
    
    /**
     * @brief Create a PdfProvider for the given file.
     * @param pdfPath Path to the PDF file.
     * @return Provider instance, or nullptr on failure.
     * 
     * This factory method creates the appropriate implementation
     * based on the current platform and available libraries.
     */
    static std::unique_ptr<PdfProvider> create(const QString& pdfPath);
    
    /**
     * @brief Check if PDF support is available on this platform.
     * @return True if a PDF backend is available.
     */
    static bool isAvailable();
};
