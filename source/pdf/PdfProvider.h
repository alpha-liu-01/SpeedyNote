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
// ============================================================================

#include <QString>
#include <QSizeF>
#include <QRect>
#include <QRectF>
#include <QPointF>
#include <QImage>
#include <QPixmap>
#include <QPainter>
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
struct PdfTextBox {
    QString text;           ///< The text content
    QRectF boundingBox;     ///< Bounding rectangle in PDF coordinates (points)
    
    /**
     * @brief Get all character bounding boxes (if available).
     * @return List of rectangles for each character.
     * 
     * May be empty if backend doesn't support character-level boxes.
     */
    QVector<QRectF> charBoundingBoxes;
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

/**
 * @brief Simple data struct for a link in a PDF page.
 */
struct PdfLink {
    PdfLinkType type = PdfLinkType::None;
    QRectF area;            ///< Link hotspot area in PDF coordinates (normalized 0-1)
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
 * @brief Abstract interface for PDF document operations.
 * 
 * Currently implemented by MuPdfProvider which uses MuPDF
 * for all PDF operations across all platforms.
 */
/**
 * @brief Thread-safe cancellation token for one asynchronous render (R2 tiles).
 *
 * The scheduler calls cancel() from any thread. A backend that can stop work
 * already in progress attach()es its own abort flag for the duration of the
 * render, so cancel() also raises that flag. For MuPDF this is
 * fz_cookie::abort, which MuPDF documents as "set from another thread to abort
 * the operation" and polls while interpreting the page.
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
     */
    virtual QSizeF pageSize(int pageIndex) const = 0;
    
    // ===== Rendering =====
    
    /**
     * @brief Render a page to a QImage.
     * @param pageIndex 0-based page index.
     * @param dpi Resolution in dots per inch.
     * @return Rendered image, or null QImage on error.
     * 
     * This is the primary rendering method. Implementations should
     * apply appropriate antialiasing and text hinting.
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

    /**
     * @brief Render a REGION of a page to a QImage (high-DPI tiled rendering).
     *
     * Rationale: rasterising a whole page at the DPI the screen needs explodes
     * for large pages -- a 1024x1366 pt page is ~24 MP (~97 MB) at 300 DPI
     * already, and more than 64 MP is rejected outright. Capping the whole-page
     * DPI is what makes zoomed-in PDFs look soft: beyond the cap the screen is
     * showing a stretched bitmap.
     *
     * Instead, callers rasterise only the region the user can see, at the DPI
     * the screen actually needs. Peak memory then tracks the window size rather
     * than the page size, so zoom quality no longer has to be capped.
     *
     * @param pageIndex 0-based page index.
     * @param dpi Resolution in dots per inch.
     * @param clipRegionPt Region to render, in PDF points measured from the
     *        page's TOP-LEFT corner with Y increasing downwards -- the same
     *        origin and orientation as the image returned by
     *        renderPageToImage(), whose pixel (0,0) is that corner. (A backend
     *        adds the page's own bounds offset internally; it is usually 0,0.)
     * @return An image covering exactly @p clipRegionPt at @p dpi, i.e.
     *         clipRegionPt.size() * dpi / 72 pixels (rounded), or a null QImage
     *         on error. Callers are expected to pass a pixel-aligned region (see
     *         PdfTileGeometry) so the result lands 1:1 on screen.
     *
     * The default implementation renders the whole page and crops: correct, but
     * as expensive as the non-tiled path and therefore of no benefit. Backends
     * should override it with a true clipped render.
     */
    virtual QImage renderPageRegionToImage(int pageIndex, qreal dpi,
                                           const QRectF& clipRegionPt) const {
        if (clipRegionPt.width() <= 0 || clipRegionPt.height() <= 0) {
            return QImage();
        }
        const QImage full = renderPageToImage(pageIndex, dpi);
        if (full.isNull()) {
            return QImage();
        }
        const QSizeF ps = pageSize(pageIndex);
        if (ps.width() <= 0 || ps.height() <= 0) {
            return QImage();
        }
        // The full-page image maps the page's bounds onto its pixels, so a
        // point of the page maps to (image size / page size) pixels.
        const qreal pxPerPtX = full.width() / ps.width();
        const qreal pxPerPtY = full.height() / ps.height();
        const QRect crop = QRectF(clipRegionPt.x() * pxPerPtX,
                                  clipRegionPt.y() * pxPerPtY,
                                  clipRegionPt.width() * pxPerPtX,
                                  clipRegionPt.height() * pxPerPtY)
                               .toAlignedRect()
                               .intersected(full.rect());
        if (crop.isEmpty()) {
            return QImage();
        }
        return full.copy(crop);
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
     * column/row matches what the backend renders. The default mirrors
     * MuPDF's fz_round_rect() for a page whose bounds start at (0,0).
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
     * Contract: a page assembled from tiles is pixel-identical to the same
     * page rendered as a single tile at the same scale (no seams, no offsets).
     *
     * The default implementation goes through renderPageRegionToImage().
     * Backends should override it with a cached, scissored render.
     */
    virtual QImage renderTile(const PdfTileRequest& req,
                              PdfRenderCancel* cancel = nullptr) const {
        if ((cancel && cancel->isCancelled()) || req.scale <= 0.0) {
            return QImage();
        }
        const QSize pageDevice = pageSizeAtScale(req.pageIndex, req.scale);
        const QRect rect = req.deviceRect.intersected(QRect(QPoint(0, 0), pageDevice));
        if (rect.isEmpty()) {
            return QImage();
        }
        const QRectF clipPt(rect.x() / req.scale, rect.y() / req.scale,
                            rect.width() / req.scale, rect.height() / req.scale);
        QImage region = renderPageRegionToImage(req.pageIndex, req.scale * 72.0, clipPt);
        if (region.isNull()) {
            return QImage();
        }
        if (region.size() != rect.size()) {
            region = region.copy(QRect(QPoint(0, 0), rect.size()));
        }
        if (!region.hasAlphaChannel()) {
            return region.convertToFormat(QImage::Format_RGB32);
        }
        // Flatten onto white: converting straight to RGB32 would turn
        // transparent pixels black.
        QImage opaque(rect.size(), QImage::Format_RGB32);
        opaque.fill(Qt::white);
        QPainter painter(&opaque);
        painter.drawImage(0, 0, region);
        painter.end();
        return opaque;
    }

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
     * Text boxes are typically individual words or text fragments.
     * Coordinates are in PDF points (72 dpi).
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
     * Link areas are in normalized coordinates (0.0 to 1.0).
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
