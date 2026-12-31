#pragma once

// ============================================================================
// Page - A single page in a document
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.1.2)
// 
// Page is the coordinator that brings together:
// - Vector layers (containing strokes)
// - Inserted objects (images, text boxes, etc.)
// - Background (PDF, custom image, grid, lines, or none)
//
// Page is a pure data class - no caching or input handling.
// The DocumentViewport handles rendering optimizations and user input.
// ============================================================================

#include "../layers/VectorLayer.h"
#include "../objects/InsertedObject.h"
#include "../objects/ImageObject.h"
#include "../ocr/OcrTextBlock.h"
#include "Revision.h"

#include <QSizeF>
#include <QColor>
#include <QPixmap>
#include <QJsonObject>
#include <QJsonArray>
#include <QHash>
#include <QSet>
#include <vector>
#include <memory>
#include <map>

/**
 * @brief A single page in a document.
 * 
 * Coordinates layers and objects on a page. This is a data container class
 * that does not handle rendering caching or user input - those are handled
 * by DocumentViewport.
 * 
 * Supports multiple background types and multiple vector layers.
 */
class Page {
public:
    // ===== Identity =====
    QString uuid;               ///< Unique identifier for LinkObject position links (Phase C.0.1)
    int pageIndex = 0;          ///< Index of this page in the document (0-based)
    QSizeF size;                ///< Page dimensions in logical pixels
    bool modified = false;      ///< True if page has unsaved changes
    
    // ===== Background =====
    
    /**
     * @brief Types of page backgrounds.
     */
    enum class BackgroundType {
        None,       ///< Solid color only
        PDF,        ///< PDF page as background
        Custom,     ///< Custom image as background
        Grid,       ///< Grid pattern
        Lines       ///< Horizontal lines (ruled paper)
    };
    
    BackgroundType backgroundType = BackgroundType::None;
    int pdfPageNumber = -1;             ///< PDF page index if BackgroundType::PDF
    QString pdfSourceId;                ///< PDF source id (empty = document's primary source)
    QPixmap customBackground;           ///< Custom background image if BackgroundType::Custom
    QColor backgroundColor = Qt::white; ///< Background color (used by all types)
    QColor gridColor = QColor(200, 200, 200); ///< Grid/line color
    int gridSpacing = 32;               ///< Grid spacing in pixels
    int lineSpacing = 32;               ///< Line spacing for ruled paper
    /// Of a PDF: its ink is from before PaperLook, and was chosen to be seen on the darkened
    /// page. It is shown as it is.
    bool inkForDark = false;
    
    // ===== Bookmarks (Task 1.2.6) =====
    bool isBookmarked = false;          ///< True if this page has a bookmark
    QString bookmarkLabel;              ///< User-visible bookmark label/title
    
    // ===== Layers =====
    // Note: Using std::vector because QVector requires copyable types,
    // but std::unique_ptr is move-only
    std::vector<std::unique_ptr<VectorLayer>> vectorLayers;  ///< Layers (index 0 = bottom)
    int activeLayerIndex = 0;                                 ///< Currently active layer
    
    QJsonObject unknown;                ///< What a newer version stored with the page
    
    /// Layers in a tile's file that the notebook doesn't list. They are not shown,
    /// but stay in the file: the list may only be late (sync).
    std::vector<std::unique_ptr<VectorLayer>> unlistedLayers;
    
    // ===== Changes =====
    Revision revision;                  ///< As in the page's file
    /// Strokes, objects and layers that were deleted (see ChangeList). Tells a device
    /// that still has them that they are not new.
    QJsonArray deleted;
    /// What was changed after it was made, by the names changedSince() has for it.
    QJsonArray changed;
    
    // ===== Inserted Objects =====
    std::vector<std::unique_ptr<InsertedObject>> objects;    ///< All inserted objects
    
    /**
     * @brief Objects grouped by layer affinity for efficient rendering.
     * 
     * Non-owning pointers into the `objects` vector, grouped by affinity value.
     * Key: layerAffinity value (-1, 0, 1, 2, ...)
     * Value: vector of object pointers with that affinity
     * 
     * This map is maintained by addObject(), removeObject(), and updateObjectAffinity().
     * Call rebuildAffinityMap() after bulk operations or loading from JSON.
     */
    std::map<int, std::vector<InsertedObject*>> objectsByAffinity;
    
    // ===== OCR Data (Phase 1A - derived cache) =====
    QVector<OcrTextBlock> ocrTextBlocks;    ///< Recognized text blocks (derived from strokes)
    QSet<QString> suppressedStrokeIds;      ///< Strokes user explicitly excluded from OCR
    /**
     * @brief Fingerprints of dismissed blocks that carry no source stroke ids.
     *
     * Stroke suppression is how a deleted or converted block normally stays
     * gone, but a block with no stroke ids cannot be described that way. See
     * ocrBlockDismissalKey().
     */
    QSet<QString> dismissedOcrBlockKeys;
    bool ocrDirty = false;                  ///< True if strokes changed since last OCR pass
    
    // ===== Constructors & Rule of Five =====
    
    /**
     * @brief Default constructor.
     * Creates an empty page with default size and one layer.
     */
    Page();
    
    /**
     * @brief Constructor with size.
     * @param pageSize The page dimensions.
     */
    explicit Page(const QSizeF& pageSize);
    
    /**
     * @brief Destructor.
     */
    ~Page() = default;
    
    // Page is non-copyable due to unique_ptr members
    Page(const Page&) = delete;
    Page& operator=(const Page&) = delete;
    
    // Page is movable
    Page(Page&&) = default;
    Page& operator=(Page&&) = default;
    
    // ===== Layer Management =====
    
    /**
     * @brief Get the currently active layer.
     * @return Pointer to active layer, or nullptr if no layers exist.
     */
    VectorLayer* activeLayer();
    
    /**
     * @brief Get the currently active layer (const version).
     */
    const VectorLayer* activeLayer() const;
    
    /**
     * @brief Add a new layer at the top.
     * @param name Name for the new layer.
     * @return Pointer to the new layer.
     */
    VectorLayer* addLayer(const QString& name = "New Layer");
    
    /**
     * @brief Remove a layer by index.
     * @param index The layer index to remove.
     * @return True if removed, false if index out of range or only one layer.
     * 
     * Will not remove the last layer (always keeps at least one).
     */
    bool removeLayer(int index);
    
    /**
     * @brief Phase O3.5.7: Handle object affinities when a layer is deleted.
     * @param deletedLayerIndex The index of the deleted layer (0-based).
     * 
     * Uses Option C (Move to layer below):
     * - Objects tied to deleted layer (affinity = deletedLayerIndex - 1) move down
     *   to affinity = deletedLayerIndex - 2 (or -1 if at bottom)
     * - Objects with higher affinity shift down by 1
     * 
     * Called automatically by removeLayer().
     */
    void handleLayerDeleted(int deletedLayerIndex);
    
    /**
     * @brief Move a layer from one position to another.
     * @param from Source index.
     * @param to Destination index.
     * @return True if moved, false if indices out of range.
     */
    bool moveLayer(int from, int to);
    
    /**
     * @brief Phase O3.5.6: Adjust object affinities after a layer move.
     * @param from Original layer index (before move).
     * @param to New layer index (after move).
     * 
     * When a layer moves from index `from` to index `to`:
     * - Objects tied to the moved layer (affinity = from - 1) get affinity = to - 1
     * - Objects tied to layers that shifted have their affinity adjusted
     * 
     * Called automatically by moveLayer().
     */
    void adjustObjectAffinitiesAfterLayerMove(int from, int to);
    
    /**
     * @brief Phase 5.4: Merge multiple layers into one.
     * @param targetIndex The layer that will receive all strokes.
     * @param sourceIndices The layers to merge into target (will be removed).
     * @return True if merge succeeded.
     */
    bool mergeLayers(int targetIndex, const QVector<int>& sourceIndices);
    /// All objects of one layer, before it is merged into another one
    void moveObjectsToLayer(int from, int to);
    
    /**
     * @brief Phase 5.5: Duplicate a layer with all its strokes.
     * @param index The layer to duplicate.
     * @return Index of the new layer, or -1 on failure.
     * 
     * Creates a copy with name "OriginalName Copy", inserted above original.
     * All strokes are deep-copied with new UUIDs.
     */
    int duplicateLayer(int index);
    
    /**
     * @brief Get the number of layers.
     */
    int layerCount() const { return static_cast<int>(vectorLayers.size()); }
    
    /**
     * @brief Get a layer by index.
     * @param index The layer index.
     * @return Pointer to layer, or nullptr if index out of range.
     */
    VectorLayer* layer(int index);
    const VectorLayer* layer(int index) const;
    
    /**
     * @brief Release all layer stroke caches to free memory.
     * Call this for pages that are far from the visible area.
     * Caches will be rebuilt lazily when the page becomes visible again.
     */
    void releaseLayerCaches();
    
    /**
     * @brief Check if any layer has a stroke cache allocated.
     * @return True if at least one layer has a cache using memory.
     */
    bool hasLayerCachesAllocated() const;
    
    // ===== Object Management =====
    
    /**
     * @brief Add an object to the page.
     * @param obj The object to add (ownership transferred).
     */
    void addObject(std::unique_ptr<InsertedObject> obj);
    
    /**
     * @brief Remove an object by ID.
     * @param id The object ID to remove.
     * @return True if removed, false if not found.
     */
    bool removeObject(const QString& id);
    
    /**
     * @brief Extract an object by ID (removes from page but returns ownership).
     * @param id The object ID to extract.
     * @return The extracted object, or nullptr if not found.
     * 
     * Phase O2.3.4: Used for moving objects between tiles in edgeless mode.
     * Unlike removeObject(), this returns the object instead of destroying it.
     */
    std::unique_ptr<InsertedObject> extractObject(const QString& id);
    
    /**
     * @brief Find an object at a given point.
     * @param pt Point in page coordinates.
     * @param affinityFilter Optional affinity filter. If provided (not INT_MIN),
     *        only objects with this exact affinity are considered.
     *        Phase O3.5.5: Strict filtering - only select objects tied to current layer.
     * @return Pointer to topmost object containing the point, or nullptr.
     * 
     * Objects are checked in reverse z-order (topmost first).
     */
    InsertedObject* objectAtPoint(const QPointF& pt, int affinityFilter = INT_MIN);
    
    /**
     * @brief Get an object by ID.
     * @param id The object ID.
     * @return Pointer to object, or nullptr if not found.
     */
    InsertedObject* objectById(const QString& id);
    
    /**
     * @brief Get the number of objects.
     */
    int objectCount() const { return static_cast<int>(objects.size()); }
    
    /**
     * @brief Sort objects by z-order.
     * 
     * Call after modifying z-order values to ensure correct rendering order.
     */
    void sortObjectsByZOrder();
    
    /**
     * @brief Rebuild the objectsByAffinity map from the objects vector.
     * 
     * Call this after:
     * - Loading objects from JSON (Page::fromJson)
     * - Bulk operations that bypass addObject/removeObject
     * 
     * Individual addObject/removeObject/updateObjectAffinity calls maintain
     * the map incrementally, so this is not needed for single operations.
     */
    void rebuildAffinityMap();
    
    /**
     * @brief Update an object's layer affinity and re-group it.
     * @param id The object ID.
     * @param newAffinity The new affinity value.
     * @return True if object found and updated, false if not found.
     * 
     * This properly removes the object from its old affinity group
     * and adds it to the new one.
     */
    bool updateObjectAffinity(const QString& id, int newAffinity);
    
    // ===== Rendering =====
    
    /**
     * @brief Render the page to a painter.
     * @param painter The QPainter to render to.
     * @param pdfBackground Optional pre-rendered PDF background pixmap.
     * @param zoom Zoom level (1.0 = 100%).
     * 
     * @deprecated This method renders objects AFTER all layers, bypassing the affinity system.
     * For live rendering, QPainterCanvasRenderer::drawPage() calls renderObjectsWithAffinity()
     * for proper interleaved rendering based on layer affinity.
     * 
     * This method may be used for simple export/preview where affinity doesn't matter.
     * Renders in order: background → layers (bottom to top) → objects (by z-order).
     */
    void render(QPainter& painter, const QPixmap* pdfBackground = nullptr, qreal zoom = 1.0) const;
    
    /**
     * @brief Render just the background.
     * @param painter The QPainter to render to.
     * @param pdfBackground Optional pre-rendered PDF background pixmap.
     * @param zoom Zoom level.
     */
    void renderBackground(QPainter& painter, const QPixmap* pdfBackground = nullptr, qreal zoom = 1.0) const;
    
    /**
     * @brief Render just the inserted objects (Task 1.3.7).
     * @param painter The QPainter to render to.
     * @param zoom Zoom level.
     * 
     * This is separated from render() to allow DocumentViewport to use
     * cached layer rendering while still rendering objects.
     * 
     * @deprecated Use renderObjectsWithAffinity() for proper layer interleaving.
     */
    void renderObjects(QPainter& painter, qreal zoom = 1.0) const;
    
    /**
     * @brief Render objects with a specific layer affinity.
     * @param painter The QPainter to render to.
     * @param zoom Zoom level.
     * @param affinity The affinity value to render (-1, 0, 1, 2, ...).
     * @param layerVisible Phase O3.5.8: If false, skip rendering (layer is hidden).
     *        Objects with affinity = K are tied to Layer K+1. When that layer is hidden,
     *        pass layerVisible=false to hide objects too.
     * 
     * This enables layer-interleaved rendering:
     * - renderObjectsWithAffinity(painter, zoom, -1) → objects below all strokes
     * - renderObjectsWithAffinity(painter, zoom, 0)  → objects above Layer 0
     * - renderObjectsWithAffinity(painter, zoom, 1)  → objects above Layer 1
     * - etc.
     * 
     * Objects within the same affinity group are sorted by zOrder.
     * 
     * @param excludeIds Phase O4.1: Optional set of object IDs to skip rendering.
     *        Used during background snapshot capture to exclude selected objects.
     */
    void renderObjectsWithAffinity(QPainter& painter, qreal zoom, int affinity, 
                                    bool layerVisible = true,
                                    const QSet<QString>* excludeIds = nullptr,
                                    const QString& suppressTextObjectId =
                                        QString(),
                                    bool turned = false) const;
    
    // ===== OCR Invalidation =====
    
    /**
     * @brief Invalidate OCR blocks that were produced from a specific stroke.
     * @param strokeId The stroke ID that was removed or changed.
     * Marks matching blocks as dirty for re-analysis on the next OCR cycle.
     */
    void invalidateOcrForStroke(const QString& strokeId);
    
    /**
     * @brief Invalidate OCR blocks overlapping a region (for newly added strokes).
     * @param region The bounding rect of the new/changed content.
     */
    void invalidateOcrInRegion(const QRectF& region);
    
    /**
     * @brief Remove all OCR data and reset dirty state.
     */
    void clearOcrData();
    
    /**
     * @brief Get non-dirty OCR blocks suitable for search.
     * @return Blocks where dirty == false.
     */
    QVector<OcrTextBlock> ocrBlocksForSearch() const;
    
    // ===== Serialization =====
    
    /**
     * @brief Serialize page to JSON.
     * @return JSON object containing all page data.
     */
    QJsonObject toJson() const;
    /// The same without layers, objects and what is known about changes.
    QJsonObject propertiesToJson() const;
    
    /**
     * @brief The objects as they are in the page's file.
     * @param withNumbers Also the number of the layer, for SpeedyNote 1.x.
     *
     * Without OCR texts that aren't locked, which are made from the OCR results.
     */
    QJsonArray objectsToJson(bool withNumbers = false) const;
    /// OCR texts that aren't locked: made from the OCR results, and not saved
    static bool isDerived(const InsertedObject& object);
    
    /**
     * @brief The id of the layer an object belongs to; empty if it is above all.
     *
     * It is drawn just below the strokes of that layer, and moves with it. That
     * layer's index is layerAffinity + 1.
     */
    QString layerOf(const InsertedObject& object) const;
    /// Ties the object to the layer with that id. False if there is no such layer:
    /// then it is above all, but the id is kept.
    bool tieToLayer(InsertedObject& object, const QString& layerId) const;
    
    /// What is in a page's file, as far as it takes to see what a save changes.
    struct FileContent {
        QStringList ids;       ///< Layers, strokes, objects
        QList<QRgb> colors;    ///< Of the strokes, 0 for the rest. Their points never change.
        QJsonObject fields;    ///< The page as in the file, with its layers but no strokes
        QHash<QString, QString> partOf;  ///< Pieces of strokes: which one, see StrokePart
        /// Objects that came from another page or tile: as they were there
        QHash<QString, QJsonObject> cameAs;
        // What was deleted since it was read, for undo
        QHash<QString, QRgb> goneStrokes;
        QHash<QString, QJsonObject> goneObjects;

        void addStroke(const VectorStroke& stroke);
        /// Empty if there is none
        QJsonObject object(const QString& id) const;

        /// @p json is the file.
        static FileContent of(const QJsonObject& json);
        /**
         * What is different, of what was there @p before and still is:
         *
         *     "<id>"              the colour of a stroke, the content of an object
         *     "<id>/place"        where an object is, in which layer, whether it is shown
         *     "<id>/size"
         *     "<layer id>/name"   and so on
         *     "layers"            their order
         *     "size", "background", "bookmark"    of the page
         */
        QStringList changedSince(const FileContent& before) const;
    };
    /// To which of these a field of an object belongs: "/place", "/size" or "".
    static QLatin1String objectPart(const QString& field);
    /// The same for a field of the page: empty if it isn't noted.
    static QLatin1String pagePart(const QString& field);

    /// What the page's file says about changes. `deleted` needs the ids that were in
    /// the file before.
    struct FileState {
        Revision revision;
        QJsonArray deleted;
        QJsonArray changed;
        FileContent content;
        /// The file is written again, now with these ids: one more revision, and what
        /// is gone or different since the last time is noted.
        void next(const FileContent& now);

    private:
        QStringList broughtChanges(const FileContent& now) const;
    };
    FileState fileState() const { return {revision, deleted, changed, m_fileContent}; }
    /// To be called when the page's file was written.
    void setFileState(const FileState& state);
    /// To be called when the page or tile was read from its file.
    void noteFileContent(bool isTile = false);
    /// The ids of the objects that are saved.
    QStringList objectIds() const;
    
    /**
     * @brief Deserialize page from JSON.
     * @param obj JSON object containing page data.
     * @return Page with data loaded from JSON.
     * 
     * Note: Images in objects are not loaded - call loadImages() separately.
     */
    static std::unique_ptr<Page> fromJson(const QJsonObject& obj);
    /// The same with the layers already made from it; ignores obj["layers"].
    static std::unique_ptr<Page> fromJson(const QJsonObject& obj,
                                          std::vector<std::unique_ptr<VectorLayer>> layers);
    
    /**
     * @brief Load all images in objects from disk.
     * @param basePath Bundle path (e.g., "/path/to/notebook.snb").
     * @return Number of images successfully loaded.
     * 
     * Phase O1.6: Images are stored in assets/images/ subdirectory.
     * Each ImageObject's fullPath() resolves against basePath/assets/images/.
     */
    int loadImages(const QString& basePath, const QHash<QString, QImage>& decoded = {});
    
    // ===== Factory Methods =====
    
    /**
     * @brief Create a default empty page.
     * @param pageSize The page dimensions.
     * @return New page with one empty layer.
     */
    static std::unique_ptr<Page> createDefault(const QSizeF& pageSize);
    
    /**
     * @brief Create a page for a PDF background.
     * @param pageSize The page dimensions.
     * @param pdfPage The PDF page number.
     * @return New page configured for PDF background.
     */
    static std::unique_ptr<Page> createForPdf(const QSizeF& pageSize, int pdfPage, const QString& sourceId = QString());
    
    // ===== Utility =====
    
    /**
     * @brief Check if page has any content (strokes or objects).
     */
    bool hasContent() const;
    /// Around everything on it, also on hidden layers. It can stick out of the page.
    QRectF contentBounds() const;
    
    /// The fields of a page's or tile's JSON that this version doesn't know.
    static QJsonObject unknownOf(const QJsonObject& obj);
    
    /// Whether the page or a layer has anything from a newer version. (Objects
    /// and strokes count as content.)
    bool hasUnknown() const;
    
    /// A page as made from the PDF alone. Its file would say nothing more, so
    /// there is none.
    bool isPlainPdfPage() const;
    
    /// Every file of the notebook this page uses, as in BundleAssets.
    QStringList assets() const;
    
    /**
     * @brief Clear all content (strokes and objects).
     */
    void clearContent();
    
    /**
     * @brief Get the bounding rect of all content.
     * @return Bounding rectangle, or empty rect if no content.
     * 
     * Useful for edgeless canvas mode.
     */
    QRectF contentBoundingRect() const;

private:
    bool hasInk() const;
    bool chosenForDark() const;
    FileContent m_fileContent;
};
