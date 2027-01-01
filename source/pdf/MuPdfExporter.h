#pragma once

// ============================================================================
// MuPdfExporter - PDF Export Engine using MuPDF
// ============================================================================
// Part of SpeedyNote PDF Export feature
//
// Uses MuPDF library to create PDF files from SpeedyNote documents.
// Key features:
// - Page grafting: Copy unmodified PDF pages efficiently (no re-rendering)
// - Vector strokes: Convert SpeedyNote strokes to PDF vector paths
// - PDF backgrounds: Embed source PDF pages as XObjects (preserves quality)
// - Image embedding: Export ImageObjects with smart compression
// - Other objects: Draw themselves into a PDF (ObjectPdf) and are placed as forms
// - Metadata: Preserve original PDF metadata and outline
//
// This is used on all platforms (desktop and Android) for PDF export,
// while viewing continues to use Poppler (desktop) or MuPdfProvider (Android).
// ============================================================================

// Qt includes needed by both real and stub class
#include <QCoreApplication>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <vector>

// Forward declarations (shared by both real and stub)
class Document;

/**
 * @brief Export options for PDF generation.
 */
struct PdfExportOptions {
    QString outputPath;             ///< Path to output PDF file
    QString pageRange;              ///< Page range string (e.g., "1-10, 15, 20-30") or empty for all
    int dpi = 300;                  ///< Target DPI for rasterized content
    bool preserveMetadata = true;   ///< Copy metadata from source PDF
    bool preserveOutline = true;    ///< Copy outline/bookmarks from source PDF
    bool annotationsOnly = false;   ///< Export strokes only on blank background (no PDF/grid/lines)
    bool darkModeBackground = false; ///< Apply HSL lightness inversion to PDF background (dark mode)
    bool darkenStrokes = false;      ///< Darken light-coloured strokes for printing (L>0.5 -> 1-L)
    bool skipImageMasking = false;   ///< Bypass image-region detection (invert everything)
    
    /// An edgeless canvas (which has no pages: pageRange isn't for it)
    enum class CanvasLayout {
        Automatic,  ///< One page up to 200 x 200 inches, otherwise sheets
        OnePage,    ///< Made smaller if it is larger than that
        Sheets      ///< An overview, and sheets of paper that lead to each other
    };
    CanvasLayout canvasLayout = CanvasLayout::Automatic;
    int sheetSize = -1;              ///< 4 to 0 for A4 to A0; -1: the smallest that gives few sheets
};

/**
 * @brief Result of a PDF export operation.
 */
struct PdfExportResult {
    bool success = false;
    QString errorMessage;
    int pagesExported = 0;
    int objectsLeftOut = 0;         ///< Of types only a newer version can show
    int tilesLeftOut = 0;           ///< Parts of a canvas that can't be read
    int canvasPercent = 100;        ///< Less if one page would have been too large
    qint64 fileSizeBytes = 0;

    /// For the user, if a successful export isn't complete. Otherwise empty.
    QString note() const
    {
        QStringList notes;
        if (objectsLeftOut > 0) {
            notes += QCoreApplication::translate("MuPdfExporter",
                "%n object(s) left out, which need a newer SpeedyNote", nullptr, objectsLeftOut);
        }
        if (tilesLeftOut > 0) {
            notes += QCoreApplication::translate("MuPdfExporter",
                "%n part(s) of the canvas left out, which can't be read", nullptr, tilesLeftOut);
        }
        if (canvasPercent < 100) {
            notes += QCoreApplication::translate("MuPdfExporter",
                "Made smaller (%1 %) to fit on one page of 200 x 200 inches").arg(qMax(1, canvasPercent));
        }
        return notes.join(QLatin1Char('\n'));
    }
};

#ifdef SPEEDYNOTE_MUPDF_EXPORT

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QSet>
#include <QSizeF>
#include <QRectF>
#include <QTransform>

// Forward declarations for MuPDF implementation
class Page;
class ImageObject;
class InkTextPdf;
class InsertedObject;
class LinkObject;
class ObjectPdf;
class PageBackground;
class PdfStreams;
class VectorLayer;
struct PdfOutlineItem;

// Forward declarations for MuPDF types (avoid exposing mupdf headers in public API)
// Note: fz_buffer cannot be forward declared (it's a typedef in MuPDF)
struct fz_context;
struct fz_document;
struct pdf_document;
struct pdf_page;
struct pdf_graft_map;
struct pdf_obj;

/**
 * @brief PDF Export Engine using MuPDF.
 * 
 * Exports SpeedyNote documents to PDF format with efficient handling of
 * partially-modified documents. Unmodified pages are copied directly from
 * the source PDF (page grafting), while modified pages are rendered with
 * vector strokes and embedded images.
 * 
 * Thread Safety: This class is NOT thread-safe. Export operations should
 * be run from a single thread, though progress signals are emitted for UI updates.
 * 
 * Usage:
 * @code
 * MuPdfExporter exporter;
 * exporter.setDocument(document);
 * 
 * PdfExportOptions options;
 * options.outputPath = "/path/to/output.pdf";
 * options.dpi = 300;
 * 
 * connect(&exporter, &MuPdfExporter::progressUpdated, this, &MyClass::onProgress);
 * 
 * PdfExportResult result = exporter.exportPdf(options);
 * if (!result.success) {
 *     qWarning() << "Export failed:" << result.errorMessage;
 * }
 * @endcode
 */
class MuPdfExporter : public QObject {
    Q_OBJECT

public:
    explicit MuPdfExporter(QObject* parent = nullptr);
    ~MuPdfExporter() override;
    
    // Disable copy (MuPDF context is not copyable)
    MuPdfExporter(const MuPdfExporter&) = delete;
    MuPdfExporter& operator=(const MuPdfExporter&) = delete;
    
    /**
     * @brief Set the document to export.
     * @param document The SpeedyNote document (must remain valid during export).
     */
    void setDocument(Document* document);
    
    /**
     * @brief Export the document to PDF.
     * @param options Export options (output path, page range, DPI, etc.)
     * @return Result containing success status and any error message.
     * 
     * This is a blocking operation. Connect to progressUpdated() for UI updates.
     * The document must be saved before export (no unsaved changes allowed).
     */
    PdfExportResult exportPdf(const PdfExportOptions& options);
    
    /**
     * @brief Cancel an ongoing export operation.
     * 
     * Safe to call from any thread. The export will stop at the next page boundary.
     */
    void cancel();
    
    /**
     * @brief Check if an export is currently in progress.
     */
    bool isExporting() const { return m_isExporting; }
    
    /**
     * @brief Parse a page range string into a list of page indices.
     * @param rangeString Range like "1-10, 15, 20-30" (1-based for user display)
     * @param totalPages Total number of pages in document
     * @return List of 0-based page indices, or empty if invalid
     * 
     * Examples:
     * - "1-5" → {0, 1, 2, 3, 4}
     * - "1, 3, 5" → {0, 2, 4}
     * - "1-3, 7-9" → {0, 1, 2, 6, 7, 8}
     * - "" or "all" → all pages
     */
    static QVector<int> parsePageRange(const QString& rangeString, int totalPages);
    
    /**
     * @brief Compress an image for PDF embedding with optional downsampling.
     * @param image Source image
     * @param hasAlpha Whether image has transparency
     * @param displaySizePt Display size in PDF points (72 DPI)
     * @param targetDpi Target resolution for downsampling (e.g., 300)
     * @return Compressed image data (JPEG or PNG)
     * 
     * If the image resolution exceeds what's needed for targetDpi at the given
     * display size, it will be downsampled to reduce file size.
     * 
     * Example: A 2000x1000 image displayed at 100x50 pt (1.39" x 0.69")
     * has effective DPI of 1440. If targetDpi is 300, it will be downsampled
     * to ~417x208 pixels.
     */
    static QByteArray compressImage(const QImage& image, bool hasAlpha, 
                                    const QSizeF& displaySizePt, int targetDpi);

    /**
     * @brief Convert highlight rects from page space to PDF user space.
     * @param pageRects Rects in SpeedyNote page coordinates (96 DPI, Y down)
     * @param toPdf Scales, and flips the Y axis
     * @return Rects in PDF points (72 DPI, Y up), one per input
     *
     * Each returned rect's x()/y() is the PDF-space LOWER-left corner with
     * positive width/height, which is exactly the argument order of the `re`
     * operator. Note this makes QRectF::bottom() the visual top; the y-up
     * convention is deliberate, since everything downstream is PDF geometry.
     *
     * The mapping is 1:1 and drops nothing, so callers can walk the input and
     * the output in lockstep. Degenerate rects are filtered by the caller.
     *
     * Public only so MuPdfExporterTests can reach it, like parsePageRange().
     */
    static QVector<QRectF> highlightRectsToPdfSpace(const QVector<QRectF>& pageRects,
                                                    const QTransform& toPdf);

signals:
    /**
     * @brief Emitted when export progress changes.
     * @param current Current page being processed (1-based)
     * @param total Total pages to export
     */
    void progressUpdated(int current, int total);
    
    /**
     * @brief Emitted when export completes successfully.
     */
    void exportComplete();
    
    /**
     * @brief Emitted when export is cancelled.
     */
    void exportCancelled();
    
    /**
     * @brief Emitted when export fails with an error.
     * @param errorMessage Description of the error
     */
    void exportFailed(const QString& errorMessage);

private:
    // Owning MuPDF handles for one PDF source (a document may draw pages from
    // several sources). m_pdf aliases the same underlying document as m_doc and
    // must NOT be dropped separately.
    struct SourceHandles {
        fz_document* doc = nullptr;
        pdf_document* pdf = nullptr;
        struct pdf_graft_map* graft = nullptr;  // one graft map per source
    };

    // ===== Initialization =====
    
    /**
     * @brief Initialize MuPDF context and create output document.
     * @return true if successful
     */
    bool initContext();
    
    /**
     * @brief Clean up MuPDF resources.
     */
    void cleanup();
    
    /**
     * @brief Open the PRIMARY source PDF, cache its handles, and make it active.
     * @return true if opened (or no source PDF needed); false on a fatal primary error.
     *
     * Non-primary sources are opened lazily and gracefully via sourceHandlesFor().
     */
    bool openSourcePdf();

    /**
     * @brief Resolve (opening + caching on first use) the MuPDF handles for a source.
     * @param sourceId Source id ("" = primary source).
     * @return Cached handles (never null once ctx/output exist); handles may hold
     *         null doc/pdf/graft when the source file is missing/invalid, in which
     *         case callers fall back to blank-page rendering.
     *
     * A missing or unopenable non-primary source degrades gracefully (blank pages)
     * rather than aborting the whole export.
     */
    SourceHandles* sourceHandlesFor(const QString& sourceId);

    /**
     * @brief Point the active-source aliases (m_sourceDoc/m_sourcePdf/m_graftMap) at
     *        the given source, opening it on first use.
     * @param sourceId Source id ("" = primary source).
     */
    void activateSource(const QString& sourceId);
    
    // Each returns what went wrong, or an empty string.
    QString makePdf(PdfExportResult& result);
    QString addPages(const QVector<int>& pageIndices, PdfExportResult& result);
    QString addCanvas(PdfExportResult& result);
    
    // ===== Page Processing =====
    
    /**
     * @brief Graft an unmodified page from source PDF.
     * @param pageIndex 0-based page index
     * @return true if successful
     */
    bool graftPage(int pageIndex);
    
    /**
     * @brief Build a page: background, layers, objects, annotations.
     * @param pageIndex 0-based page index
     * @return true if successful
     */
    bool renderPage(int pageIndex);
    
    struct PageContent;  // a page while renderPage() puts it together
    struct Marks;        // what becomes its annotations
    
    // The add…() functions are called inside renderPage()'s fz_try.
    pdf_obj* newPage(const QSizeF& sizePt, const QByteArray& ops, pdf_obj* resources);
    void addPageBackground(PageContent& content);
    bool addPdfBackground(PageContent& content, int sourcePage);
    void addPaperBackground(PageContent& content);
    void addBackgroundItems(PageContent& content, const PageBackground& background, const QColor& paper);
    QColor exportedPaper(const QColor& color) const;
    void addLayersAndObjects(PageContent& content);
    void addStrokes(PageContent& content, const VectorLayer* layer);
    void addSimpleStrokes(PageContent& content, const VectorLayer* layer, qreal tolerance);
    void addObjects(PageContent& content, int affinity);
    void addImage(PageContent& content, const ImageObject* object);
    QByteArray addImageResource(PageContent& content, const QImage& image, bool hasAlpha,
                                const QSizeF& size);
    QByteArray opacityState(PageContent& content, qreal opacity);
    
    /**
     * @brief Import a PDF page as a form XObject.
     * @param sourcePageIndex 0-based index in @p source
     * @param into An object of the output to become the form; a new one if null
     * @return Our reference to the form, or nullptr on failure
     */
    pdf_obj* importPageAsXObject(pdf_document* source, pdf_graft_map* graftMap,
                                 int sourcePageIndex, pdf_obj* into = nullptr);
    
    // ===== Objects that draw themselves (see ObjectPdf.h) =====
    
    struct PlacedObject {
        int objectPage = 0;        ///< in m_objectPdf
        QPointF origin;            ///< its lower left corner, in PDF space
        pdf_obj* form = nullptr;   ///< ours; empty until placeObjects()
        pdf_obj* page = nullptr;   ///< ours; the page it is on. Null on a canvas
        QPointF tileOrigin;        ///< on a canvas
    };
    
    void addDrawnObject(PageContent& content, const InsertedObject* object);
    bool placeObjects();
    void correctFonts(pdf_document* source, int objectPage, QSet<int>& done);
    void copyWebLinks(pdf_document* source, const PlacedObject& placed);
    
    // ===== Annotations =====
    
    /**
     * @brief Build the /Annots array for a page: highlights and web addresses.
     * @param toPdf From the units of @p marks to the page of the PDF
     * @return The array, or nullptr when the page has neither
     *
     * Highlights are LinkObjects with a non-empty HighlightRegion. They become
     * real PDF markup annotations rather than content-stream paths, so a reader
     * can list, select and delete them. The cost is that annotations paint
     * after the content stream, so an exported highlight sits above ink it
     * renders beneath in the app; at 50% alpha that tints rather than hides.
     */
    pdf_obj* buildAnnots(const Marks& marks, const QTransform& toPdf);
    void collectMarks(const PageContent& content, const QPointF& offset, Marks& marks) const;
    QString highlightComment(const LinkObject* link) const;
    pdf_obj* newLink(const QRectF& rectPt);
    pdf_obj* newWebLink(const QRectF& rectPt, const QByteArray& address);
    
    // Note: buildHighlightAppearance() is a static helper in MuPdfExporter.cpp;
    // it builds the /AP normal-appearance Form XObject, which is what makes the
    // exported mark match LinkObject::renderRegion() instead of whatever the
    // viewer would synthesize (no viewer draws a dotted underline).
    
    // ===== Edgeless canvas (MuPdfCanvasExport.cpp) =====
    
    struct Canvas;
    class CanvasView;
    bool storeTile(int tx, int ty, PdfExportResult& result);
    void storePart(PageContent& content, int step, int tx, int ty, PageContent* simple = nullptr);
    int storeForm(PageContent& content, const QRectF& box);
    size_t paperFor(const QColor& color, const PageBackground& background);
    bool addOnePage(PdfExportResult& result);
    bool addSheets(PdfExportResult& result);
    bool writeCanvasOutline();
    
    // ===== Metadata and Outline =====
    
    /**
     * @brief Copy metadata from source PDF and add SpeedyNote attribution.
     * @return true if successful
     */
    bool writeMetadata();
    bool writeInkFont();
    
    /**
     * @brief Copy and adjust outline/bookmarks for page range.
     * @param exportedPages List of exported page indices (for remapping)
     * @return true if successful
     */
    bool writeOutline(const QVector<int>& exportedPages);
    bool addOutline(const QVector<PdfOutlineItem>& outline,
                    const std::function<int(const PdfOutlineItem&)>& exportIndexOf);
    // Note: buildAggregatedOutline is a static helper in MuPdfExporter.cpp; it
    // renders Document::aggregatedOutline() into the output PDF's bookmark tree.
    
    // ===== Finalization =====
    
    /**
     * @brief Write the PDF to disk.
     * @param outputPath Path to output file
     * @return true if successful
     */
    bool saveDocument(const QString& outputPath);

private:
    // Document reference
    Document* m_document = nullptr;
    
    // MuPDF contexts (mutable because MuPDF modifies internal state on "read" ops)
    mutable fz_context* m_ctx = nullptr;
    pdf_document* m_outputDoc = nullptr;

    // Per-source MuPDF handles, owned here. Key = Page::pdfSourceId ("" = primary).
    // Opened lazily via sourceHandlesFor() and all dropped in cleanup().
    std::map<QString, SourceHandles> m_sources;
    QString m_currentSourceId;  // id of the source the m_source* aliases point at

    // Active-source aliases (NON-owning; point into the m_sources entry selected by
    // activateSource()). The per-page graft/render code uses these directly.
    fz_document* m_sourceDoc = nullptr;
    pdf_document* m_sourcePdf = nullptr;
    struct pdf_graft_map* m_graftMap = nullptr;
    
    std::unique_ptr<ObjectPdf> m_objectPdf;    ///< made for the first such object
    std::vector<PlacedObject> m_placedObjects;
    std::unique_ptr<PdfStreams> m_streams;
    std::unique_ptr<InkTextPdf> m_inkText;
    std::unique_ptr<Canvas> m_canvas;
    
    // Export state
    bool m_isExporting = false;
    std::atomic<bool> m_cancelled{false};  ///< Thread-safe cancellation flag
    PdfExportOptions m_options;
    QString m_lastError;  ///< Detailed error message from last failed operation
    int m_objectsLeftOut = 0;
};

#else // SPEEDYNOTE_MUPDF_EXPORT not defined

/**
 * @brief Stub class when MuPDF is not available.
 * 
 * All export operations will fail with an appropriate error message.
 */
class MuPdfExporter : public QObject {
    Q_OBJECT
public:
    explicit MuPdfExporter(QObject* parent = nullptr) : QObject(parent) {}
    
    void setDocument(Document*) {}
    
    PdfExportResult exportPdf(const PdfExportOptions&) { 
        PdfExportResult result;
        result.success = false;
        result.errorMessage = QStringLiteral("PDF export requires MuPDF. Install libmupdf-dev and rebuild.");
        emit exportFailed(result.errorMessage);
        return result;
    }
    
    void cancel() {}
    bool isExporting() const { return false; }
    
    static QVector<int> parsePageRange(const QString&, int) { return {}; }

signals:
    void progressUpdated(int current, int total);
    void exportComplete();
    void exportCancelled();
    void exportFailed(const QString& errorMessage);
};

#endif // SPEEDYNOTE_MUPDF_EXPORT

