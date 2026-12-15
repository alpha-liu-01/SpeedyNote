#pragma once

// ============================================================================
// MuPdfProvider - MuPDF implementation of PdfProvider
// ============================================================================
// Part of SpeedyNote Android port
//
// Wraps the MuPDF library to provide PDF functionality.
// This implementation is used on Android (and optionally other platforms).
//
// MuPDF advantages over Poppler:
// - Smaller binary size (~5MB vs ~15MB)
// - Fewer dependencies (everything bundled)
// - Better mobile performance
// - AGPL license (compatible with SpeedyNote)
// ============================================================================

#include "PdfProvider.h"
#include <QMutex>

// Forward declarations for MuPDF types (avoid exposing mupdf headers)
struct fz_context;
struct fz_document;
struct fz_display_list;

/**
 * @brief PdfProvider implementation using MuPDF.
 * 
 * Wraps the MuPDF library for PDF rendering, text extraction, and navigation.
 * Used on Android where Poppler is not available.
 */
class MuPdfProvider : public PdfProvider {
public:
    /**
     * @brief Construct a provider for the given PDF file.
     * @param pdfPath Path to the PDF file.
     * 
     * Check isValid() after construction to verify the PDF loaded successfully.
     */
    explicit MuPdfProvider(const QString& pdfPath);
    
    /**
     * @brief Destructor - cleans up MuPDF resources.
     */
    ~MuPdfProvider() override;
    
    // Disable copy (MuPDF context is not copyable)
    MuPdfProvider(const MuPdfProvider&) = delete;
    MuPdfProvider& operator=(const MuPdfProvider&) = delete;
    
    // ===== Document Info =====
    bool isValid() const override;
    bool isLocked() const override;
    int pageCount() const override;
    QString title() const override;
    QString author() const override;
    QString subject() const override;
    QString filePath() const override;
    
    // ===== Outline =====
    QVector<PdfOutlineItem> outline() const override;
    bool hasOutline() const override;
    
    // ===== Page Info =====
    QSizeF pageSize(int pageIndex) const override;
    
    // ===== Rendering =====
    QImage renderPageToImage(int pageIndex, qreal dpi) const override;
    QImage renderPageRegionToImage(int pageIndex, qreal dpi,
                                   const QRectF& clipRegionPt) const override;
    QVector<QRect> imageRegions(int pageIndex, qreal dpi) const override;
    QVector<QRectF> imageRegionsPt(int pageIndex) const override;
    void trimStore() const override;

    // ===== Tiled Rendering (R2) =====
    QSize pageSizeAtScale(int pageIndex, qreal scale) const override;
    QImage renderTile(const PdfTileRequest& req,
                      PdfRenderCancel* cancel = nullptr) const override;
    void warmUp() const override;
    
    // ===== Text Selection =====
    QVector<PdfTextBox> textBoxes(int pageIndex) const override;
    bool supportsTextExtraction() const override { return true; }
    
    // ===== Links =====
    QVector<PdfLink> links(int pageIndex) const override;
    bool supportsLinks() const override { return true; }
    
private:
    /**
     * @brief Get metadata string from PDF.
     * @param key Metadata key (e.g., "info:Title", "info:Author")
     * @return Metadata value or empty string.
     */
    QString getMetadata(const char* key) const;
    
    /**
     * @brief Convert MuPDF outline to our format (recursive).
     * @param outline MuPDF outline structure.
     * @return List of converted outline items.
     */
    QVector<PdfOutlineItem> convertOutline(struct fz_outline* outline) const;

    /// Wraps an fz_cookie so this header does not need the MuPDF headers.
    struct RenderCookie;

    /**
     * @brief Get the display list of a page, building and caching it on a miss.
     *
     * Must be called with m_mutex held. Returns a NEW reference (the caller
     * drops it with fz_drop_display_list), or nullptr on failure/abort.
     * @p boundsPt receives the page bounds in MuPDF page space.
     * Lists from an aborted or incomplete interpretation are returned but not
     * cached.
     */
    fz_display_list* displayListLocked(int pageIndex, QRectF* boundsPt,
                                       RenderCookie* cookie) const;

    /// Drop every cached display list. Must be called with m_mutex held.
    void clearDisplayListsLocked() const;

    /**
     * @brief Page bounds in MuPDF page space, exactly as fz_bound_page()
     *        returns them, without loading the page for PDFs.
     * Must be called with m_mutex held. Returns false on failure.
     */
    struct PageBox { float x0 = 0, y0 = 0, x1 = 0, y1 = 0; };  ///< an fz_rect
    bool pageBoundsLocked(int pageIndex, PageBox* bounds) const;

    /**
     * @brief Decode every image of a page in full, at the resolution a render
     *        at @p scale uses, so it sits in the MuPDF store (once per
     *        page+scale). Must be called with m_mutex held.
     *
     * Without this, MuPDF decodes only the sub-area of an image that one tile
     * needs, and its resampling phase depends on that sub-area: neighbouring
     * tiles then disagree by a device pixel at their shared edge (a visible
     * seam in upscaled photos/scans), and every tile re-decodes the image.
     * MuPDF's lookup prefers a cached entire image over decoding a sub-area,
     * so after this every tile samples the same pixmap a whole-page render
     * would.
     */
    void prewarmImagesLocked(fz_display_list* list, int pageIndex, float scale,
                             float originX, float originY, RenderCookie* cookie) const;
    /// Step timings of the last renderTile() (SPEEDYNOTE_TILE_TRACE only).
    struct TileTrace {
        bool listHit = false;
        double loadMs = 0.0;
        double interpretMs = 0.0;
        int images = 0;
        double imageMp = 0.0;
    };
    mutable TileTrace m_trace;
    mutable bool m_pageTreeLoaded = false;  ///< warmUp() done (page-tree index built)
    mutable int m_prewarmedPage = -1;
    mutable float m_prewarmedScale = 0.0f;

    struct CachedDisplayList {
        int pageIndex = -1;
        fz_display_list* list = nullptr;
        QRectF boundsPt;  ///< fz_bound_page() result, MuPDF page space
    };
    /// Most recently used first. Tiles of the same page replay one list
    /// instead of re-interpreting the page content for every tile.
    mutable QVector<CachedDisplayList> m_displayLists;
    static constexpr int kDisplayListCacheSize = 3;

    // MuPDF context and document are mutable because fz_* functions 
    // modify internal state even for "read" operations like rendering.
    // This is required for proper const-correctness with MuPDF's API.
    mutable fz_context* m_ctx = nullptr;  ///< MuPDF context (owns all allocations)
    mutable fz_document* m_doc = nullptr; ///< The loaded PDF document
    QString m_path;                       ///< Path to the PDF file
    int m_pageCount = 0;                  ///< Cached page count
    
    // Mutex for thread-safety on Android (main thread sync + background async renders)
    mutable QMutex m_mutex;
};

