#pragma once

// ============================================================================
// PdfSearchEngine - PDF text search functionality with caching
// ============================================================================
// Provides streaming search through PDF text content with match highlighting.
//
// Design:
// - Searches one page at a time to minimize memory usage
// - Caches search results per page for fast navigation
// - Uses background thread for non-blocking search
// - Pre-caches nearby pages after finding first result
// ============================================================================

#include <QString>
#include <QRectF>
#include <QVector>
#include <QObject>
#include <QHash>
#include <QMutex>
#include <QThread>
#include <QFuture>
#include <QFutureWatcher>
#include <functional>
#include <memory>
#include <utility>

#include "../objects/TextBoxObject.h"  // TextBoxLayoutInput
#include "../ocr/OcrTextBlock.h"

class Document;
class Page;
class PdfProvider;
class InsertedObject;

// ============================================================================
// Data Structures
// ============================================================================

/**
 * @brief A single search match within a PDF page or OCR text block.
 */
struct PdfSearchMatch {
    enum Source {
        PdfText,        ///< From PdfProvider::textBoxes (bounding rect in PDF coords, 72 DPI)
        OcrText,        ///< From OcrTextBlock on a paged document (bounding rect in page coords, 96 DPI)
        OcrTextTile,    ///< From OcrTextBlock in an edgeless tile (bounding rect in tile-local coords)
        TextBoxObj,     ///< From TextBoxObject or locked OcrTextObject (bounding rect in page coords)
        TextBoxObjTile, ///< From TextBoxObject/locked OCR in edgeless tile (tile-local coords)
        Note,           ///< In a note, or what an annotation is called: where that is on the page
        NoteTile        ///< The same in an edgeless tile
    };
    /// Whether boundingRect is on a tile
    bool onTile() const { return source == OcrTextTile || source == TextBoxObjTile || source == NoteTile; }

    Source source = PdfText;
    int pageIndex = -1;      ///< Page index (paged) or virtual sequential ID (edgeless)
    int matchIndex = -1;     ///< Index within page/tile matches (for cycling)
    QRectF boundingRect;     ///< Bounding rectangle (coordinate space depends on source)

    int tileX = 0;           ///< Edgeless tile X (meaningful for OcrTextTile/TextBoxObjTile)
    int tileY = 0;           ///< Edgeless tile Y (meaningful for OcrTextTile/TextBoxObjTile)

    QString around;          ///< Some of the text it is in, only of the first of each source on a page

    bool isValid() const { return pageIndex >= 0 && matchIndex >= 0; }
};

Q_DECLARE_METATYPE(PdfSearchMatch)

/**
 * @brief Current state of a search session.
 * 
 * Tracks the search parameters and current position for navigation.
 */
struct PdfSearchState {
    QString searchText;              ///< The text being searched for
    bool caseSensitive = false;      ///< Case-sensitive matching
    bool wholeWord = false;          ///< Whole word matching only
    
    int currentPageIndex = -1;       ///< Page of current match (-1 if none)
    int currentMatchIndex = -1;      ///< Index of current match on page (-1 if none)
    
    /// All matches on the current page (for cycling through them)
    QVector<PdfSearchMatch> currentPageMatches;
    
    /**
     * @brief Check if there is a current match.
     */
    bool hasCurrentMatch() const {
        return currentPageIndex >= 0 && 
               currentMatchIndex >= 0 && 
               currentMatchIndex < currentPageMatches.size();
    }
    
    /**
     * @brief Get the current match.
     * @return Current match, or invalid match if none.
     */
    PdfSearchMatch currentMatch() const {
        if (hasCurrentMatch()) {
            return currentPageMatches[currentMatchIndex];
        }
        return PdfSearchMatch();
    }
    
    /**
     * @brief Clear all state.
     */
    void clear() {
        searchText.clear();
        caseSensitive = false;
        wholeWord = false;
        currentPageIndex = -1;
        currentMatchIndex = -1;
        currentPageMatches.clear();
    }
    
    /**
     * @brief Reset match state but keep search parameters.
     */
    void resetMatch() {
        currentPageIndex = -1;
        currentMatchIndex = -1;
        currentPageMatches.clear();
    }
};

// ============================================================================
// Search Cache Entry
// ============================================================================

/**
 * @brief Cached search results for a single page.
 */
struct PdfSearchCacheEntry {
    int pageIndex = -1;
    QVector<PdfSearchMatch> matches;
    bool searched = false;  ///< True if page has been searched (even if no matches)
};

// ============================================================================
// Search Engine with Caching
// ============================================================================

/**
 * @brief Engine for searching text within PDF documents.
 * 
 * Features:
 * - Caches search results per page for fast repeat navigation
 * - Runs search in background thread for responsive UI
 * - Pre-caches nearby pages after finding first result
 * - LRU cache eviction to limit memory usage
 */
class PdfSearchEngine : public QObject {
    Q_OBJECT
    
public:
    explicit PdfSearchEngine(QObject *parent = nullptr);
    ~PdfSearchEngine() override;
    
    /**
     * @brief Set the document to search.
     * @param doc Document containing the PDF.
     */
    void setDocument(Document *doc);

    /**
     * @brief Zoom to use when laying out legacy (pre-version-1) text boxes.
     *
     * Legacy layout measures its padding in screen pixels, so its document-space
     * content rectangle depends on the zoom it is rendered at. Match rectangles
     * are in document space, so searching at a fixed zoom would place hits a few
     * units away from the glyphs the user sees. Callers set this from the
     * viewport that started the search, before calling findNext/findPrev/
     * scanAllPages. Version-1 boxes ignore it; their layout is zoom-independent.
     */
    void setLegacyLayoutZoom(qreal zoom);
    
    /**
     * @brief Find the next match.
     * @param text Text to search for.
     * @param caseSensitive Case-sensitive matching.
     * @param wholeWord Whole word matching only.
     * @param startPage Page to start searching from.
     * @param startMatchIndex Match index on start page to start after (-1 for beginning).
     * 
     * Searches forward from the given position. Wraps around to page 0
     * if the end is reached without finding a match.
     */
    void findNext(const QString& text, bool caseSensitive, bool wholeWord,
                  int startPage, int startMatchIndex = -1);
    
    /**
     * @brief Find the previous match.
     * @param text Text to search for.
     * @param caseSensitive Case-sensitive matching.
     * @param wholeWord Whole word matching only.
     * @param startPage Page to start searching from.
     * @param startMatchIndex Match index on start page to start before (-1 for end).
     * 
     * Searches backward from the given position. Wraps around to last page
     * if the beginning is reached without finding a match.
     */
    void findPrev(const QString& text, bool caseSensitive, bool wholeWord,
                  int startPage, int startMatchIndex = -1);

    /**
     * @brief Scan the entire document for matches, streaming results (SBS2).
     * @param text Text to search for.
     * @param caseSensitive Case-sensitive matching.
     * @param wholeWord Whole word matching only.
     *
     * Walks every page on a background thread (reusing the per-page cache),
     * emitting pageScanned() for each page with >=1 match and scanComplete()
     * at the end. Independent of findNext/findPrev navigation. No-op for
     * edgeless documents (page-axis markers are paged-only). Restarting cancels
     * any in-flight scan. It begins at @p from, where the user is, and goes on
     * at the beginning after the last page.
     */
    void scanAllPages(const QString& text, bool caseSensitive, bool wholeWord, int from = 0);

    /**
     * @brief Cancel any ongoing whole-document scan (SBS2).
     */
    void cancelScan();
    
    /**
     * @brief Cancel any ongoing search.
     */
    void cancel();

    /**
     * @brief Cancel and join every worker before the document/provider graph changes.
     */
    void cancelAndWait();
    
    /**
     * @brief Clear the search cache.
     * Call when search parameters change or document changes.
     */
    void clearCache();
    
    /**
     * @brief Get current cache size.
     */
    int cacheSize() const;
    
signals:
    /**
     * @brief Emitted when a match is found.
     * @param match The found match.
     * @param allPageMatches All matches on the same page (for highlighting).
     */
    void matchFound(const PdfSearchMatch& match, 
                    const QVector<PdfSearchMatch>& allPageMatches);
    
    /**
     * @brief Emitted when search completes without finding a match.
     * @param wrapped True if the search wrapped around the entire document.
     */
    void notFound(bool wrapped);
    
    /**
     * @brief Emitted to update search progress.
     * @param currentPage Current page being searched.
     * @param totalPages Total pages in document.
     */
    void progressUpdated(int currentPage, int totalPages);

    /**
     * @brief SBS2: emitted (queued) as each page with matches is scanned.
     * @param pageIndex Notebook page index.
     * @param matches All matches found on that page.
     */
    void pageScanned(int pageIndex, const QVector<PdfSearchMatch>& matches);

    /**
     * @brief SBS2: emitted when a whole-document scan finishes.
     * @param totalMatches Total match count across the document.
     */
    void scanComplete(int totalMatches);
    
private slots:
    void onSearchFinished();
    void onPrecacheFinished();
    
private:
    // ===== Worker inputs =====
    //
    // Search workers run on QtConcurrent threads and must never touch the
    // Document: page()/getTile() load lazily (mutating its maps, creating
    // pixmaps) and providerForSource() opens and drops providers, all of which
    // the GUI thread does concurrently. Instead, the GUI thread captures a
    // SearchSnapshot -- plain data for pages/tiles in memory, file paths for
    // the rest -- and workers read PDFs through their own providers.

    /// One text box (or locked OCR text object), reduced to its layout input.
    struct TextInput {
        QPointF position;
        TextBoxLayoutInput input;
    };

    /// An annotation, with what it is called and the notes it has.
    struct NoteInput {
        QRectF place;
        QString name;
        QStringList files;
    };

    /// Everything searched besides PDF text, for one page or tile.
    struct SearchInputs {
        QVector<OcrTextBlock> ocrBlocks;
        QVector<TextInput> texts;
        QVector<NoteInput> notes;
    };

    struct SnapshotItem {
        // Paged: one notebook page. Edgeless: one tile, in search order.
        QString objectsPath;     ///< page/tile JSON on disk (used when !inMemory)
        QString ocrPath;         ///< OCR sidecar on disk
        QString pdfPath;         ///< resolved PDF file of the page's source ("" = none)
        int providerPage = -1;   ///< page index within pdfPath
        int tileX = 0;
        int tileY = 0;
        /// In memory when captured: @ref inputs is authoritative (it may hold
        /// unsaved edits); otherwise the worker reads the files above.
        bool inMemory = false;
        /// Edgeless only: an in-memory tile without OCR blocks still reads its
        /// sidecar (matches what search did before snapshots).
        bool ocrFromDiskIfEmpty = false;
        SearchInputs inputs;
    };

    struct SearchSnapshot {
        bool edgeless = false;
        QString bundle;
        qreal legacyLayoutZoom = 1.0;
        QVector<SnapshotItem> items;
    };

    /// GUI thread: the snapshot for the current document, built on first use
    /// and dropped by clearCache()/setDocument(). Workers hold their own copy.
    std::shared_ptr<const SearchSnapshot> snapshot();

    /// Worker side: the inputs of one item (from memory or from its files).
    static SearchInputs inputsFor(const SnapshotItem& item, qreal legacyZoom);
    /// GUI side: capture what a loaded page/tile contributes to search.
    static SearchInputs captureInputs(const Page* page, qreal legacyZoom);
    /// Add @p obj if there is text to it (a text box, a locked OCR object, an annotation).
    static void appendInput(const InsertedObject* obj, qreal legacyZoom, SearchInputs& out);

    /// Worker side: this engine's own provider for @p path (opened on first
    /// use; dropped by clearCache()/setDocument()).
    std::shared_ptr<PdfProvider> providerFor(const QString& path);

    /**
     * @brief Search a single page or tile of @p snap for matches.
     * @return All matches on it.
     */
    QVector<PdfSearchMatch> searchItem(const SearchSnapshot& snap, int index,
                                       const QString& text, bool caseSensitive,
                                       bool wholeWord);

    /**
     * @brief Get cached results for a page/tile, or search it if not cached.
     *
     * Shared by the Find Next walk, the pre-cache and the whole-document scan
     * so they cannot disagree on what counts as a match.
     */
    QVector<PdfSearchMatch> getCachedOrSearch(const SearchSnapshot& snap, int index);
    
    /**
     * @brief Check if a page is in the cache.
     */
    bool isPageCached(int pageIndex) const;
    
    /**
     * @brief Add results to cache.
     */
    void addToCache(int pageIndex, const QVector<PdfSearchMatch>& matches);
    
    /**
     * @brief Start background pre-caching around a page.
     */
    void startPrecaching(int centerPage, int direction);
    
    /**
     * @brief Background thread function for Find Next/Previous (pages or tiles).
     */
    void doSearch(std::shared_ptr<const SearchSnapshot> snap, int startIndex,
                  int startMatchIndex, int direction);
    
    /**
     * @brief Background thread function for pre-caching.
     */
    void doPrecache(std::shared_ptr<const SearchSnapshot> snap);

    /**
     * @brief SBS2: background thread function for the whole-document scan.
     */
    void doScanAll(std::shared_ptr<const SearchSnapshot> snap, int from, int scan);
    void tellScan(int scan, std::function<void()> tell);

    /// Worker side: annotations and their notes. Several matches in one note count as one.
    static QVector<PdfSearchMatch> searchNotes(const SearchSnapshot& snap, int index, const QVector<NoteInput>& notes,
                                               const QString& text, bool caseSensitive, bool wholeWord,
                                               int matchIndexOffset);

    /**
     * @brief Search OCR text blocks for matches.
     */
    QVector<PdfSearchMatch> searchOcrBlocks(
        int pageIndex,
        const QVector<OcrTextBlock>& blocks,
        const QString& text,
        bool caseSensitive,
        bool wholeWord,
        PdfSearchMatch::Source source,
        int tileX, int tileY,
        int matchIndexOffset) const;

    /**
     * @brief Search TextBoxObject and locked OcrTextObject inputs.
     */
    QVector<PdfSearchMatch> searchTextInputs(
        int pageIndex,
        const QVector<TextInput>& texts,
        const QString& text,
        bool caseSensitive,
        bool wholeWord,
        PdfSearchMatch::Source source,
        int tileX, int tileY,
        int matchIndexOffset) const;

    Document *m_document = nullptr;
    /// Set on the GUI thread; captured into each snapshot.
    std::atomic<qreal> m_legacyLayoutZoom{1.0};
    std::atomic<bool> m_searchCancelled{false};   ///< Cancellation for main search only
    std::atomic<bool> m_precacheCancelled{false}; ///< Cancellation for pre-cache only
    int m_scan = 0;                               ///< Which one is running; for the main thread
    std::atomic<bool> m_scanCancelled{false};     ///< SBS2: cancellation for whole-document scan
    
    // Current search parameters
    QString m_searchText;
    bool m_caseSensitive = false;
    bool m_wholeWord = false;
    
    // Cache: pageIndex -> matches
    mutable QMutex m_cacheMutex;
    QHash<int, PdfSearchCacheEntry> m_cache;
    static constexpr int MAX_CACHE_SIZE = 2000;  ///< Max pages to cache (entire document)

    std::shared_ptr<const SearchSnapshot> m_snapshot;  ///< GUI thread only
    mutable QMutex m_providerMutex;
    QHash<QString, std::shared_ptr<PdfProvider>> m_providers;  ///< workers' own providers
    
    // Background search
    QFutureWatcher<void> m_searchWatcher;
    QFutureWatcher<void> m_precacheWatcher;
    QFutureWatcher<void> m_scanWatcher;              ///< SBS2: whole-document scan
    
    // Result from background search (protected by mutex)
    mutable QMutex m_resultMutex;
    bool m_hasResult = false;
    PdfSearchMatch m_foundMatch;
    QVector<PdfSearchMatch> m_foundPageMatches;
    bool m_searchWrapped = false;
    bool m_searchNotFound = false;
    
    // Precache state
    std::atomic<bool> m_precaching{false};
};

