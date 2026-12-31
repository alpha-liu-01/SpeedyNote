#pragma once

#include "HighlightRegion.h"
#include "InsertedObject.h"
#include <QColor>
#include <QUrl>
#include <QPainter>
#include <QPixmap>
#include <QJsonArray>
#include <QVector>
#include <memory>

/**
 * @brief One thing attached to a LinkObject: a note, a link or a place.
 */
struct LinkSlot {
    enum class Type {
        Empty,      ///< Slot is unused
        Position,   ///< Links to a page position (pageUuid + coordinates) or edgeless position
        Url,        ///< Links to an external URL
        Markdown,   ///< Links to a markdown note (by ID)
        Unknown     ///< Something only a newer version knows; all of it is in `unknown`
    };
    
    Type type = Type::Empty;
    
    // Position link data (paged mode)
    QString targetPageUuid;
    QPointF targetPosition;      ///< Page-local coordinates for paged, document coordinates for edgeless
    
    // Position link data (edgeless mode)
    bool isEdgelessTarget = false;  ///< True if linking to an edgeless document position
    int edgelessTileX = 0;          ///< Target tile X coordinate (for edgeless)
    int edgelessTileY = 0;          ///< Target tile Y coordinate (for edgeless)
    
    /**
     * @brief The LinkObject this position link points at, when it points at one.
     *
     * Navigation runs off the coordinates above; this is the correction applied
     * on arrival, so a link keeps working after its target is dragged. Empty for
     * a link to a bare coordinate, which is every position link written before
     * pairing existed, including the back-links that copying an annotation used
     * to produce. Such a link still loads and still navigates; it just lands
     * where its destination was rather than where it is.
     */
    QString targetObjectId;
    
    /**
     * @brief Which of the target's slots is this link's partner, or -1.
     *
     * A pairing spends a slot at each end, and clearing one end releases the
     * other -- which needs to name the far slot, not just the far object. The
     * object id alone is ambiguous once the same two annotations are paired
     * twice, since then several of the target's slots point back here.
     *
     * -1 means "no known partner": a one-way link, or one whose far end has
     * already been cleared.
     */
    int targetSlotIndex = -1;
    
    // URL link data
    QString url;
    
    // Markdown link data
    QString markdownNoteId;
    
    /// What a newer version stored with it
    QJsonObject unknown;
    
    // Serialization
    QJsonObject toJson() const;
    static LinkSlot fromJson(const QJsonObject& obj);
    
    bool isEmpty() const { return type == Type::Empty; }
    void clear() { *this = LinkSlot(); }
};

/**
 * @brief An annotation: a list of things attached to it, plus an optional highlight.
 *
 * "Annotation" is the user-facing word for this class. A LinkObject whose
 * @ref region is empty is a standalone link icon; one whose region is non-empty
 * is a highlight. Same class, same lifetime, same controls -- "standalone" is
 * not a special case.
 *
 * LinkObject is created:
 * - Automatically when highlighting PDF or OCR text (description = extracted
 *   text, region = the selected line rects)
 * - Manually via ObjectSelect tool (description empty or user-entered, region
 *   empty)
 *
 * What is attached, as many as one likes:
 * - A position in the document (page + coordinates)
 * - An external URL
 * - A markdown note
 *
 * Until beta1 there were three slots, some of them empty. Files still have at least
 * three, and what is attached keeps its number, as the other end of a link between two
 * annotations names it.
 *
 * Geometry contract:
 * - Empty region: `position` is the icon's top-left and `size` is 24x24, which
 *   is how every LinkObject saved before regions existed still behaves.
 * - Non-empty region: `position`/`size` are the region's bounding box, and the
 *   icon becomes a badge derived from `position` (see @ref iconRect).
 */
class LinkObject : public InsertedObject {
public:
    static constexpr int SLOT_COUNT = 3;      ///< There are always that many, for the old UI
    static constexpr qreal ICON_SIZE = 24.0;  ///< Icon size at 100% zoom
    static constexpr qreal ICON_GAP = 4.0;    ///< Padding between badge and region
    
    // Content
    QString description;    ///< Extracted text or user description
    QColor iconColor = QColor(100, 100, 100, 180);  ///< Icon tint color
    
    /**
     * @brief True when the user typed this description themselves.
     *
     * A highlight's description is auto-filled with the selected text, so mere
     * non-emptiness cannot distinguish "worth opening" from "auto-derived".
     * This flag drives both the icon badge (@ref shouldShowIcon) and the
     * scroll-bar marker filter.
     */
    bool descriptionUserEdited = false;
    
    /// Optional highlight geometry. Empty for a standalone link icon.
    HighlightRegion region;

    /**
     * @brief Whether an object is an annotation: a link that marks text.
     *
     * Its geometry belongs to the text it marks, which is why it refuses to be
     * dragged, resized or rotated. A link with an empty region is a standalone
     * icon rather than an annotation, and moves as freely as any other object.
     */
    static bool isAnnotation(const InsertedObject* obj)
    {
        const auto* link = dynamic_cast<const LinkObject*>(obj);
        return link && !link->region.isEmpty();
    }
    
    /// What is attached, and empty ones between. Never fewer than SLOT_COUNT.
    QVector<LinkSlot> linkSlots = QVector<LinkSlot>(SLOT_COUNT);

    /// Its card stays open beside the page (beta1 5.2b).
    bool pinned = false;
    /// On a canvas without edges: where that card is, from `position`. Null: next to it.
    QPointF pinnedAt;
    
    // Constructor
    LinkObject();
    
    // InsertedObject interface
    void render(QPainter& painter, qreal zoom) const override;
    QString type() const override { return QStringLiteral("link"); }
    QJsonObject toJson() const override;
    void loadFromJson(const QJsonObject& obj) override;
    /// Annotations have the size of the text they mark, or of the icon.
    bool hasHandles() const override { return false; }
    bool containsPoint(const QPointF& pt) const override;
    size_t pictureKey() const override;
    QRectF pictureBounds() const override;
    qreal pictureRotation() const override { return 0.0; }
    std::unique_ptr<InsertedObject> pictureCopy() const override;
    /// Of the highlight. The sign has a colour that can be seen on any paper.
    bool hasInk() const override { return !region.isEmpty(); }
    void turnInk(bool shown = false) override;
    /// Highlights and web addresses become PDF annotations; the badge is for the app.
    std::unique_ptr<InsertedObject> exportCopy(bool) const override { return nullptr; }
    
    // LinkObject-specific methods
    int filledSlotCount() const;
    bool hasEmptySlot() const;
    int firstEmptySlotIndex() const;
    /// To the end of the list. @return its number
    int attach(const LinkSlot& thing);
    /// The others keep their numbers.
    void detach(int index);
    
    // ===== Highlight region =====
    
    /**
     * @brief Adopt a highlight region given in page (or tile) coordinates.
     *
     * The one well-defined rebase operation: `position` becomes the rects'
     * bounding-box top-left, `size` becomes its size, and the rects are stored
     * relative to it. Passing an empty list clears the region and restores the
     * icon-sized bounds.
     *
     * @param pageRects Per-line rects in the same space as `position`.
     */
    void setRegionFromPageRects(const QVector<QRectF>& pageRects);
    
    /// The region's rects translated back into page (or tile) coordinates.
    QVector<QRectF> regionRectsInPageSpace() const;
    
    /**
     * @brief Bounds of the icon badge, in page (or tile) coordinates.
     *
     * With an empty region `position` *is* the icon anchor. With a region the
     * badge sits in the margin to the left of the highlight, outside
     * `boundingRect()`, so the selection chrome and the floating control bar
     * anchor to the mark itself rather than to the badge.
     */
    QRectF iconRect() const;
    
    /**
     * @brief Whether the icon badge is drawn.
     *
     * A highlight with no attachments is just a highlight, so the badge only
     * appears when there is something worth opening. An empty-region annotation
     * always shows it: the badge is its only handle, and hiding it would strand
     * the annotation in the file with no way to reach it.
     */
    bool shouldShowIcon() const;
    
    /// Where render() puts the badge at 100 %: on whole units.
    QRectF drawnIconRect() const { return QRectF(iconRect().topLeft().toPoint(), iconRect().size()); }
    
    /// The badge, @p size pixels wide. The last one is kept.
    QPixmap icon(qreal size) const { return tintedIcon(iconColor, size); }
    
protected:
    bool knowsField(const QString& name) const override;
    QStringList ownAssets() const override;
    
private:
    /// Paint the highlight rects for the current style.
    void renderRegion(QPainter& painter, qreal zoom) const;
    
    // Icon rendering (lazy-loaded to avoid QPixmap before QApplication)
    static const QPixmap& iconPixmap();
    void ensureIconLoaded() const;  // Kept for API compatibility, now empty
    QPixmap tintedIcon(const QColor& color, qreal size) const;
    
    // Render cache to avoid recreating tinted icon every frame
    mutable QPixmap m_cachedTintedIcon;
    mutable QColor m_cachedColor;
    mutable qreal m_cachedSize = 0.0;
};

