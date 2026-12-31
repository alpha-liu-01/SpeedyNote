#pragma once

// ============================================================================
// Document - The central data structure for a notebook
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.2.3)
//
// Document represents an open notebook and owns:
// - All Pages (paged or edgeless mode)
// - PDF reference (external, not embedded)
// - Metadata (name, author, dates, settings)
// - Bookmarks
//
// Document is a pure data class - rendering and input are handled by
// DocumentViewport (Phase 1.3).
// ============================================================================

#include "ContainerFile.h"
#include "DocumentListener.h"
#include "NewId.h"
#include "Page.h"
#include "PageLayout.h"
#include "NotebookIndex.h"
#include "TileReach.h"
#include "NotebookUpgrade.h"
#include "Revision.h"
#include "UnknownFields.h"
#include "../pdf/PdfProvider.h"
#include "LinkOutlineEntry.h"

#include <QCoreApplication>  // For translate() in displayName()
#include <QString>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QColor>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QFuture>
#include <QImage>
#include <QPixmap>
#include <QThreadPool>
#include <QSet>
#include <QHash>
#include <QMap>
#include <QVector>
#include <QStringList>
#include <functional>
#include <vector>
#include <map>
#include <set>
#include <atomic>
#include <memory>
#include <optional>

class BundleSave;
class PageSnapshot;
class ImageObject;
class MarkdownNote;

// ============================================================================
// LayerDefinition - Layer metadata for edgeless mode manifest (Phase 5.6)
// ============================================================================

/**
 * @brief Layer metadata for edgeless mode manifest.
 * 
 * In edgeless mode, layer structure (name, visibility, opacity, locked) is
 * stored once in the document manifest. Individual tiles only store strokes
 * with layer IDs - they don't duplicate layer metadata.
 * 
 * This enables O(1) layer operations (add/remove/rename/reorder) without
 * touching any tile files.
 */
struct LayerDefinition {
    QString id;                     ///< UUID for tracking
    QString name;                   ///< User-visible layer name
    bool visible = true;            ///< Whether layer is rendered
    qreal opacity = 1.0;            ///< Layer opacity (0.0 to 1.0)
    bool locked = false;            ///< If true, layer cannot be edited
    QJsonObject unknown;            ///< What a newer version stored with it
    
    /**
     * @brief Serialize to JSON.
     */
    QJsonObject toJson() const {
        QJsonObject obj = unknown;
        obj["id"] = id;
        obj["name"] = name;
        obj["visible"] = visible;
        obj["opacity"] = opacity;
        obj["locked"] = locked;
        return obj;
    }
    
    /**
     * @brief Deserialize from JSON.
     */
    static LayerDefinition fromJson(const QJsonObject& obj) {
        LayerDefinition def;
        def.id = obj["id"].toString();
        def.name = obj["name"].toString("Layer");
        def.visible = obj["visible"].toBool(true);
        def.opacity = obj["opacity"].toDouble(1.0);
        def.locked = obj["locked"].toBool(false);
        static constexpr const char* kFields[] = {"id", "name", "visible", "opacity", "locked"};
        def.unknown = UnknownFields::of(obj, kFields);
        
        // Generate UUID if missing (for backwards compatibility)
        if (def.id.isEmpty()) {
            def.id = NewId::make();
        }
        return def;
    }
};

// ============================================================================
// PdfSource - One external/bundled PDF a document draws page backgrounds from
// ============================================================================

/**
 * @brief A single PDF source registered with a document.
 *
 * A document owns an ordered list of sources. An explicit flag identifies the
 * optional primary source (the PDF a document was born from); list position is
 * not significant. The primary is mirrored to the legacy top-level
 * pdf_path/pdf_hash/pdf_size manifest keys for backward compatibility. A page
 * references its source by id via Page::pdfSourceId (empty id = primary).
 *
 * bundledFile / pageMap describe the compact in-bundle fallback generated for
 * pages imported from non-primary sources.
 */
struct PdfSource {
    QString id;                 ///< UUID identifying this source within the document
    QString path;               ///< Absolute path to the PDF file (may be stale -> relink)
    QString relativePath;       ///< Path relative to the bundle dir (portable .snbx)
    QString hash;               ///< SHA-256 of first 1MB ("sha256:...") of the original PDF
    qint64 size = 0;            ///< File size in bytes of the original PDF
    int pageCount = 0;          ///< Page count of the original (never the bundled mini-PDF).
                                ///< 0 = unknown, which is what pre-"pages" documents carry.
                                ///< Sanity-checks a file whose bytes have drifted: a rewrite
                                ///< that kept every page is safe to keep using, a document
                                ///< that gained or lost pages would misplace annotations.
    bool bundled = false;       ///< True if materialized into the bundle (mini-PDF)
    QString bundledFile;        ///< Relative path of the bundled mini-PDF (when bundled)
    QHash<int,int> pageMap;     ///< Original PDF page -> bundled-file page (when bundled)
    bool primary = false;       ///< True for the document's own base PDF (never bundled/minified,
                                ///< mirrored to legacy pdf_path). Imported sources are non-primary.
    QJsonObject unknown;        ///< What a newer version stored with it

    /// The original page at @p place of the bundled file. -1 if there is none, or
    /// more than one: then the notebook can't tell which it is.
    int originalAt(int place) const;
    /// The page map as it is stored.
    QJsonObject pageMapToJson() const;

private:
    /// Made from the page map when it is asked for. The map is a shared copy, so
    /// any change to the real one tells them apart.
    struct Derived {
        QHash<int, int> pageMap;
        QHash<int, int> originalAt;
        QJsonObject json;
    };
    const Derived& derived() const;
    mutable Derived m_derived;
};

enum class PdfSourceHealthStatus {
    AvailableExternal,
    AvailableRelative,
    AvailableBundled,
    /// The file no longer matches its stored fingerprint but still has the page
    /// count the notebook expects, so it is used anyway. Advisory, not a repair
    /// state: re-saving a PDF in another app rewrites its metadata without
    /// touching a single page.
    AvailableUpdated,
    PartialBundled,
    Missing,
    Unreadable,
    IdentityMismatch
};

struct PdfSourceHealth {
    QString sourceId;           ///< Empty for the primary source, otherwise the registry UUID
    QString title;
    QString activePath;
    PdfSourceHealthStatus status = PdfSourceHealthStatus::Missing;
    int referencedPages = 0;
    int unavailablePages = 0;

    bool requiresRepair() const {
        return unavailablePages > 0
            && (status == PdfSourceHealthStatus::PartialBundled
            || status == PdfSourceHealthStatus::Missing
            || status == PdfSourceHealthStatus::Unreadable
            || status == PdfSourceHealthStatus::IdentityMismatch);
    }
};

// ============================================================================

/**
 * @brief Result of a cross-document page import (Plan B).
 *
 * Returned by Document::importPagesFrom. Carries the final, id-regenerated page
 * JSON for each inserted page (in insertion order, starting at destStartIndex)
 * plus old->new id maps that later plans (B-links) use to remap link targets.
 */
struct PageImportResult {
    QVector<QJsonObject> insertedPageJson;  ///< Final id-regenerated page JSON, in insertion order
    int destStartIndex = -1;                ///< Notebook index of the first inserted page
    QHash<QString, QString> pageUuidMap;    ///< Source page uuid -> new destination uuid
    QHash<QString, QString> objectIdMap;    ///< Source object id -> new object id
};

// ============================================================================

/**
 * @brief The central data structure representing an open notebook.
 * 
 * Document is the in-memory representation of a .snb notebook bundle.
 * It owns all pages, references external PDFs, and manages metadata.
 * 
 * Supports two modes:
 * - Paged: Traditional page-based document (multiple pages)
 * - Edgeless: Single infinite canvas (one unbounded page)
 */
class Document {
public:
    // ===== Document Mode =====
    
    /**
     * @brief The document layout mode.
     */
    enum class Mode {
        Paged,      ///< Traditional page-based document
        Edgeless    ///< Single infinite canvas
    };
    
    // ===== Identity & Metadata =====
    QString id;                         ///< UUID for tracking
    QString name;                       ///< Display name (notebook title)
    QString author;                     ///< Optional author field
    QDateTime created;                  ///< Creation timestamp
    QDateTime lastModified;             ///< Last modification timestamp
    
    // ===== Document Mode =====
    Mode mode = Mode::Paged;            ///< Layout mode
    
    // ===== Default Page Settings =====
    // These are applied to new pages created in this document
    Page::BackgroundType defaultBackgroundType = Page::BackgroundType::None;
    QColor defaultBackgroundColor = Qt::white;
    QColor defaultGridColor = QColor(200, 200, 200);
    int defaultGridSpacing = 32;
    int defaultLineSpacing = 32;
    QSizeF defaultPageSize = QSizeF(816, 1056);  ///< Default page size (US Letter at 96 DPI)
    
    // ===== OCR Settings =====
    QString ocrLanguage;                ///< Per-document OCR recognizer name (empty = global fallback)
    bool ocrSnapToBackground = false;   ///< Snap OCR grouping to grid/line spacing
    bool ocrAutoRecognize = false;      ///< Re-run OCR automatically after strokes settle
    /// CJK grid-cell mode. Tri-state: -1 = inherit the global setting, 0 = off,
    /// 1 = on. Resolved (and gated on a CJK recognizer) by resolveOcrCjkGridMode().
    int ocrCjkGridModeOverride = -1;

    // ===== PDF Display Overrides (PDF-backed documents only) =====
    // Tri-state: -1 = inherit global setting, 0 = off, 1 = on.
    int pdfInvertDarkOverride = -1;          ///< Invert PDF lightness in dark mode
    int pdfInvertIncludeImagesOverride = -1; ///< Invert entire page including images
    /// Nothing in it is shown darkened, whatever the settings say (see DarkPaper.h)
    bool asOnPaper = false;

    // ===== State =====
    bool modified = false;              ///< True if document has unsaved changes
    int lastAccessedPage = 0;           ///< Last viewed page index (for restoring position)
    std::optional<PageLayout> pageLayout;  ///< On this device, like the page. Empty: none yet
    PageFit pageFit = PageFit::None;
    qreal lockedZoom = 0.0;  ///< Device-local view state. Zero means free zoom.
    bool centerLocked = false;

    /// Books in Japanese or Chinese: the next page is to the left. In the notebook.
    bool rightToLeft = false;
    
    /// Colours, see NotebookFile::marksOf(). In the old format only the launcher's list keeps them.
    QList<int> marks;
    
    // ===== Constructors & Rule of Five =====
    
    /**
     * @brief Default constructor.
     * Creates a new document with a unique ID and current timestamp.
     */
    Document();
    
    /**
     * @brief Destructor.
     * Cleans up pages and PDF provider (via unique_ptr).
     * In debug builds, logs destruction for memory leak detection.
     */
    ~Document();
    
    // Document is non-copyable due to unique_ptr members
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;
    
    // Document is movable
    Document(Document&&) = default;
    Document& operator=(Document&&) = default;
    
    // ===== Factory Methods =====
    
    /**
     * @brief Create a new empty document.
     * @param docName Display name for the document.
     * @param docMode Layout mode (Paged or Edgeless).
     * @return New document with one empty page.
     */
    static std::unique_ptr<Document> createNew(const QString& docName, 
                                                Mode docMode = Mode::Paged);
    
    /**
     * @brief Create a new document for annotating a PDF.
     * @param docName Display name for the document.
     * @param pdfPath Path to the PDF file.
     * @return New document configured for PDF annotation, or nullptr on failure.
     * 
     * Creates one page per PDF page, each with BackgroundType::PDF.
     */
    static std::unique_ptr<Document> createForPdf(const QString& docName,
                                                   const QString& pdfPath);
    
    // ===== Utility =====
    
    /**
     * @brief Mark the document as modified.
     */
    void markModified()
    {
        if (!isReadOnly()) {
            noteModified();
            if (m_listener) m_listener->settingsChanged();
        }
    }
    
    /// The session it is open in, see DocumentSession. Null if there is none.
    DocumentListener* listener() const { return m_listener; }
    void setListener(DocumentListener* listener) { m_listener = listener; }
    
    /// Nothing was ever put into it, or everything was removed again. Not if anything
    /// can't be told without reading files.
    bool isBlank() const;
    
    // ===== Reading only =====
    
    enum class ReadOnly {
        No,
        NewerVersion,  ///< A newer SpeedyNote says that changes by this one would do harm
        OldCopy,       ///< Kept for SpeedyNote 1.x, see NotebookUpgrade
        NoPermission,  ///< The folder can't be written to
    };
    /// Why nothing can be changed. It can be saved at another place, which makes a
    /// notebook that can be changed (not with NewerVersion).
    ReadOnly readOnly() const { return m_readOnly; }
    bool isReadOnly() const { return m_readOnly != ReadOnly::No; }
    
    // ===== Upgrade to format 4 (see NotebookUpgrade) =====
    
    /// It is in the format of 1.x. The next save changes that.
    bool isOldFormat() const { return m_oldFormat; }
    /// Before the next save, a copy for 1.x has to be made.
    bool needsOldCopy() const { return m_oldFormat && !m_oldCopy.done() && !m_upgradeWithoutCopy; }
    /// Makes the copy, unless there is one. saveBundle() does it if nobody else did,
    /// and changes nothing without it.
    bool makeOldCopy(NotebookUpgrade::Progress* progress = nullptr);
    /// How that went, also after the upgrade.
    const NotebookUpgrade::Result& oldCopy() const { return m_oldCopy; }
    /// The user doesn't want one, or there is no space for it.
    void setUpgradeWithoutCopy() { m_upgradeWithoutCopy = true; }
    /// Writes what has changed, but leaves the notebook as it is: if the app doesn't
    /// come back, it is recovered like after a crash. For when nobody can be asked.
    bool saveWithoutUpgrade();
    
    /// document.json was found next to notebook.json and got this name. Empty if not.
    QString setAsideFile() const { return m_setAsideFile; }
    
    /**
     * @brief Clear the modified flag.
     * Call after saving.
     */
    void clearModified() { modified = false; }
    
    /**
     * @brief Get a display title for the document.
     * @return The name if set, otherwise "Untitled" (translated).
     */
    QString displayName() const { 
        return name.isEmpty() 
            ? QCoreApplication::translate("Document", "Untitled") 
            : name; 
    }
    
    /**
     * @brief Check if this is an edgeless (infinite canvas) document.
     */
    bool isEdgeless() const { return mode == Mode::Edgeless; }
    
    /**
     * @brief Check if this is a paged document.
     */
    bool isPaged() const { return mode == Mode::Paged; }
    
    // =========================================================================
    // Edgeless Tile Management (Phase E1)
    // =========================================================================
    
    /// Fixed tile size for edgeless mode (1024x1024 pixels)
    static constexpr int EDGELESS_TILE_SIZE = 1024;
    
    /// Type alias for tile coordinate
    using TileCoord = std::pair<int,int>;
    
    /**
     * @brief Get the tile coordinate for a document point.
     * @param docPt Point in document coordinates.
     * @return Tile coordinate (tx, ty).
     */
    TileCoord tileCoordForPoint(QPointF docPt) const;
    
    /**
     * @brief Get a tile by coordinate (does not create if missing).
     * @param tx Tile X coordinate.
     * @param ty Tile Y coordinate.
     * @return Pointer to tile, or nullptr if tile doesn't exist.
     */
    Page* getTile(int tx, int ty) const;
    
    /**
     * @brief Get or create a tile at the given coordinate.
     * @param tx Tile X coordinate.
     * @param ty Tile Y coordinate.
     * @return Pointer to the tile (never nullptr).
     */
    Page* getOrCreateTile(int tx, int ty);
    
    /**
     * @brief Get all tiles that intersect a document rectangle.
     * @param docRect Rectangle in document coordinates.
     * @return Vector of tile coordinates.
     */
    QVector<TileCoord> tilesInRect(QRectF docRect) const;
    
    /**
     * @brief Remove a tile if it has no content.
     * @param tx Tile X coordinate.
     * @param ty Tile Y coordinate.
     */
    void removeTileIfEmpty(int tx, int ty);
    
    /**
     * @brief Get the number of tiles in the edgeless canvas.
     * @return Tile count.
     */
    int tileCount() const { return static_cast<int>(m_tiles.size()); }
    
    /**
     * @brief Get count of tiles indexed on disk (for lazy loading).
     * @return Number of tiles in the disk index.
     */
    int tileIndexCount() const { return static_cast<int>(m_tileIndex.size()); }
    
    /**
     * @brief Get all tile coordinates.
     * @return Vector of tile coordinates.
     */
    QVector<TileCoord> allTileCoords() const;
    
    /**
     * @brief Get all tile coordinates currently loaded in memory.
     * @return Vector of tile coordinates that are in m_tiles.
     */
    QVector<TileCoord> allLoadedTileCoords() const;

    /**
     * @brief Get all tile coordinates that exist (union of in-memory and disk index).
     * @return Vector of tile coordinates from both m_tiles and m_tileIndex.
     */
    QVector<TileCoord> allKnownTileCoords() const;

    /**
     * @brief Monotonically-increasing counter bumped on every m_tiles mutation
     * (insert, erase, clear). Used by consumers that cache data derived from
     * the full loaded-tile set (e.g. the Highlighter's OCR-block cache) to
     * cheaply detect when the set has changed without hashing its contents.
     */
    quint64 tileLoadVersion() const { return m_tileLoadVersion; }

    // =========================================================================
    // Objects that reach into other tiles (TileReach)
    // =========================================================================
    
    /**
     * @brief The tiles outside of @p docRect with objects that may be seen in it.
     *
     * Also those that aren't loaded. Tiles that are no further away than
     * TileReach::kMargin are left out: everyone looks at those anyway.
     */
    QVector<TileCoord> tilesReachingInto(const QRectF& docRect) const;
    /// How far the objects of that tile reach into others
    TileReach::Span tileReach(TileCoord coord) const;
    /// Makes tiles from their files as this notebook would now, with its paper and its layers.
    /// Several threads may use it at the same time, while the notebook goes on being changed.
    std::function<std::unique_ptr<Page>(ContainerFile&& file, const QString& bundlePath)> tileMaker() const;
    /// Another number whenever a tile came or went for good, not when one is loaded or let go.
    quint64 tileSetVersion() const { return m_tileSetVersion; }
    /// All tiles together, with what sticks out of them. Empty: there are none.
    QRectF tilesRect() const;
    
    /// Tiles are drawn row by row, which matters for objects that overlap.
    static bool inDrawingOrder(TileCoord a, TileCoord b)
    {
        return std::pair(a.second, a.first) < std::pair(b.second, b.first);
    }
    
    /// Objects of a tile were moved or resized. Not needed with markTileDirty().
    void noteObjectsChanged(TileCoord coord) const { m_reachToUpdate.insert(coord); }
    
    /// False for an older notebook until its files were looked at.
    bool isReachKnown() const { return m_reachKnown; }
    
    // =========================================================================
    // Tile Persistence (Phase E5)
    // =========================================================================
    
    /**
     * @brief Set the bundle path for saving/loading tiles.
     * @param path Path to the .snb directory.
     */
    void setBundlePath(const QString& path);
    // It is moved while it is open. Before that: closes the files of its PDFs until somebody
    // wants to see them again. After setBundlePath(): these PDFs went along (from, to).
    void closePdfs();
    void pdfsMoved(const QHash<QString, QString>& places);
    /// The app has made the copy of this PDF that is next to the notebook: it goes along when
    /// that is deleted (DocumentManager::copiedPdfs). Kept on this device.
    void noteCopiedPdf(const QString& path);
    
    /**
     * @brief Get the bundle path.
     * @return Path to the .snb directory, or empty if not set.
     */
    QString bundlePath() const { return m_bundlePath; }

    /**
     * @brief Get this Document instance's per-session id.
     *
     * Non-persistent, generated on construction and unique across the app's
     * lifetime. Used to tag OCR requests so asynchronous results can be
     * routed back to exactly the Document that queued them (and dropped if
     * that Document has been closed in the meantime). Not stored on disk.
     */
    QString sessionId() const { return m_sessionId; }
    
    /**
     * @brief Get the path to the assets directory.
     * @return Full path to assets/, or empty if bundle path not set.
     * 
     * Phase M.1: Base path for all document assets (images, notes, etc.).
     */
    QString assetsPath() const { 
        return m_bundlePath.isEmpty() ? QString() : m_bundlePath + "/assets"; 
    }
    
    /**
     * @brief Get the path to the assets/images directory.
     * @return Full path to assets/images, or empty if bundle path not set.
     * 
     * Phase O1.6: Used for storing image files with hash-based names.
     * ImageObjects store just the filename, and this path is used
     * to resolve the full path when loading/saving.
     */
    QString assetsImagePath() const { 
        return m_bundlePath.isEmpty() ? QString() : m_bundlePath + "/assets/images"; 
    }
    
    /**
     * @brief Get the path to the assets/notes directory.
     * Creates the directory if it doesn't exist.
     * @return Full path to assets/notes/, or empty if bundle path not set.
     * 
     * Phase M.1: Used for storing markdown note files.
     */
    QString notesPath() const;
    
    /**
     * @brief Takes in a file that an object, coming from elsewhere, uses.
     * @param file As in BundleAssets. If there is one of that name, it is the same.
     * @param source Where to copy it from, unless @p data is what is in it.
     * @return False if it couldn't be read or written.
     * 
     * A notebook without a folder keeps it in memory until it is saved.
     */
    bool takeAsset(const QString& file, const QString& source,
                   const std::optional<QByteArray>& data = {});
    
    /// Writes a linked note into the notebook. False if it can't be written. Without a
    /// folder for it yet, it is kept in memory until the notebook is saved.
    bool saveNote(const MarkdownNote& note);
    /// All of its file. Null if there is none.
    QByteArray noteData(const QString& noteId) const;
    /// Invalid if there is none.
    MarkdownNote note(const QString& noteId) const;
    
    /**
     * @brief Delete a markdown note file from the notes directory.
     * @param noteId The note UUID (filename without .md extension).
     * @return true if deleted or file didn't exist, false on error.
     * 
     * Phase M.1: Used for cascade delete when clearing LinkSlots or deleting LinkObjects.
     */
    bool deleteNoteFile(const QString& noteId);

    // ========================================================================
    // What is on which page or tile (see NotebookIndex)
    // ========================================================================
    // The answers cover the whole notebook without loading any of it: what is in
    // memory is looked at, the rest is in the index. That is brought up to date in
    // the background after opening (IndexReader). Until then, the answers are
    // without the pages and tiles that aren't loaded.

    /// Every link with at least one markdown note, by page or tile.
    QVector<LinkOutlineEntry> enumerateLinkOutline() const;

    /// Whether a card is pinned beside any page.
    bool hasPinnedCards() const;

    /// For the scroll bar: the topmost link of each page that has any the user put
    /// something into. Empty for edgeless notebooks.
    struct PageLinkMarker {
        int pageIndex = -1;
        qreal localY = 0.0;   ///< On the page
        QColor color;         ///< As it is stored, perhaps the default gray
        QString description;
    };
    QVector<PageLinkMarker> pageLinkMarkers() const;

    bool isIndexReady() const { return m_indexReady; }
    /// To be run on another thread, and then handed to takeIndex().
    IndexCheck indexCheck() const;
    /// @return true if there is something new in it.
    bool takeIndex(const IndexCheck& check);
    /// All at once, for those who can wait.
    void readIndex();

    /**
     * @brief Save all unsaved ImageObjects to the assets folder.
     * @param bundlePath Path to the bundle directory.
     * @return Number of images saved, or -1 if any asset failed.
     * 
     * Phase O2: Called during saveBundle() to ensure all images are persisted.
     * ImageObjects with empty imagePath but valid cachedPixmap are saved.
     */
    int saveUnsavedImages(const QString& bundlePath);

    /**
     * @brief Persist a fresh image without blocking the GUI thread.
     *
     * File imports write their retained original bytes. Clipboard images pass
     * an immutable QImage which the worker encodes once as lossless PNG.
     */
    bool enqueueImageAssetWrite(ImageObject* imageObject, const QImage& sourceImage);

    /**
     * @brief Wait for all pending image writes and publish their results.
     *
     * Called at every page/tile/bundle persistence and cleanup boundary.
     */
    bool flushPendingImageWrites();
    
    /**
     * @brief Deletes images that nothing in the notebook uses any more.
     *
     * Only before the document is closed, with everything saved: undo may bring
     * back what uses them.
     */
    void cleanupOrphanedAssets();
    /// The same without waiting for it (IndexWork), and only if there may be any.
    /// Also keeps the index on this device.
    void cleanUpInBackground();
    
    // =========================================================================
    // OCR Sidecar File I/O (Phase 1A)
    // =========================================================================
    
    /**
     * @brief Save OCR data for a page to its .ocr.json sidecar file.
     * @param uuid Page UUID.
     * @param page Page with OCR data to save.
     * @return True if saved (or cleaned up empty file).
     */
    bool savePageOcr(const QString& uuid, const Page* page);
    
    /**
     * @brief Save OCR data for an edgeless tile to its .ocr.json sidecar file.
     * @param coord Tile coordinate.
     * @return True if saved.
     */
    bool saveTileOcr(TileCoord coord);
    
    /**
     * @brief Set a page's or tile's OCR data from its parsed sidecar file.
     * @param root The sidecar's JSON; empty leaves the page as it is.
     */
    static void applyOcrSidecar(Page* page, const QJsonObject& root);
    
    /**
     * @brief Create OcrTextObjects on a page from its ocrTextBlocks.
     * Called after applyOcrSidecar to materialize the derived cache.
     * Objects are created with visible = false (Show Text defaults to OFF).
     */
    void materializeOcrTextObjects(Page* page) const;
    
    /**
     * @brief Load OCR text blocks from any .ocr.json file path (for disk-based search).
     * @param ocrJsonPath Full path to the .ocr.json file.
     * @return Parsed text blocks, or empty vector on error.
     */
    static QVector<OcrTextBlock> loadOcrBlocksFromFile(const QString& ocrJsonPath);

    /**
     * @brief Resolve the OCR recognizer this document should use.
     * @return ocrLanguage when set, otherwise the global "ocrLanguage" setting.
     */
    QString resolveOcrLanguage() const;

    /**
     * @brief Resolve whether CJK grid-cell mode applies to this document.
     *
     * Takes ocrCjkGridModeOverride when set, otherwise the global
     * "ocrCjkGridMode" setting, and then gates the result on the resolved
     * recognizer actually being a CJK one. Callers still have to check that
     * snapping is on and the background is a grid.
     */
    bool resolveOcrCjkGridMode() const;

    /**
     * @brief Whether an OCR language tag names a CJK recognizer.
     *
     * Backends report languages in different shapes: ML Kit uses BCP-47 tags
     * ("zh-Hani-CN", "ja"), while Windows Ink reports the localized display
     * name of the recognizer ("Microsoft 中文（简体）手写识别器"). Both are
     * matched. An empty or "auto" tag counts as CJK so the caller's own
     * enable flag stays authoritative for system-default languages.
     */
    static bool isCjkOcrLanguage(const QString& lang);

    void setOcrTextVisible(bool visible) { m_ocrTextVisible = visible; }
    bool ocrTextVisible() const { return m_ocrTextVisible; }
    /// What its views darken, for text that is made for a page
    void setDarkMode(DarkMode mode) { m_darkMode = mode; }
    /// Ink that can be read on this page is light as it is stored.
    bool isInkForDark(const Page& page) const
    {
        const PaperLook look = PaperLook::of(page, m_darkMode);
        return look.dark && !look.turned;
    }
    void setOcrShowConfidence(bool show) { m_ocrShowConfidence = show; }
    bool ocrShowConfidence() const { return m_ocrShowConfidence; }

    /**
     * @brief Check if lazy loading from disk is enabled.
     */
    bool isLazyLoadEnabled() const { return m_lazyLoadEnabled; }
    
    /**
     * @brief Save a single tile to disk.
     * @param coord Tile coordinate to save.
     * @return True if saved successfully.
     */
    bool saveTile(TileCoord coord);
    
    /**
     * @brief Load a single tile from disk into memory.
     * @param coord Tile coordinate to load.
     * @return True if loaded successfully.
     */
    bool loadTileFromDisk(TileCoord coord) const;
    
    /**
     * @brief Mark a tile as dirty (modified since last save).
     * @param coord Tile coordinate.
     * @param onlyInk Strokes were added or removed, and nothing else.
     */
    void markTileDirty(TileCoord coord, bool onlyInk = false);
    
    /**
     * @brief Check if a tile is dirty.
     * @param coord Tile coordinate.
     * @return True if tile has unsaved changes.
     */
    bool isTileDirty(TileCoord coord) const { return m_dirtyTiles.count(coord) > 0; }
    
    /**
     * @brief Evict a tile from memory (save if dirty first).
     * @param coord Tile coordinate to evict.
     * 
     * The tile coord remains in m_tileIndex so it can be reloaded later.
     * Nothing happens as long as a view needs it (DocumentListener).
     */
    void evictTile(TileCoord coord);
    
    /**
     * @brief Check if a tile is currently loaded in memory.
     * @param coord Tile coordinate.
     */
    bool isTileLoaded(TileCoord coord) const { return m_tiles.find(coord) != m_tiles.end(); }
    
    /**
     * @brief Check if a tile exists on disk.
     * @param coord Tile coordinate.
     */
    bool tileExistsOnDisk(TileCoord coord) const { return m_tileIndex.count(coord) > 0; }
    
    // Phase 5.6.5: syncTileLayerStructure() removed - layer structure now comes from manifest
    
    /**
     * @brief Save the entire document as a bundle.
     * @param path Path to the .snb directory.
     * @param finalize When true, materialize non-primary imported PDF sources into
     *        bundled mini-PDFs (Plan B2) before writing the manifest, so the bundle
     *        becomes self-contained. Only used on document close and .snbx export;
     *        ordinary saves/autosaves pass false to avoid grafting churn.
     * @return True if saved successfully.
     */
    bool saveBundle(const QString& path, bool finalize = false);
    
    // ===== Saving while the user goes on =====
    
    enum class SaveProblem {
        None,
        NoSpace,
        FolderGone,    ///< Deleted or moved, or its drive isn't there
        NoPermission,
        NoOldCopy,     ///< The copy for 1.x could not be made, see oldCopy()
        Other,
    };
    /// Whether startSaving() would do something. No, if a save is still going on or
    /// images are just being written.
    bool canStartSaving();
    /**
     * @brief Saves on another thread.
     * @param path Where the notebook is, or is to be if it has no folder yet.
     * @return When this is finished, call finishSaving(). Not valid if it didn't start;
     *         then saveProblem() tells why.
     *
     * It saves what is there now. Changes from then on are for the next save.
     */
    QFuture<void> startSaving(const QString& path);
    bool isSaving() const { return m_saving != nullptr; }
    /// Waits for it if need be. False if it failed: then all of it is unsaved again.
    bool finishSaving();
    /// Of the last save.
    SaveProblem saveProblem() const { return m_saveProblem; }
    /// It failed as the disk was full, but then old versions were deleted (StorageCare).
    /// It may work now.
    bool madeRoom() const { return m_madeRoom; }
    /// Unloads what had to wait for a save, unless somebody needs it again.
    void evictWaiting();
    
    /// How many files somebody else had changed since they were read here, and which a
    /// save replaced. What they had is in the history (Kind::Elsewhere).
    int changedElsewhere() const { return m_changedElsewhere; }
    void forgetChangedElsewhere() { m_changedElsewhere = 0; }
    
    /// When it was read from its folder, ms since 1970. See NotebookHistory::Before.
    qint64 openedAt() const { return m_openedAt; }
    
    /**
     * @brief Load a document from a bundle (tiles lazy-loaded).
     * @param path Path to the .snb directory.
     * @param error Gets a text for the user.
     * @return Loaded document, or nullptr on error.
     */
    static std::unique_ptr<Document> loadBundle(const QString& path, QString* error = nullptr);
    
    /**
     * @brief Keeps where the user is, and where the PDFs are, on this device.
     *
     * Not a change to the notebook (see DeviceStore). saveBundle() does it too.
     */
    bool saveView();
    
    /// In the temporary folder until the user saves it. Nothing is kept about it.
    void setTemporary(bool temporary) { m_temporary = temporary; }
    
#ifdef SPEEDYNOTE_DEBUG
    /// Tests compare the main file with the document whenever a save leaves it out.
    static inline bool checkMainFile = false;
#endif
    
    /**
     * @brief Makes a copied notebook one of its own.
     * @param path The copy, not open anywhere.
     * @param name Its new name; empty keeps it.
     *
     * Two notebooks with one id are taken for the same: opening one would show
     * the other, and then save it into the wrong folder.
     */
    static bool giveNewId(const QString& path, const QString& name = QString());
    
    /// Copies the notebook at @p path to the new folder @p copy, with its own id.
    static bool duplicate(const QString& path, const QString& copy, const QString& name);

    /// Changes the name of a notebook that is not open. Its folder keeps its own.
    static bool rename(const QString& path, const QString& name);
    
    /// Where the PDFs are that it uses, by their id: writes the way there from its folder. The
    /// notebook isn't open, and keeps its format. True also if there was nothing to change.
    static bool setPdfPlaces(const QString& path, const QHash<QString, QString>& pdfs);
    /// The colours the user gave it, see marks. False for a notebook in the old format, which
    /// has no place for them.
    static bool setMarks(const QString& path, const QList<int>& marks);
    
    /**
     * @brief Peek at a bundle's document ID without fully loading it.
     * @param path Path to the .snb directory.
     * @return Document ID (UUID), or empty string on error.
     * 
     * This is a lightweight operation that only reads the manifest file
     * to extract the document ID. Used for duplicate detection before
     * loading a full document.
     */
    static QString peekBundleId(const QString& path);
    
    /**
     * @brief Check if there are any unsaved tile changes.
     */
    bool hasUnsavedTileChanges() const { return !m_dirtyTiles.empty(); }
    
    // =========================================================================
    // Edgeless Layer Manifest (Phase 5.6)
    // =========================================================================
    
    /**
     * @brief Get the number of layers in the edgeless manifest.
     * @return Layer count. Note: createNew() and loadBundle() ensure >= 1.
     */
    int edgelessLayerCount() const { return static_cast<int>(m_edgelessLayers.size()); }
    
    /**
     * @brief Get a layer definition by index.
     * @param index 0-based layer index.
     * @return Pointer to layer definition, or nullptr if out of range.
     */
    const LayerDefinition* edgelessLayerDef(int index) const;
    
    /**
     * @brief Get layer ID by index.
     * @param index 0-based layer index.
     * @return Layer ID, or empty string if out of range.
     */
    QString edgelessLayerId(int index) const;
    
    /**
     * @brief Add a new layer to the edgeless manifest.
     * @param name Layer name.
     * @return Index of the new layer.
     * 
     * Marks manifest as dirty. Does NOT touch any tiles.
     */
    int addEdgelessLayer(const QString& name);
    
    /**
     * @brief Remove a layer from the edgeless manifest.
     * @param index 0-based layer index.
     * @return True if removed, false if invalid index or only one layer remains.
     * 
     * This operation loads ALL evicted tiles from disk to ensure strokes
     * on the removed layer are properly deleted everywhere. This may be slow
     * if many tiles are evicted.
     */
    bool removeEdgelessLayer(int index);
    
    /**
     * @brief Move a layer in the edgeless manifest.
     * @param from Source index.
     * @param to Destination index.
     * @return True if moved, false if indices invalid.
     * 
     * Marks manifest as dirty. Does NOT touch any tiles.
     */
    bool moveEdgelessLayer(int from, int to);
    
    /**
     * @brief Phase 5.4: Merge multiple layers into one.
     * @param targetIndex The layer that will receive all strokes.
     * @param sourceIndices The layers to merge into target (will be removed).
     * @return True if merge succeeded.
     * 
     * For each loaded tile:
     * 1. Collects strokes from source layers
     * 2. Adds them to target layer
     * 3. Removes source layers from tile
     * Then removes source layers from manifest.
     */
    bool mergeEdgelessLayers(int targetIndex, const QVector<int>& sourceIndices);
    
    /**
     * @brief Phase 5.5: Duplicate a layer with all its strokes.
     * @param index The layer to duplicate.
     * @return Index of the new layer, or -1 on failure.
     * 
     * Creates a copy of the layer with name "OriginalName Copy".
     * All strokes are deep-copied with new UUIDs.
     * New layer is inserted above the original (at index + 1).
     */
    int duplicateEdgelessLayer(int index);
    
    /**
     * @brief Set layer visibility in the edgeless manifest.
     * @param index 0-based layer index.
     * @param visible New visibility state.
     * 
     * Marks manifest as dirty. Does NOT touch any tiles.
     */
    void setEdgelessLayerVisible(int index, bool visible);
    
    /**
     * @brief Set layer name in the edgeless manifest.
     * @param index 0-based layer index.
     * @param name New layer name.
     * 
     * Marks manifest as dirty. Does NOT touch any tiles.
     */
    void setEdgelessLayerName(int index, const QString& name);
    
    /**
     * @brief Set layer opacity in the edgeless manifest.
     * @param index 0-based layer index.
     * @param opacity New opacity (0.0 to 1.0).
     * 
     * Marks manifest as dirty. Does NOT touch any tiles.
     */
    void setEdgelessLayerOpacity(int index, qreal opacity);
    
    /**
     * @brief Set layer locked state in the edgeless manifest.
     * @param index 0-based layer index.
     * @param locked New locked state.
     * 
     * Marks manifest as dirty. Does NOT touch any tiles.
     */
    void setEdgelessLayerLocked(int index, bool locked);
    
    /**
     * @brief Get the active layer index for edgeless mode.
     * @return 0-based layer index.
     */
    int edgelessActiveLayerIndex() const { return m_edgelessActiveLayerIndex; }
    
    /**
     * @brief Set the active layer index for edgeless mode.
     * @param index 0-based layer index.
     * 
     * Marks manifest as dirty if changed.
     */
    void setEdgelessActiveLayerIndex(int index);
    
    /**
     * @brief Get all layer definitions (read-only).
     * @return Const reference to the layer definitions vector.
     */
    const std::vector<LayerDefinition>& edgelessLayers() const { return m_edgelessLayers; }
    
    // ===== Edgeless Position History (Phase 4) =====
    
    /**
     * @brief Get the last viewport position for edgeless mode.
     * @return Document coordinates of the last viewport center.
     */
    QPointF edgelessLastPosition() const { return m_edgelessLastPosition; }
    
    /**
     * @brief Set the last viewport position for edgeless mode.
     * @param pos Document coordinates of the viewport center.
     */
    void setEdgelessLastPosition(const QPointF& pos) { m_edgelessLastPosition = pos; }
    
    /**
     * @brief Get the position history stack for edgeless mode.
     * @return Vector of document coordinates (most recent last).
     */
    const QVector<QPointF>& edgelessPositionHistory() const { return m_edgelessPositionHistory; }
    
    /**
     * @brief Set the position history stack for edgeless mode.
     * @param history Vector of document coordinates.
     */
    void setEdgelessPositionHistory(const QVector<QPointF>& history) { m_edgelessPositionHistory = history; }
    
    // =========================================================================
    // PDF Reference Management (Task 1.2.4)
    // =========================================================================
    
    /**
     * @brief Check if this document has a PDF reference (path set).
     * @return True if the primary source has a path, even if not currently loaded.
     */
    bool hasPdfReference() const { const PdfSource* s = primarySource(); return s && !s->path.isEmpty(); }

    /**
     * @brief Whether the document references any PDF source at all (primary or
     *        imported). True for import-only documents that have no primary PDF.
     * @return True if at least one PDF source is registered.
     */
    bool hasAnyPdfSource() const { return !m_pdfSources.empty(); }
    
    /**
     * @brief Check if the primary PDF is currently loaded and valid.
     * @return True if the primary provider is valid and loaded.
     */
    bool isPdfLoaded() const { const PdfProvider* p = primaryProvider(); return p && p->isValid(); }
    
    /**
     * @brief Check if the PDF file exists at the referenced path.
     * @return True if the file exists on disk.
     */
    bool pdfFileExists() const;
    
    /**
     * @brief Get the path to the referenced PDF file.
     * @return The PDF path, or empty string if no PDF is referenced.
     */
    QString pdfPath() const { const PdfSource* s = primarySource(); return s ? s->path : QString(); }
    
    /**
     * @brief Get the relative path to the PDF file.
     * @return Relative path (from the notebook's folder), or empty if not set.
     * 
     * Phase SHARE: Used for portable .snbx packages. When importing, if the
     * absolute path fails, the relative path is tried. Relative paths are
     * calculated from the notebook's folder.
     */
    QString pdfRelativePath() const { const PdfSource* s = primarySource(); return s ? s->relativePath : QString(); }
    
    /**
     * @brief Set the relative path to the primary PDF file.
     * @param path Relative path from the notebook's folder.
     */
    void setPdfRelativePath(const QString& path) { if (PdfSource* s = primarySource()) s->relativePath = path; }
    
    /**
     * @brief Get the primary PDF provider for advanced operations.
     * @return Pointer to the provider, or nullptr if not loaded.
     * 
     * Use this for accessing text boxes, links, outline, etc. (primary source).
     */
    const PdfProvider* pdfProvider() const { return primaryProvider(); }
    
    /**
     * @brief Load a PDF file.
     * @param path Path to the PDF file.
     * @return True if loaded successfully.
     * 
     * If a PDF is already loaded, it will be unloaded first.
     * Sets the primary source path even if loading fails so it can be repaired later.
     */
    bool loadPdf(const QString& path);
    
    /**
     * @brief Unload the PDF and clear the reference.
     * 
     * Releases PDF resources but keeps the source metadata for later recovery.
     */
    void unloadPdf();
    
    /**
     * @brief Clear the PDF reference entirely.
     * 
     * Unloads PDF and clears the path. Document becomes a blank notebook.
     */
    void clearPdfReference();
    
    /**
     * @brief Compute SHA-256 hash of first 1MB of a PDF file.
     * @param path Path to the PDF file.
     * @return Hash string in format "sha256:{hex}", or empty string on error.
     * 
     * Used for verifying that a relinked PDF is the same file.
     * Only hashes first 1MB for performance with large files.
     */
    static QString computePdfHash(const QString& path);
    
    /**
     * @brief Get the size of a PDF file.
     * @param path Path to the PDF file.
     * @return File size in bytes, or -1 on error.
     */
    static qint64 getPdfFileSize(const QString& path);
    
    /**
     * @brief Get the stored PDF hash.
     * @return Hash string, or empty if not set (legacy document).
     */
    QString pdfHash() const { const PdfSource* s = primarySource(); return s ? s->hash : QString(); }
    
    /**
     * @brief Get the stored PDF file size.
     * @return File size in bytes, or 0 if not set.
     */
    qint64 pdfSize() const { const PdfSource* s = primarySource(); return s ? s->size : 0; }
    
    /**
     * @brief Verify that a PDF file matches the stored hash.
     * @param path Path to the PDF file to verify.
     * @return True if hash matches or no hash stored (legacy), false if mismatch.
     * 
     * Used when relinking to check if user selected the correct PDF.
     */
    bool verifyPdfHash(const QString& path) const;
    
    /**
     * @brief Render a PDF page to an image.
     * @param pageIndex 0-based page index.
     * @param dpi Rendering DPI (default 96 for screen).
     * @return Rendered image, or null image if not available.
     */
    QImage renderPdfPageToImage(int pageIndex, qreal dpi = 96.0) const;

    /**
     * @brief Render a PDF page from a specific source to an image.
     * @param sourceId Source id (empty = primary source).
     * @param pageIndex 0-based page index within that source.
     * @param dpi Rendering DPI (default 96 for screen).
     * @return Rendered image, or null image if the source is not available.
     */
    QImage renderPdfPageToImage(const QString& sourceId, int pageIndex, qreal dpi = 96.0) const;
    
    /**
     * @brief Render a PDF page to a pixmap.
     * @param pageIndex 0-based page index.
     * @param dpi Rendering DPI (default 96 for screen).
     * @return Rendered pixmap, or null pixmap if not available.
     */
    QPixmap renderPdfPageToPixmap(int pageIndex, qreal dpi = 96.0) const;

    /**
     * @brief Get bounding rectangles of raster images on a PDF page.
     * @param pageIndex 0-based page index.
     * @param dpi Resolution (rects are in pixel coords at this DPI).
     * @return List of image bounding rects, empty if no PDF or no images.
     */
    QVector<QRect> pdfImageRegions(int pageIndex, qreal dpi = 96.0) const;

    /**
     * @brief Get bounding rectangles of raster images on a PDF page (source-aware).
     * @param sourceId Source id (empty = primary source).
     */
    QVector<QRect> pdfImageRegions(const QString& sourceId, int pageIndex, qreal dpi = 96.0) const;

    /**
     * @brief Shrink every open PDF provider's internal resource cache to free memory.
     */
    void trimPdfStore() const;

    /**
     * @brief Get the number of pages in the primary PDF.
     * @return Page count, or 0 if no PDF is loaded.
     */
    int pdfPageCount() const;

    /**
     * @brief Get the number of pages in a specific source's PDF.
     * @param sourceId Source id (empty = primary source).
     */
    int pdfPageCount(const QString& sourceId) const;
    
    /**
     * @brief Get the size of a primary PDF page.
     * @param pageIndex 0-based page index.
     * @return Page size in PDF points (72 dpi), or invalid size if not available.
     */
    QSizeF pdfPageSize(int pageIndex) const;

    /**
     * @brief Get the size of a PDF page from a specific source.
     * @param sourceId Source id (empty = primary source).
     */
    QSizeF pdfPageSize(const QString& sourceId, int pageIndex) const;

    // =========================================================================
    // Multi-Source Registry (cross-document page transfer foundation)
    // =========================================================================

    /**
     * @brief All PDF sources (index 0 is the primary). Read-only view.
     */
    const std::vector<PdfSource>& pdfSources() const { return m_pdfSources; }

    /**
     * @brief Number of registered PDF sources.
     */
    int pdfSourceCount() const { return static_cast<int>(m_pdfSources.size()); }

    /**
     * @brief Probe every PDF source and return its current runtime health.
     *
     * Candidate selection is shared with providerForSource(): a matching external
     * absolute path, then a matching bundle-relative full PDF, then the bundled
     * mini-PDF fallback. Providers are opened while probing so corrupt files are
     * distinguished from merely missing files.
     */
    QVector<PdfSourceHealth> pdfSourceHealthSnapshot() const;

    /**
     * @brief Number of notebook pages backed by a source.
     * @param sourceId Empty for the primary source.
     */
    int notebookPageCountForSource(const QString& sourceId) const;

    /**
     * @brief Highest original PDF page number any page references for a source.
     * @param sourceId Empty for the primary source.
     * @return -1 when no page references the source.
     *
     * Used to sanity-check a candidate whose identity is unknown: every
     * referenced page must exist in it.
     */
    int maxReferencedOriginalPage(const QString& sourceId) const;

    /**
     * @brief What a candidate file is, relative to a source's stored identity.
     *
     * Separated from locateSource() so callers can explain a refusal instead of
     * reporting one undifferentiated failure.
     */
    struct SourceCandidateProbe {
        enum class Result {
            Match,          ///< Identity matches, or the source is hashless
            Mismatch,       ///< Opens fine as a PDF but is not the stored file
            Unreadable,     ///< Cannot be hashed or cannot be opened as a PDF
            InvalidTarget   ///< No such source, empty path, or no PDF backend
        };
        Result result = Result::InvalidTarget;
        QString hash;        ///< Candidate's fingerprint (empty when unreadable)
        qint64 size = 0;     ///< Candidate's size in bytes
        int pageCount = 0;   ///< Candidate's page count
    };

    /**
     * @brief Inspect a candidate file without changing anything.
     * @param sourceId Empty for the primary source.
     */
    SourceCandidateProbe probeSourceCandidate(const QString& sourceId,
                                              const QString& path) const;

    /**
     * @brief Point a source at a different file on disk.
     * @param acceptMismatch Adopt the candidate even when it fails verification,
     *        rewriting the stored hash/size/pageCount to match it.
     *
     * A stored identity is otherwise enforced, and legacy hashless sources
     * establish theirs from the first successfully located file. Overriding is
     * the only way to re-anchor a source whose file has been rewritten, since
     * verification alone can never accept the new bytes.
     */
    bool locateSource(const QString& sourceId, const QString& newPath,
                      bool acceptMismatch = false);

    /**
     * @brief Clear cached runtime resolution so the next health query retries a source.
     * @param sourceId Empty for the primary source.
     */
    void retryPdfSource(const QString& sourceId) const;

    /**
     * @brief Look up a source by id. Empty id resolves to the primary.
     * @return Pointer into m_pdfSources, or nullptr if not found.
     */
    const PdfSource* pdfSourceById(const QString& sourceId) const;
    PdfSource* pdfSourceById(const QString& sourceId);

    /**
     * @brief Resolve the (lazily opened) provider for a source.
     * @param sourceId Source id (empty = primary source).
     * @return Provider pointer, or nullptr if the source file is unavailable.
     *
     * The primary provider is opened eagerly on load; non-primary providers are
     * opened on first request and cached. A missing file marks the source for relink.
     */
    PdfProvider* providerForSource(const QString& sourceId) const;

    /**
     * @brief Absolute path used to open a source (bundled file path when bundled).
     * @param sourceId Source id (empty = primary source).
     */
    QString pdfPathForSource(const QString& sourceId) const;

    /**
     * @brief Register a PDF source, deduping by identity (hash + size).
     * @return The id of the existing (deduped) or newly created source.
     *
     * If a source with a matching non-empty hash and size already exists, its id is
     * returned and no new source is added. Otherwise a new source with a fresh UUID
     * is appended.
     *
     * @param pageCount Page count of the original file, or 0 when unknown.
     */
    QString registerSource(const QString& path, const QString& hash, qint64 size,
                           bool bundled = false, int pageCount = 0);

    /**
     * @brief Ids of sources not referenced by any page (candidates for cleanup).
     *
     * Used by later plans (page delete / save cleanup). Provided here so the
     * registry API is complete.
     */
    QStringList unreferencedSourceIds() const;

    /**
     * @brief Keep a source alive for this session while undo/redo snapshots refer to it.
     *
     * The retention is runtime-only. A later session, which has no matching undo
     * history, can prune the source normally.
     */
    void retainPdfSourceForUndo(const QString& sourceId);

    /**
     * @brief Drop PDF sources no page references anymore (Plan A2 / Q7.2).
     * @return The bundled PDFs of the removed sources, relative to the bundle.
     *         To be deleted once the save that no longer lists them is complete.
     *
     * Removes each source returned by unreferencedSourceIds() from the registry
     * and closes its cached provider. When the primary becomes unreferenced and
     * is dropped, the legacy top-level pdf_path/pdf_hash/pdf_size mirror clears
     * automatically on the next toJson() (it mirrors the surviving primary, or
     * writes an empty path when no source remains). Called during saveBundle().
     */
    QStringList pruneUnreferencedSources();

    /**
     * @brief Translate a page's ORIGINAL PDF page number to the index its provider
     *        actually uses (Plan B2).
     * @param sourceId Source id (empty = primary).
     * @param originalPage 0-based page number in the ORIGINAL full PDF.
     * @return For a bundled source, the mini-PDF page index from pageMap (or -1 if
     *         the original page is not present in the mini-PDF). For a non-bundled
     *         source (including the always-external primary), originalPage unchanged.
     *
     * Bundled mini-PDFs contain only the referenced pages, remapped to a compact
     * index, while pages keep storing their original page number; every provider
     * access must route the index through this helper.
     */
    int resolveSourcePageIndex(const QString& sourceId, int originalPage) const;
    /// The same for whoever has just called pdfPathForSource(), and asks for many pages:
    /// the file isn't looked at again for each.
    int sourcePageIndexInFile(const QString& sourceId, int originalPage) const;

    /**
     * @brief Whether any non-primary source has referenced pages not yet bundled.
     * @return True only when materialization is possible (MuPDF export available,
     *         bundle path set) and there is un-bundled imported PDF content.
     *
     * Used to gate the finalize-on-close / finalize-on-export hooks so ordinary
     * documents pay no cost.
     */
    bool needsMaterialization() const;

    /**
     * @brief Graft referenced pages of each non-primary source into a bundled
     *        mini-PDF inside this bundle, marking those sources bundled (Plan B2).
     * @param errorOut Optional: set to a message if a source failed to materialize.
     * @return Number of sources materialized/updated.
     *
     * Incremental: only pages missing from a source's pageMap are appended, and a
     * source with nothing new is skipped. The primary source is never materialized
     * (it stays external/full, Q12.4). Requires a non-empty bundle path; callers
     * invoke this from saveBundle(path, finalize=true).
     */
    int materializeSources(QString* errorOut = nullptr);
    
    /**
     * @brief Find the notebook page index for a given PDF page.
     * @param pdfPageIndex 0-based PDF page index.
     * @return Notebook page index (position in page order), or -1 if not found.
     * 
     * This is useful for PDF text search: the search engine operates in PDF page space,
     * but navigation requires notebook page indices. When pages are inserted between
     * PDF pages, the notebook page index differs from the PDF page index.
     * 
     * Example:
     * - PDF has pages 0, 1, 2, 3
     * - User inserts a blank page after page 1
     * - Notebook pages: [pdf 0], [pdf 1], [blank], [pdf 2], [pdf 3]
     * - notebookPageIndexForPdfPage(2) returns 3 (not 2)
     */
    int notebookPageIndexForPdfPage(int pdfPageIndex) const;
    
    /**
     * @brief Get the PDF page index for a given notebook page.
     * @param notebookPageIndex 0-based notebook page index (position in page order).
     * @return PDF page index, or -1 if the page is not a PDF page.
     * 
     * This is the reverse of notebookPageIndexForPdfPage(). Used for outline
     * highlighting: when the user scrolls to a notebook page, we need to find
     * which PDF page it corresponds to for highlighting the correct outline item.
     * 
     * Example:
     * - Notebook pages: [pdf 0], [pdf 1], [blank], [pdf 2], [pdf 3]
     * - pdfPageIndexForNotebookPage(3) returns 2
     * - pdfPageIndexForNotebookPage(2) returns -1 (blank page, not PDF)
     */
    int pdfPageIndexForNotebookPage(int notebookPageIndex) const;

    /**
     * @brief Resolve a notebook page to its PDF source id and PDF page number.
     * @param notebookPageIndex 0-based notebook page index.
     * @param outSourceId Set to the page's PDF source id (empty = primary source).
     * @param outPdfPage Set to the 0-based PDF page number within that source.
     * @return True if the page is PDF-backed, false otherwise.
     *
     * Unlike pdfPageIndexForNotebookPage(), this resolves against ANY source (not
     * just primary), reading the live Page fields so it stays correct for pages
     * imported at runtime. Used by multi-source export and search.
     */
    bool pdfBindingForNotebookPage(int notebookPageIndex, QString& outSourceId, int& outPdfPage) const;

    /**
     * @brief Like pdfBindingForNotebookPage(), but never loads the page.
     *
     * A page in memory answers from its live fields; any other page from the
     * manifest maps (the same ones loading a pristine PDF page reads). Use it
     * to walk every page of a large notebook (search snapshots) without
     * loading each page, and its images, from disk.
     */
    bool pdfBindingWithoutLoading(int notebookPageIndex, QString& outSourceId, int& outPdfPage) const;

    /**
     * @brief Find the notebook page displaying a given source's original PDF page.
     * @param sourceId PDF source id (empty = primary source).
     * @param originalPage 0-based ORIGINAL page number within that source's PDF.
     * @return Notebook page index, or -1 if no page in this document shows it.
     *
     * Source-aware reverse lookup used for internal PDF-link navigation. Matches by
     * (pdfSourceId, pdfPageNumber) on live pages, so it is correct regardless of page
     * order or when only a subset of a PDF's pages was imported.
     */
    int notebookPageIndexForSourcePage(const QString& sourceId, int originalPage) const;

    /**
     * @brief Convert a provider-document page index back to the source's original page.
     * @param sourceId PDF source id (empty = primary source).
     * @param providerPage Page index in the currently-open provider document.
     * @return Original PDF page number, or -1 if it cannot be resolved.
     *
     * Inverse of resolveSourcePageIndex(). For external/full-file or non-bundled
     * sources the provider index equals the original page. For a bundled mini-PDF
     * (original file absent) it reverse-maps through PdfSource::pageMap. Used to turn
     * a MuPDF link targetPage (provider space) into an original page number.
     */
    int originalPageForProviderIndex(const QString& sourceId, int providerPage) const;

    /**
     * @brief Eagerly open (and cache) providers for every registered PDF source.
     *
     * Call on the main thread before dispatching background search workers so that
     * worker threads only ever read the provider cache (providerForSource() lazily
     * mutates it, which is not safe to race from multiple threads).
     */
    void ensureAllPdfProvidersLoaded() const;

    /**
     * @brief Get the PDF title metadata.
     * @return Title string, or empty if not available.
     */
    QString pdfTitle() const;
    
    /**
     * @brief Get the PDF author metadata.
     * @return Author string, or empty if not available.
     */
    QString pdfAuthor() const;
    
    /**
     * @brief Check if the PDF has an outline (table of contents).
     * @return True if outline is available.
     */
    bool pdfHasOutline() const;
    
    /**
     * @brief Get the PDF outline.
     * @return Vector of outline items, or empty if not available.
     */
    QVector<PdfOutlineItem> pdfOutline() const;

    /**
     * @brief Merged outline across all contributing PDF sources (OUT1).
     * @return One tree with each contributing source's outline as a subtree.
     *
     * For every source in sourceDisplayOrder() that exposes an outline, its
     * native outline is deep-copied with each entry's targetPage converted from
     * provider space to the source's ORIGINAL page (via originalPageForProviderIndex)
     * and tagged with sourceId. Empty subtrees (reaching no page present in this
     * document) are pruned; a source contributing nothing is dropped entirely.
     * When more than one source contributes, each is wrapped under a synthetic,
     * non-navigable root titled by sourceDisplayTitle(); with a single contributor
     * the root is suppressed so single-PDF documents look exactly as before.
     */
    QVector<PdfOutlineItem> aggregatedOutline() const;

    /**
     * @brief Ordered list of PDF source ids for display/accent assignment (OUT1).
     * @return Primary source id first (if a primary exists), then remaining
     *         source ids by first appearance in page order.
     *
     * This is the reusable "document map" seed: the outline panel maps a source's
     * slot to a gray shade and the future scroll bar (SB1) maps the same slot to
     * a color accent, so a source is recognizably the same slot in both.
     */
    QStringList sourceDisplayOrder() const;

    /// Consecutive pages of the same source.
    struct SourceRun {
        int firstPage = 0;
        int lastPage = 0;
        int slot = 0;  ///< See paletteSlotForSource()
    };
    /// In page order, without pages that aren't of a PDF. Empty if there is only one
    /// source.
    QVector<SourceRun> sourceRuns() const;

    /**
     * @brief Palette slot (0-based index in sourceDisplayOrder()) for a source.
     * @param sourceId Source id (empty = primary).
     * @return Slot index, or -1 if the source is unknown.
     */
    int paletteSlotForSource(const QString& sourceId) const;

    /**
     * @brief Human-readable title for a PDF source (OUT1 outline root label).
     * @param sourceId Source id (empty = primary).
     * @return Embedded PDF title, else the file base name, else "Source N".
     */
    QString sourceDisplayTitle(const QString& sourceId) const;
    
    // =========================================================================
    // Page Management (Task 1.2.5)
    // =========================================================================
    
    /**
     * @brief Get the number of pages in the document.
     * @return Page count (always >= 1 after ensureMinimumPages).
     * 
     * Phase O1.7: Returns m_pageOrder.size() in lazy loading mode.
     */
    int pageCount() const { 
        return static_cast<int>(m_pageOrder.size()); 
    }
    
    /**
     * @brief Get a page by index.
     * @param index 0-based page index.
     * @return Pointer to the page, or nullptr if index is out of range.
     */
    Page* page(int index);
    
    /**
     * @brief Get a page by index (const version).
     * @param index 0-based page index.
     * @return Const pointer to the page, or nullptr if index is out of range.
     */
    const Page* page(int index) const;
    
    // ===== Paged Mode Lazy Loading Accessors (Phase O1.7) =====
    
    /**
     * @brief Check if a page is currently loaded in memory.
     * @param index 0-based page index.
     * @return True if page is loaded, false if on disk or invalid index.
     */
    bool isPageLoaded(int index) const;
    
    /**
     * @brief Get indices of all currently loaded pages.
     * @return Vector of page indices that are currently in memory.
     * 
     * PERF: This allows iterating only over loaded pages instead of all pages,
     * avoiding O(n) iterations through potentially thousands of pages.
     */
    QVector<int> loadedPageIndices() const;
    int loadedPageCount() const { return int(m_loadedPages.size()); }
    
    /**
     * @brief Get the UUID of a page by index.
     * @param index 0-based page index.
     * @return Page UUID, or empty string if index is out of range.
     */
    QString pageUuidAt(int index) const;
    
    /**
     * @brief Get the size of a page without loading it.
     * @param index 0-based page index.
     * @return Page size from metadata, or invalid size if not available.
     * 
     * Used for layout calculations without loading full page content.
     */
    QSizeF pageSizeAt(int index) const;
    
    /**
     * @brief Update a page's size and sync the layout metadata.
     * @param index 0-based page index.
     * @param size New page size.
     *
     * Sets both Page::size and the internal metadata used by pageSizeAt()
     * and the viewport layout engine.  Must be called instead of writing
     * to page->size directly whenever the metadata cache must stay in sync
     * (e.g. applying user-configured defaults to the first page).
     */
    void setPageSize(int index, const QSizeF& size);
    
    // ===== UUID→Index Lookup (Phase C.0.2) =====
    
    /**
     * @brief Get page index by UUID.
     * @param uuid Page UUID to look up.
     * @return 0-based page index, or -1 if not found.
     * 
     * Uses cached mapping for O(1) lookups. Cache is rebuilt O(n) only
     * when page order changes (insert/delete/move), not on every lookup.
     * 
     * Phase C.0.2: For LinkObject position links - enables stable cross-references.
     */
    int pageIndexByUuid(const QString& uuid) const;
    
    /**
     * @brief Invalidate the UUID→Index cache.
     * 
     * Call this when page order changes (insert/delete/move).
     * The cache will be rebuilt lazily on next pageIndexByUuid() call.
     */
    void invalidateUuidCache();
    
    /**
     * @brief Load a page from disk into memory.
     * @param index 0-based page index.
     * @return True if loaded successfully.
     * 
     * Only used in lazy loading mode (when m_pageOrder is populated).
     * Loads from pages/{uuid}.json file.
     */
    bool loadPageFromDisk(int index) const;
    
    // ===== Loading in the background (R4 Task 4.1) =====
    
    enum class Adoption {
        Loaded,
        Outdated,  ///< In memory by now, gone, or the bundle was written since: ask again
        Failed,    ///< As the synchronous load would have; see pageReadable()
    };
    
    /// What ContainerFile::read() needs, on any thread.
    ContainerRequest pageRequest(int index) const;
    ContainerRequest tileRequest(TileCoord coord) const;
    
    /**
     * @brief Take in a page or tile read elsewhere.
     *
     * Never replaces content in memory, nor brings back an old state of it:
     * anything edited since the request was in memory, and has either stayed
     * there or was written, which counts.
     */
    Adoption adopt(const ContainerRequest& request, ContainerFile&& file);
    
    /// Whether page() would read a file now. False for loaded pages and for PDF
    /// pages nothing was added to, which are made from the manifest.
    bool pageNeedsFile(int index) const;
    
    // ===== Files that could not be read =====
    
    static constexpr int kUnreadRetryMs = 3000;
    
    enum class Readable {
        Yes,
        Missing,  ///< Listed, but there is no file. A sync program may deliver it.
        No,       ///< Damaged, or in use by another program
    };
    /// What the last attempt to load it came to. Another one is made after a while.
    Readable pageReadable(int index) const;
    Readable tileReadable(TileCoord coord) const;
    
    /// Pages whose files were found but not listed, after a crash. loadBundle()
    /// adds them at the end.
    int recoveredPageCount() const { return m_recoveredPages; }

    /// Puts back the files written since the last save (pages and tiles are also
    /// written when they leave memory). Only for closing without saving: what is
    /// in memory stays as it is.
    void discardUnsaved();
    /// Holds the last saved version of those files until the next save.
    static constexpr const char* kUnsavedFolder = ".unsaved";
    
    /// Whether the page shows a PDF page, without loading it.
    bool isPdfPageAt(int index) const;
    
    /**
     * @brief Save a single page to disk.
     * @param index 0-based page index.
     * @return True if saved successfully.
     * 
     * Saves to pages/{uuid}.json file in the bundle.
     * Clears the page's dirty flag.
     */
    bool savePage(int index);
    
    /**
     * @brief Evict a page from memory (save if dirty first).
     * @param index 0-based page index.
     * 
     * The page UUID remains in m_pageOrder so it can be reloaded later.
     * Use for memory management when pages are no longer visible.
     * Nothing happens as long as a view needs it (DocumentListener).
     */
    void evictPage(int index);
    
    /**
     * @brief Mark a page as dirty (modified since last save).
     * @param index 0-based page index.
     * @param onlyInk Strokes were added or removed, and nothing else.
     */
    void markPageDirty(int index, bool onlyInk = false);
    
    /**
     * @brief Check if a page is dirty.
     * @param index 0-based page index.
     * @return True if page has unsaved changes.
     */
    bool isPageDirty(int index) const;
    
    /**
     * @brief Add a new page at the end of the document.
     * @return Pointer to the newly created page.
     * 
     * The page inherits default settings from the document.
     * Marks the document as modified.
     */
    Page* addPage();
    
    /**
     * @brief Insert a new page at a specific position.
     * @param index Position to insert (0 = beginning).
     * @return Pointer to the newly created page, or nullptr if index invalid.
     * 
     * Existing pages at and after the index are shifted.
     * Marks the document as modified.
     */
    Page* insertPage(int index);
    
    /**
     * @brief Remove a page from the document.
     * @param index 0-based page index.
     * @return True if removed, false if index invalid or only one page remains.
     * 
     * Cannot remove the last page (use ensureMinimumPages constraint).
     * Marks the document as modified.
     */
    bool removePage(int index);

    /**
     * @brief Restore a previously-removed page from a JSON snapshot (Plan A2).
     * @param index Notebook index at which to reinsert the page.
     * @param pageJson A Page::toJson() snapshot captured before removal.
     * @return True if the page was restored.
     *
     * Rebuilds the page via Page::fromJson, reinserts its UUID into page_order
     * at @p index, restores metadata and PDF-source mappings from the page's
     * own fields, cancels any pending on-disk deletion, loads its images, and
     * marks the document modified. Used to undo removePage().
     */
    bool restorePageFromSnapshot(int index, const QJsonObject& pageJson);

    /**
     * @brief Deep-copy pages from another open document into this one (Plan B).
     * @param srcDoc The source document to copy pages from (must differ from this).
     * @param srcPageUuids UUIDs of the source pages to copy, in the desired order.
     * @param destIndex Notebook index at which to insert the copied pages.
     * @return A PageImportResult describing the inserted pages, or an empty
     *         result (insertedPageJson empty) on failure.
     *
     * Each source page is serialized (Page::toJson), its referenced image assets
     * are copied into this document's assets store (content-hash deduped), and its
     * ids are regenerated (new page uuid, layer ids, object ids; stroke ids kept)
     * before insertion via restorePageFromSnapshot. PDF-backed pages copy their
     * (pdfSourceId, pdfPageNumber) verbatim (they render blank until Plan B-pdf
     * registers the source); LinkObject/markdown targets are copied as-is until
     * Plan B-links remaps them.
     */
    PageImportResult importPagesFrom(Document* srcDoc, const QStringList& srcPageUuids, int destIndex);
    
    /**
     * @brief Move a page from one position to another.
     * @param from Source index.
     * @param to Destination index.
     * @return True if moved, false if indices invalid.
     * 
     * Marks the document as modified.
     */
    bool movePage(int from, int to);

    /// All pages in a new order. @p uuids has to name each of them once.
    bool setPageOrder(const QStringList& uuids);
    const QStringList& pageOrder() const { return m_pageOrder; }
    
    /**
     * @brief Get the single page in edgeless mode.
     * @return Pointer to the edgeless page, or nullptr if not in edgeless mode.
     * 
     * In edgeless mode, there is exactly one unbounded page.
     */
    Page* edgelessPage();
    
    /**
     * @brief Get the single page in edgeless mode (const version).
     */
    const Page* edgelessPage() const;
    
    /**
     * @brief Ensure at least one page exists.
     * 
     * If the document has no pages, creates one with default settings.
     * Called automatically by factory methods.
     */
    void ensureMinimumPages();
    
    /**
     * @brief Create pages for all PDF pages.
     * 
     * Creates one document page per PDF page, each configured with
     * BackgroundType::PDF and the appropriate page size.
     * Clears existing pages first.
     */
    void createPagesForPdf();
    
    // =========================================================================
    // Bookmarks (Task 1.2.6)
    // =========================================================================
    
    /**
     * @brief Bookmark info structure for quick access.
     */
    struct Bookmark {
        int pageIndex;      ///< 0-based page index
        QString label;      ///< Bookmark label/title
    };
    
    /**
     * @brief Get all bookmarks in the document.
     * @return Vector of bookmarks sorted by page index.
     */
    QVector<Bookmark> getBookmarks() const;
    
    /**
     * @brief Set a bookmark on a page.
     * @param pageIndex 0-based page index.
     * @param label Bookmark label (optional, defaults to "Bookmark N").
     * 
     * If the page already has a bookmark, updates the label.
     * Marks the document as modified.
     */
    void setBookmark(int pageIndex, const QString& label = QString());
    
    /**
     * @brief Remove a bookmark from a page.
     * @param pageIndex 0-based page index.
     * 
     * No-op if page doesn't have a bookmark.
     * Marks the document as modified if bookmark was removed.
     */
    void removeBookmark(int pageIndex);
    
    /**
     * @brief Check if a page has a bookmark.
     * @param pageIndex 0-based page index.
     * @return True if page has a bookmark.
     */
    bool hasBookmark(int pageIndex) const;
    
    /**
     * @brief Get the bookmark label for a page.
     * @param pageIndex 0-based page index.
     * @return Bookmark label, or empty string if no bookmark.
     */
    QString bookmarkLabel(int pageIndex) const;
    
    /**
     * @brief Find the next bookmarked page after a given page.
     * @param fromPage 0-based page index to search from (exclusive).
     * @return Page index of next bookmark, or -1 if none found.
     * 
     * Wraps around to the beginning if no bookmark found after fromPage.
     */
    int nextBookmark(int fromPage) const;
    
    /**
     * @brief Find the previous bookmarked page before a given page.
     * @param fromPage 0-based page index to search from (exclusive).
     * @return Page index of previous bookmark, or -1 if none found.
     * 
     * Wraps around to the end if no bookmark found before fromPage.
     */
    int prevBookmark(int fromPage) const;
    
    /**
     * @brief Toggle bookmark on a page.
     * @param pageIndex 0-based page index.
     * @param label Label to use if adding bookmark.
     * @return True if bookmark was added, false if removed.
     */
    bool toggleBookmark(int pageIndex, const QString& label = QString());
    
    /**
     * @brief Get the total number of bookmarks.
     */
    int bookmarkCount() const;
    
    // =========================================================================
    // Serialization (Task 1.2.7)
    // =========================================================================
    
    /**
     * @brief Serialize document metadata to JSON.
     * @return JSON object containing document metadata.
     * 
     * Does NOT include page content (strokes, objects).
     * Use toFullJson() for complete serialization.
     */
    QJsonObject toJson() const;
    
    /**
     * @brief Create a document from metadata JSON.
     * @param obj JSON object containing document metadata.
     * @return New document with metadata loaded, or nullptr on error.
     * 
     * Pages are created but content is NOT loaded - call loadPagesFromJson() 
     * or read page data separately.
     */
    static std::unique_ptr<Document> fromJson(const QJsonObject& obj);
    
    /**
     * @brief Serialize complete document to JSON.
     * @return JSON object containing document metadata AND all page content.
     * 
     * Warning: Can be very large for documents with many strokes.
     */
    QJsonObject toFullJson() const;
    
    /**
     * @brief Create a complete document from full JSON.
     * @param obj JSON object containing document metadata and pages.
     * @return New document with all data loaded, or nullptr on error.
     */
    static std::unique_ptr<Document> fromFullJson(const QJsonObject& obj);
    
    /**
     * @brief Load page content from a pages JSON array.
     * @param pagesArray JSON array of page objects.
     * @return Number of pages successfully loaded.
     * 
     * Clears existing pages and creates new ones from JSON.
     * Use after fromJson() to load page content.
     */
    int loadPagesFromJson(const QJsonArray& pagesArray);
    
    /**
     * @brief Get pages as JSON array.
     * @return JSON array of page objects.
     */
    QJsonArray pagesToJson() const;
    
    /**
     * @brief Get default background settings as JSON.
     * @return JSON object with background settings.
     */
    QJsonObject defaultBackgroundToJson() const;
    
    /**
     * @brief Load default background settings from JSON.
     * @param obj JSON object with background settings.
     */
    void loadDefaultBackgroundFromJson(const QJsonObject& obj);
    
    /**
     * @brief Convert BackgroundType enum to string.
     */
    static QString backgroundTypeToString(Page::BackgroundType type);
    
    /**
     * @brief Convert string to BackgroundType enum.
     */
    static Page::BackgroundType stringToBackgroundType(const QString& str);
    
    /**
     * @brief Convert Mode enum to string.
     */
    static QString modeToString(Mode m);
    
    /**
     * @brief Convert string to Mode enum.
     */
    static Mode stringToMode(const QString& str);
    
private:
    friend class FutureNotebookTests;
    friend class PageLayoutTests;
    friend class PenToolsTests;
    struct PendingImageWrite {
        QString objectId;
        QString fullPath;
        QFuture<bool> future;
    };

    bool collectFinishedImageWrites(bool waitForAll);
    void confirmPersistedImageAssets();
    ImageObject* findLoadedImageObject(const QString& objectId) const;

    // ===== PDF Sources (multi-source model) =====
    /// Ordered list of PDF sources. Index 0 is the "primary" (born-from single PDF),
    /// mirrored to the legacy top-level pdf_path/pdf_hash/pdf_size keys on save.
    /// Empty when the document references no PDF.
    std::vector<PdfSource> m_pdfSources;
    /// Lazily-opened providers keyed by source id. The primary is opened eagerly on
    /// load; other sources open on first render. Mutable so providerForSource() (used
    /// from const render paths) can populate the cache.
    mutable std::map<QString, std::unique_ptr<PdfProvider>> m_pdfProviders;
    /// Runtime path and page-number space used by each cached provider.
    mutable std::map<QString, QString> m_pdfProviderPaths;
    mutable std::map<QString, qint64> m_pdfProviderPathSizes;
    mutable std::map<QString, qint64> m_pdfProviderPathModifiedTimes;
    mutable QSet<QString> m_pdfProvidersUsingBundled;
    mutable QSet<QString> m_pdfProvidersUsingRelative;
    /// Sources currently open from a file that failed identity verification but
    /// passed the page-count check. Reported as AvailableUpdated.
    mutable QSet<QString> m_pdfSourceDrifted;
    mutable std::map<QString, PdfSourceHealthStatus> m_pdfSourceFailures;
    QSet<QString> m_undoRetainedPdfSourceIds;

    // ===== Private PDF source helpers =====
    /// The primary source (the document's own base PDF, flagged primary), or nullptr
    /// if the document has no primary PDF. NOTE: this is tracked by an explicit flag,
    /// NOT by list position - imported sources are non-primary even at index 0.
    PdfSource* primarySource() {
        for (PdfSource& s : m_pdfSources) if (s.primary) return &s;
        return nullptr;
    }
    const PdfSource* primarySource() const {
        for (const PdfSource& s : m_pdfSources) if (s.primary) return &s;
        return nullptr;
    }
    /// Ensure a primary source exists, creating one (flagged primary) if needed.
    PdfSource& ensurePrimarySource();
    struct PdfSourceOpenResult {
        std::unique_ptr<PdfProvider> provider;
        QString path;
        PdfSourceHealthStatus failureStatus = PdfSourceHealthStatus::Missing;
        bool bundled = false;
        bool relative = false;
        bool drifted = false;  ///< Accepted despite failing identity verification
    };
    PdfSourceOpenResult openBestPdfSourceCandidate(const PdfSource& source) const;
    /// Record a source's original page count once it is known. A refinement of
    /// cached knowledge rather than a user edit, so it does not mark the
    /// document modified; it persists only if the document is saved anyway.
    void rememberSourcePageCount(const QString& registryId, int count) const;
    void cachePdfProviderPath(const QString& registryId, const QString& path) const;
    bool cachedPdfProviderPathIsCurrent(const QString& registryId) const;
    void clearCachedPdfProvider(const QString& registryId) const;
    QString normalizedPdfSourceId(const PdfSource& source) const {
        return source.primary ? QString() : source.id;
    }
    /// The primary provider without lazy creation, or nullptr if not open.
    PdfProvider* primaryProvider() const {
        const PdfSource* s = primarySource();
        if (!s) return nullptr;
        auto it = m_pdfProviders.find(s->id);
        return it != m_pdfProviders.end() ? it->second.get() : nullptr;
    }

    // ===== Private page-import helpers (Plan B) =====
    /// Return a copy of @p pageJson with regenerated ids: a new page uuid, new
    /// layer ids, and new object ids. Stroke ids, image asset references, and link
    /// targets are left untouched. Records src->new mappings into @p pageMap /
    /// @p objMap for later link remapping (Plan B-links).
    QJsonObject regeneratePageIds(const QJsonObject& pageJson,
                                  QHash<QString, QString>& pageMap,
                                  QHash<QString, QString>& objMap) const;
    /// Files that no version up to this one has in a notebook, relative to it.
    static QStringList unknownFiles(const QString& path);
    /// Copy the files @p pageJson uses (see BundleAssets) from @p srcDoc.
    void copyAssets(const Document& srcDoc, const QJsonObject& pageJson);
    /// Notes this document has already get a file of their own, or else a page and its
    /// copy would show the same note.
    void copyNotes(const Document& srcDoc, QJsonObject& pageJson);
    /// Resolve @p srcDoc's source (@p originSourceId, empty = origin primary) into
    /// a source id in THIS document's registry: dedup by identity hash+size (path
    /// fallback when hash is empty), else register a new external source pointing
    /// at the origin PDF's absolute path. Returns the destination source id, or an
    /// empty string when the match is this document's primary (index 0) or the
    /// origin source cannot be resolved (Plan B-pdf).
    QString ensureImportedPdfSourceId(Document* srcDoc, const QString& originSourceId);
    /// For a PDF-backed @p pageJson, rewrite its pdfSourceId to reference a source
    /// in this document (via ensureImportedPdfSourceId) so the copied page renders
    /// in the destination. pdfPageNumber is left unchanged (Plan B-pdf).
    void remapImportedPdfSource(QJsonObject& pageJson, Document* srcDoc);
    /// Remap LinkObject position-slot targets in @p pageJson: targets inside the
    /// copied set (present in @p pageUuidMap) are repointed to the new page uuid;
    /// out-of-set or edgeless targets are made inert (slot emptied) while keeping
    /// the LinkObject itself. url/markdown/empty slots are untouched (Plan B-links).
    /// A highlight region's sourceRange page uuid is remapped the same way, but
    /// an unresolvable one is marked stale rather than dropped: the region rects
    /// are the rendering truth and the highlight must keep displaying.
    void remapImportedLinkTargets(QJsonObject& pageJson,
                                  const QHash<QString, QString>& pageUuidMap,
                                  bool sameDocument = false) const;
    
    // ===== Paged Mode Lazy Loading (Phase O1.7) =====
    /// Ordered list of page UUIDs. Defines page order in the document.
    /// Pages are loaded on-demand from pages/{uuid}.json files.
    QStringList m_pageOrder;
    
    /// Minimal metadata for layout calculations without loading full pages.
    /// Key: page UUID, Value: page size (width, height).
    std::map<QString, QSizeF> m_pageMetadata;
    
    /// What a newer version stored with these. Kept for deleted pages too, as
    /// they may come back.
    QHash<QString, QJsonObject> m_pageMetadataUnknown;
    
    /// The same for the notebook itself and its default background.
    QJsonObject m_unknown;
    QJsonObject m_backgroundUnknown;
    
    /// Files taken in while the notebook had no folder yet, see takeAsset().
    QHash<QString, QByteArray> m_waitingAssets;
    
    /// PDF page index for each page (for pristine PDF page synthesis).
    /// Key: page UUID, Value: PDF page index (0-based).
    /// Only contains entries for pages with PDF backgrounds.
    /// Pages not in this map are non-PDF pages (blank, grid, lines, etc.).
    std::map<QString, int> m_pagePdfIndex;

    /// PDF source id for each PDF page whose source is NOT the primary.
    /// Key: page UUID, Value: source id. Absence = primary source (empty id).
    /// Parallel to m_pagePdfIndex.
    std::map<QString, QString> m_pagePdfSource;
    
    /// Currently loaded pages. Key: page UUID, Value: Page object.
    /// Mutable for lazy loading in const methods like page().
    mutable std::map<QString, std::unique_ptr<Page>> m_loadedPages;
    
    /// Pages that have been modified since last save.
    mutable std::set<QString> m_dirtyPages;
    
    /// Pages that have been deleted and need cleanup on next save.
    std::set<QString> m_deletedPages;
    
    // ===== Tiles (Phase E1 - Edgeless Mode) =====
    /// Sparse 2D map of tiles for edgeless mode. Key = (tx, ty) tile coordinate.
    /// Uses std::map instead of QMap because QMap requires copyable values,
    /// but unique_ptr is move-only.
    mutable std::map<std::pair<int,int>, std::unique_ptr<Page>> m_tiles;

    /// Bumped on every m_tiles insert/erase/clear (see tileLoadVersion()).
    /// Mutable because const paths (getTile) trigger lazy-load inserts.
    mutable quint64 m_tileLoadVersion = 0;
    
    // ===== Tile Persistence (Phase E5) =====
    QString m_bundlePath;                           ///< Path to .snb bundle directory
    quint64 m_bundleWrites = 0;                     ///< Changes with every write to it, see adopt()
    mutable quint64 m_tileSetVersion = 1;
    mutable quint64 m_tilesRectVersion = 0;
    mutable QRectF m_tilesRect;
    mutable std::set<TileCoord> m_tileIndex;        ///< All tile coords that exist on disk (mutable for lazy-load failure cleanup)
    mutable std::set<TileCoord> m_dirtyTiles;       ///< Tiles modified since last save
    std::set<TileCoord> m_deletedTiles;             ///< Tiles to delete from disk on next save
    bool m_lazyLoadEnabled = false;                 ///< True after loading from bundle
    std::unique_ptr<QThreadPool> m_imageWritePool;  ///< Bounded pool isolated from PDF/render jobs
    QVector<PendingImageWrite> m_pendingImageWrites;

    bool m_ocrTextVisible = false;  ///< Persisted as "ocr_show_text"
    DarkMode m_darkMode;
    bool m_ocrShowConfidence = false;

    DocumentListener* m_listener = nullptr;
    void noteModified()
    {
        modified = true;
        lastModified = QDateTime::currentDateTime();
    }
    void noteTileChanged(TileCoord coord, bool onlyInk = false);
    /// After the list of pages was changed, from this one on.
    void notePageListChanged(int firstChanged)
    {
        noteModified();
        if (m_listener) m_listener->pageListChanged(firstChanged);
    }

    /// Per-instance session id used to tag OCR requests so asynchronous
    /// results can be routed back to the exact Document that queued them.
    /// Generated on construction, never persisted.
    QString m_sessionId = NewId::make();

    // ===== Objects that reach into other tiles =====
    void updateReach() const;
    /// Of all tiles, as far as it is known
    mutable TileReach m_reach;
    /// Loaded tiles that changed since
    mutable std::set<TileCoord> m_reachToUpdate;
    /// Seen in memory: whatever a file said meanwhile is older.
    mutable std::set<TileCoord> m_reachSeen;
    bool m_reachKnown = true;
    
    // ===== Edgeless Layer Manifest (Phase 5.6) =====
    /// Layer definitions for edgeless mode. This is the single source of truth
    /// for layer structure (name, visibility, order). Tiles only store strokes.
    std::vector<LayerDefinition> m_edgelessLayers;
    
    /// Active layer index for edgeless mode (global across all tiles).
    int m_edgelessActiveLayerIndex = 0;
    
    // ===== Edgeless Position History (Phase 4) =====
    /// Last viewport center position in document coordinates.
    /// Used to restore position when reopening the document.
    QPointF m_edgelessLastPosition{0.0, 0.0};
    
    /// Navigation history for "go back" functionality.
    /// Stores document coordinates of previous viewport positions.
    QVector<QPointF> m_edgelessPositionHistory;
    
    // ===== UUID→Index Cache (Phase C.0.2) =====
    /// Cached mapping from page UUID to index for O(1) lookups.
    /// Mutable for lazy rebuilding in const methods.
    mutable QHash<QString, int> m_uuidToIndexCache;
    
    /// True if cache needs rebuilding (page order changed).
    mutable bool m_uuidCacheDirty = true;
    
    /// The notebook pages (UUIDs) with a page of a PDF, by source id and original
    /// page. Made when it is needed first, then kept.
    mutable QHash<std::pair<QString, int>, QStringList> m_pagesOfPdf;
    mutable bool m_pagesOfPdfKnown = false;
    /// The page shows a page of a PDF. Keeps m_pagePdfIndex and m_pagePdfSource.
    void bindToPdf(const QString& uuid, int pdfPage, const QString& sourceId);
    void unbindFromPdf(const QString& uuid);
    /// Source id -> its original pages in this notebook, in order and each once.
    /// Without the primary one.
    std::map<QString, QList<int>> importedPdfPages() const;
    
    /**
     * @brief Rebuild the UUID→Index cache from current page order.
     * Called lazily when cache is dirty and a lookup is requested.
     */
    void rebuildUuidCache() const;
    
    /**
     * @brief CR-L13: Load all evicted tiles from disk into memory.
     * 
     * This is needed before destructive layer operations (remove, merge)
     * to ensure strokes on affected layers are properly handled on ALL tiles,
     * not just the ones currently in memory.
     * 
     * May be slow with many evicted tiles, but ensures data consistency.
     */
    void loadAllEvictedTiles();
    
    /// Second half of loading (see ContainerFile): puts the container in memory.
    bool adoptPage(int index, ContainerFile&& file) const;
    bool adoptTile(TileCoord coord, ContainerFile&& file) const;
    /// @p bundlePath: where its pictures are, if not in this notebook's folder
    std::unique_ptr<Page> tileFromFile(ContainerFile&& file, const QString& bundlePath = {}) const;

    // ===== Saving (DocumentSave.cpp) =====
    struct MainFile;
    struct Saving;
    std::shared_ptr<Saving> m_saving;  ///< Being written by another thread
    QFuture<void> m_savingDone;
    SaveProblem m_saveProblem = SaveProblem::None;
    bool m_madeRoom = false;
    QSet<QString> m_leaving;           ///< Keys of containers, see evictWaiting()
    QHash<QString, QString> m_placedPdfs;  ///< Source id -> path for which relativePath is right
    QSet<QString> m_ocrToSave;         ///< Keys, as soon as m_saving is done
    
    std::shared_ptr<Saving> prepareSave(const QString& path, bool finalize);
    bool completeSave(const Saving& saving);
    /// Keys are those of NotebookIndex: a page's id, or "x,y".
    static QString stemOf(const QString& key);
    static QString containerPath(const QString& bundlePath, const QString& key);
    void addContainer(Saving& saving, const QString& key, PageSnapshot&& snapshot,
                      const Page& page) const;
    /// @p forOldFormat: see PageSnapshot
    bool addTile(Saving& saving, TileCoord coord, const QString& oldBundlePath, bool forOldFormat = false);
    void takeSaved(const Saving& saving);
    /// Before saving.write(): what it has to know for the history.
    void setHistory(Saving& saving) const;
    void noteTileListed(TileCoord coord);
    /// Sees to it that nothing is lost when it is unloaded.
    bool mayLeaveMemory(const QString& key, bool dirty);
    
    /// Before any write to the bundle: images are there, no unfinished save.
    bool prepareToWrite();
    bool writeBundleFile(const QString& file, const QByteArray& data) const;
    /// Writes all modified pages or tiles in memory, together.
    bool saveDirtyContainers();
    void keepSavedVersion(const QString& stem);
    void restoreSavedVersions(const QString& bundlePath);
    QHash<QString, bool> m_savedVersions;  ///< File in the bundle, whether it existed
    QSet<QString> filesOnlyNew() const;    ///< Those that didn't
    bool m_discarded = false;
    bool saveOcr(const QString& key, const Page* page);
    static void copyContainer(BundleSave& save, const QString& oldBundlePath, const QString& stem);
    static void removeContainer(BundleSave& save, const QString& stem);
    void removeContainersOfOthers(BundleSave& save, const std::set<TileCoord>& tiles) const;

    // ===== Earlier versions (see NotebookHistory) =====
    /// A file of the notebook as it was read or written here last.
    struct OnDisk {
        NotebookIndex::Stamp stamp;
        Revision revision;
        Revision attempted;  ///< Of a save that failed, perhaps halfway
    };
    /// By key, those that have been in memory. The main file has none.
    mutable QHash<QString, OnDisk> m_onDisk;
    qint64 m_openedAt = 0;
    std::shared_ptr<void> m_openedVersion;  ///< Keeps it in the history
    void changeNote(const QString& noteId, const std::function<void(const QString& path)>& change);
    int m_changedElsewhere = 0;

    // ===== The main file (see NotebookFile) =====
    /// The whole file, with a new revision. toJson() is the part without the lists.
    MainFile mainFile(const std::set<TileCoord>& tiles);
    void readLists(const QJsonObject& json);
#ifdef SPEEDYNOTE_DEBUG
    bool mainFileIsCurrent(const QString& path);
#endif
    /// The list of pages or tiles isn't as in the file. Everything else in there is
    /// compared with m_writtenHeader instead.
    mutable bool m_listChanged = true;
    QJsonObject m_writtenHeader;
    Revision m_revision;
    QJsonObject m_deletedUnknown;
    QHash<QString, QJsonObject> m_tileUnknown;  ///< Like m_pageMetadataUnknown, by tileKey()
    void notePageSize(const QString& uuid, const QSizeF& size);
    /// Pages of a PDF that have a file as well. If it isn't there, it is late.
    QSet<QString> m_pdfPagesWithFile;
    void noteHasFile(const QString& uuid, bool has);
    
    /// Deleted pages, tiles and layers, by id, as they are in the file. So that a
    /// device that still has them doesn't take them for new.
    QMap<QString, QJsonObject> m_gonePages;
    QMap<QString, QJsonObject> m_goneTiles;
    QMap<QString, QJsonObject> m_goneLayers;
    static void noteDeleted(QMap<QString, QJsonObject>& gone, const QString& id);
    /// Of pages and tiles that went away since the notebook was opened: if they come
    /// back, by undo or as somebody draws there again, what was in their file still
    /// tells which ids are gone.
    QHash<QString, Page::FileState> m_statesOfGone;
    void keepState(const QString& key, const Page& page);
    void giveStateBack(const QString& key, Page& page);
    /// The file of a tile that nothing is on any more, see PageSnapshot::ofEmptyTile().
    static bool isOfEmptyTile(const QJsonObject& json);
    /// What was changed in the main file, by the names of its fields, "<layer id>/name",
    /// "layers" and "pages" for their order.
    QJsonArray m_changed;
    bool m_pagesMoved = false;  ///< Since the last save
    void noteLayerDeleted(int index, const QString& into = QString());
    
    bool m_oldFormat = false;
    NotebookUpgrade::Result m_oldCopy;
    bool m_upgradeWithoutCopy = false;
    QString m_setAsideFile;
    ReadOnly m_readOnly = ReadOnly::No;
    static ReadOnly readOnlyReason(const QString& path, bool mayEdit);
    
    /// The layers as they were in format 3, lowest first: tiles that weren't changed
    /// since then name them by number.
    QStringList m_oldLayerOrder;
    int edgelessLayerIndex(const QString& id) const;
    void tieToEdgelessLayer(const Page& tile, InsertedObject& object, const QJsonObject& json) const;
    /// Whether another device drew on a layer that was deleted here. Such strokes stay.
    bool drawnWithoutKnowing(const QString& goneLayer, const Revision& tile) const;
    int layerBelowGone(QString id) const;
    
    // ===== What stays on this device (see DeviceStore) =====
    QJsonObject viewToJson() const;
    void readView(const QJsonObject& view);
    QJsonObject m_savedView;
    QJsonObject m_viewUnknown;
    bool m_temporary = false;

    // ===== Files that could not be read, or that no list mentions =====
    struct Unread {
        QDeadlineTimer retry;
        bool missing = false;
    };
        /// By page UUID or tileKey(). They stay in the page order or tile index.
    mutable QHash<QString, Unread> m_unread;
    static QString tileKey(TileCoord coord);
    static bool coordOfKey(QStringView key, TileCoord& coord);
    void noteUnread(const QString& key, const ContainerFile& file) const;
    bool failedLately(const QString& key) const;
    /// Before a tile made while its file was unreadable replaces that file.
    bool takeInUnreadTile(TileCoord coord, const QString& oldBundlePath);
    static bool changeMainFile(const QString& path,
                               const std::function<void(QJsonObject& json, bool old)>& change);
    void takeInUnlistedFiles();
    void setAsideOldMainFile();
    /// Whether the file is of a page or tile from before it was deleted.
    static bool deletedSince(const QMap<QString, QJsonObject>& gone, const QString& id,
                             const QFileInfo& file, const QJsonObject& json);
    /// Page files that the list doesn't mention though they belong in it, oldest first: newer
    /// than it, or from another device than @p list says it is from.
    static QFileInfoList unlistedPages(const QString& path, const QSet<QString>& listed,
                                       const Revision& list);
    int m_recoveredPages = 0;
    
    /**
     * @brief Create a new page with document defaults applied.
     * @return Unique pointer to the new page.
     */
    std::unique_ptr<Page> createDefaultPage();

    // ===== What is on which page or tile (see NotebookIndex) =====
    NotebookIndex m_index;
    /// False from opening until takeIndex()
    bool m_indexReady = true;
    bool m_indexChanged = false;       ///< Since it was kept on this device
    bool m_unusedImages = false;       ///< There may be some
    QSet<QString> m_savedMeanwhile;    ///< Until the index is ready. Or removed.
    void indexSaved(const QString& key, const NotebookIndex::Stamp& stamp,
                    const NotebookIndex::Content& content);
    void removeFromIndex(const QString& key);
    void noteUnusedImages(const QStringList& before, const QStringList& now);
    /// Of all pages or tiles with anything of interest, in no particular order.
    void forEachContent(
        const std::function<void(const QString& key, const NotebookIndex::Content& content)>& look) const;
    QVector<LinkOutlineEntry> allLinks() const;
    std::optional<IndexCleanup> cleanup();
};
