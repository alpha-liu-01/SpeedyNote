#pragma once

// ============================================================================
// InsertedObject - Abstract base class for all insertable objects
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.1.2)
// 
// InsertedObject is the base for any content that can be placed on a page:
// - Images (ImageObject)
// - Text boxes (future: TextBoxObject)
// - Shapes (future: ShapeObject)
// - Sticky notes (future: StickyNoteObject)
// - etc.
//
// This enables polymorphic handling of all inserted content through a
// unified interface for rendering, hit testing, and serialization.
// ============================================================================

#include "../core/NewId.h"

#include <QString>
#include <QPointF>
#include <QSizeF>
#include <QRectF>
#include <QJsonObject>
#include <QStringList>
#include <QPainter>
#include <memory>

/**
 * @brief Abstract base class for objects that can be inserted onto a page.
 * 
 * Provides common properties and interface for all insertable objects.
 * Subclasses implement type-specific rendering and serialization.
 */
class InsertedObject {
public:
    // ===== Common Properties =====
    QString id;               ///< UUID for tracking
    QPointF position;         ///< Top-left position on page (in page coordinates)
    QSizeF size;              ///< Bounding size
    int zOrder = 0;           ///< Stacking order within same affinity (higher = on top)
    bool locked = false;      ///< If true, object cannot be moved/resized/deleted
    bool visible = true;      ///< Whether object is rendered
    qreal rotation = 0.0;     ///< Rotation in degrees (for future use)
    
    /// Moved here from another page or tile: as it is in the file of that one. Until it is
    /// saved here, for noting what else was changed. See Page::FileContent.
    QJsonObject cameAs;
    
    /**
     * @brief Layer affinity - determines rendering order relative to stroke layers.
     * 
     * Objects are rendered at specific points in the layer stack:
     * - -1 (default): Rendered BELOW all stroke layers (e.g., background image)
     * -  0: Rendered AFTER Layer 0 strokes, BEFORE Layer 1 strokes
     * -  1: Rendered AFTER Layer 1 strokes, BEFORE Layer 2 strokes
     * -  N: Rendered AFTER Layer N strokes, BEFORE Layer N+1 strokes
     * 
     * Use case: Paste a test paper image (affinity=-1), write strokes on top.
     * The zOrder property only affects ordering among objects with the SAME affinity.
     */
    int layerAffinity = -1;
    
    /**
     * @brief The layer the object belongs to, if the notebook doesn't have it.
     *
     * Files name the layer by its id (see Page::layerOf()). If a sync program
     * delivers the page before the list of layers, the id has to be kept.
     */
    QString missingLayer;
    
    /**
     * @brief Default constructor.
     * Creates an object with a unique ID.
     */
    InsertedObject() {
        id = NewId::make();
    }
    
    /**
     * @brief Virtual destructor for proper polymorphic deletion.
     */
    virtual ~InsertedObject() = default;
    
    // ===== Pure Virtual Methods (subclasses MUST implement) =====
    
    /**
     * @brief Render this object.
     * @param painter The QPainter to render to.
     * @param zoom Current zoom level (1.0 = 100%).
     * 
     * Subclasses implement their specific rendering logic.
     * The painter's coordinate system is in page coordinates.
     */
    virtual void render(QPainter& painter, qreal zoom) const = 0;
    
    /**
     * @brief Get the type identifier for this object.
     * @return Type string (e.g., "image", "textbox", "shape").
     * 
     * Used for serialization and type identification.
     */
    virtual QString type() const = 0;
    
    // ===== Virtual Methods (subclasses may override) =====
    
    /**
     * @brief Serialize to JSON.
     * @return JSON object containing object data.
     * 
     * Base implementation saves common properties.
     * Subclasses should call base and add their specific data, and name every
     * field in knowsField().
     */
    virtual QJsonObject toJson() const;
    
    /**
     * @brief Deserialize type-specific data from JSON.
     * @param obj JSON object containing object data.
     * 
     * Called by fromJson() after creating the correct subclass.
     * Subclasses should call base and load their specific data.
     */
    virtual void loadFromJson(const QJsonObject& obj);
    
    /**
     * @brief Every file of the notebook this object uses, as in BundleAssets.
     * 
     * Whoever cleans up or copies goes by this. Includes what a newer version
     * listed.
     */
    QStringList assets() const;
    
    /// Whether the size and the rotation can be changed by dragging handles.
    virtual bool hasHandles() const { return true; }
    
    /**
     * @brief Check if a point is inside this object (for selection/hit testing).
     * @param pt Point in page coordinates.
     * @return True if point is inside the object's bounds.
     * 
     * Default implementation checks bounding rect.
     * Subclasses may override for more precise hit testing (e.g., transparent areas).
     */
    virtual bool containsPoint(const QPointF& pt) const;
    
    // ===== Virtual Asset Management Methods (Phase O2.C) =====
    
    /**
     * @brief Load external assets (e.g., images) from the bundle.
     * @param bundlePath Path to the .snb bundle directory.
     * @return True if successful or no assets to load.
     * 
     * Default implementation does nothing (for objects without external assets).
     * ImageObject overrides to load the pixmap from assets/images/.
     * 
     * This abstraction allows DocumentViewport to work with InsertedObject*
     * without knowing the concrete type.
     */
    virtual bool loadAssets(const QString& bundlePath) { 
        Q_UNUSED(bundlePath);
        return true; 
    }
    
    /**
     * @brief Save external assets (e.g., images) to the bundle.
     * @param bundlePath Path to the .snb bundle directory.
     * @return True if successful or no assets to save.
     * 
     * Default implementation does nothing (for objects without external assets).
     * ImageObject overrides to save the pixmap to assets/images/.
     * 
     * This abstraction allows DocumentViewport to work with InsertedObject*
     * without knowing the concrete type.
     */
    virtual bool saveAssets(const QString& bundlePath) { 
        Q_UNUSED(bundlePath);
        return true; 
    }
    
    /**
     * @brief Check if this object's assets are loaded and ready to render.
     * @return True if ready (or no assets needed).
     * 
     * Default returns true (objects without external assets are always ready).
     * ImageObject returns !cachedPixmap.isNull().
     */
    virtual bool isAssetLoaded() const { return true; }
    
    // ===== Pictures =====
    // For whoever keeps what render() draws, as the GPU canvas does (R4 Task
    // 4.5). The fields are public and change in many places, so nothing counts
    // the changes: the key is made from what is there.
    
    /// Tells this object from every other there has been.
    quint64 instance() const { return m_instance; }
    
    /**
     * @brief Differs whenever render() would draw something else.
     * 
     * Not for another position, visibility or rotation, unless it changes more
     * than where the same picture goes.
     * 
     * A subclass that draws from another field must add it here
     * (ObjectPictureTests checks each of them).
     */
    virtual size_t pictureKey() const = 0;
    
    /// What render() covers without the rotation. Page coordinates.
    virtual QRectF pictureBounds() const { return boundingRect(); }
    
    /// How far render() turns that around the centre of boundingRect(), in degrees.
    virtual qreal pictureRotation() const { return rotation; }
    
    /// An object of its own that render() draws the same, for another thread.
    /// (Except a loaded ImageObject: there, take its pixmap().)
    virtual std::unique_ptr<InsertedObject> pictureCopy() const = 0;
    
    /**
     * @brief The object as it belongs in an exported PDF, where render() draws it.
     * @param darken The export makes light ink dark, for printing. Whatever is
     *        light on dark has to become dark on light with it.
     * @return nullptr if it has no place there: it only means something in the
     *         app, or the exporter writes it in a way of its own.
     */
    virtual std::unique_ptr<InsertedObject> exportCopy(bool darken) const
    {
        Q_UNUSED(darken);
        return pictureCopy();
    }
    
    /// How it looks where ink is turned around (PaperLook::turned). Itself if there is nothing
    /// to turn, like in a picture. Otherwise good until it changes.
    const InsertedObject& shown(bool turned) const;
    
    /// Whether it has colours that turnInk() changes.
    virtual bool hasInk() const { return false; }
    /// All of its colours to those of the other kind of paper (DarkPaper::turned), for an
    /// object that comes from a page with another PaperLook. @p shown: only for shown().
    virtual void turnInk(bool shown = false) { Q_UNUSED(shown); }
    
    /// Settle a size that follows from the content, as render() would.
    virtual void prepareLayout() const {}
    
    /// render() at 100 %, as if it weren't rotated.
    void renderUpright(QPainter& painter, bool withoutText = false) const;
    
    // ===== Common Helpers =====
    
    /**
     * @brief Get the layer affinity.
     * @return Layer index this object renders after (-1 = below all layers).
     */
    int getLayerAffinity() const { return layerAffinity; }
    
    /**
     * @brief Set the layer affinity.
     * @param affinity Layer index this object should render after (-1 = below all layers).
     * 
     * Note: Changing affinity requires updating the containing Page's affinity map.
     * Use Page::updateObjectAffinity() to properly re-group the object.
     */
    void setLayerAffinity(int affinity)
    {
        layerAffinity = affinity;
        missingLayer.clear();
    }
    
    /**
     * @brief Get the bounding rectangle of this object.
     * @return Rectangle from position with size.
     */
    QRectF boundingRect() const {
        return QRectF(position, size);
    }
    
    /// The upright rectangle around @p rect after turning it around its centre.
    static QRectF turned(const QRectF& rect, qreal degrees);
    /// What the object covers, with its rotation.
    QRectF coveredRect() const { return turned(boundingRect(), rotation); }
    
    /**
     * @brief Set position and size from a bounding rectangle.
     * @param rect The new bounding rectangle.
     */
    void setBoundingRect(const QRectF& rect) {
        position = rect.topLeft();
        size = rect.size();
    }
    
    /**
     * @brief Get the center point of this object.
     * @return Center point in page coordinates.
     */
    QPointF center() const {
        return position + QPointF(size.width() / 2.0, size.height() / 2.0);
    }
    
    /**
     * @brief Move the object by a delta.
     * @param delta The offset to move by.
     */
    void moveBy(const QPointF& delta) {
        position += delta;
    }
    
    // ===== Factory Method =====
    
    /**
     * @brief Create an InsertedObject from JSON (factory method).
     * @param obj JSON object containing object data (must have "type" field).
     * @return Unique pointer to the created object, or nullptr if there is no type.
     * 
     * This factory reads the "type" field and creates the appropriate subclass.
     * New object types should be registered here. For all others there is
     * UnknownObject.
     */
    static std::unique_ptr<InsertedObject> fromJson(const QJsonObject& obj);

protected:
    /// Whether toJson() may write a field of this name. All others are kept as
    /// they were read. Subclasses add theirs to the base's.
    virtual bool knowsField(const QString& name) const;
    
    /// The files that follow from this object's own fields.
    virtual QStringList ownAssets() const { return {}; }
    
    /// To write @p name again as it was read, though this class knows it.
    void keepField(const QString& name, const QJsonValue& value) { m_unknown.insert(name, value); }
    
    /// What was read and not understood.
    const QJsonObject& unknownFields() const { return m_unknown; }
    
    /// render() of something with text, which an editor shows in its place.
    virtual void renderWithoutText(QPainter& painter, qreal zoom) const { render(painter, zoom); }
    
    
    /// For pictureCopy(): the common fields.
    void copyPictureTo(InsertedObject& copy) const;

private:
    friend class FutureNotebookTests;
    Q_DISABLE_COPY_MOVE(InsertedObject)
    void keepUnknown(const QJsonObject& obj);
    static quint64 nextInstance();
    const quint64 m_instance = nextInstance();
    QJsonObject m_unknown;
    QStringList m_otherAssets;   ///< Listed in the file, but not in ownAssets()
    mutable std::unique_ptr<InsertedObject> m_turned;  ///< See shown()
    mutable size_t m_turnedOf = 0;                     ///< The pictureKey() it was made of
};
