#pragma once

// UndoAction: one undoable step, made by the tool controllers, kept and applied by
// the DocumentSession.

#include "Document.h"
#include "../objects/HighlightRegion.h"
#include "../objects/TextBoxObject.h"  // TextBoxState
#include "../strokes/Says.h"
#include "../strokes/VectorStroke.h"

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QPointF>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <memory>

class StepsOnDisk;

// ============================================================================
// UndoAction - Unified undo action for both paged and edgeless modes
// ============================================================================

/**
 * @brief Represents a single undoable action, used in both paged and edgeless modes.
 *
 * In paged mode each stroke has exactly one segment (its page). In edgeless mode
 * a stroke may span multiple tiles, producing multiple segments.  The undo/redo
 * loop iterates segments identically regardless of mode.
 *
 * Memory bound: MAX_UNDO actions. Most actions are compact; an unpersisted
 * clipboard image can temporarily retain a shared full-resolution snapshot
 * so undo/redo remains lossless if its background asset write fails.
 */
struct UndoAction {
    enum Type {
        // ===== Stroke types =====
        AddStroke,
        RemoveStroke,
        RemoveMultiple,
        TransformSelection,
        RecolorStrokes,         ///< In-place color change for a set of strokes (preserves z-order, alpha)
        ErasePartial,           ///< Split eraser: original stroke replaced by its surviving fragments

        // ===== Object types =====
        ObjectInsert,
        ObjectDelete,
        ObjectMove,
        ObjectAffinityChange,
        ObjectResize,
        ObjectTextEdit,
        ObjectRegionChange,     ///< A LinkObject's highlight region was re-ranged by Adjust
        LinkChange,             ///< What is attached to one or more LinkObjects, or text of a note
        CorrectInk,             ///< Somebody typed what handwriting says, see Says
        RemakeInk,              ///< Ink was tidied, or became text, or is as it was written again: strokes and objects
        RemakeAllInk,           ///< The same for a whole notebook, see StepsOnDisk

        // ===== Page-structure types (Plan A2) =====
        PageDelete,             ///< One or more whole pages removed; undo restores them

        // ===== Page-structure types (Plan B) =====
        PageInsert,             ///< One or more whole pages inserted; undo removes them
        PageMove                ///< Pages got another place in the order
    };

    /**
     * @brief Whether undoing/redoing @p type can change text-box text or layout.
     *
     * Search caches match rectangles produced by the text-box layout engine, so
     * they must be dropped whenever this returns true. Erring towards true only
     * costs a cache rebuild; erring the other way leaves stale hits on screen.
     */
    static bool affectsTextLayout(Type type) {
        switch (type) {
        case ObjectInsert:
        case ObjectDelete:
        case ObjectMove:
        case ObjectResize:
        case ObjectTextEdit:
        case RemakeInk:
        case PageDelete:
        case PageInsert:
        case PageMove:
            return true;
        default:
            return false;
        }
    }

    /// Whether the text that is recognized may be another one after it.
    static bool affectsInk(Type type) {
        return type == AddStroke || type == RemoveStroke || type == RemoveMultiple
            || type == TransformSelection || type == ErasePartial || type == CorrectInk
            || type == RemakeInk;
    }

    Type type = AddStroke;
    int layerIndex = 0;

    /**
     * @brief Snapshot of a deleted page for PageDelete undo (Plan A2).
     *
     * Stores the page's serialized JSON (via Page::toJson, which captures
     * background, pdfSourceId, layers, objects, bookmarks; images embed a
     * base64 fallback) plus the notebook index it occupied. Restored in
     * ascending index order on undo, re-removed in descending order on redo.
     */
    struct DeletedPageSnapshot {
        int index = -1;         ///< Notebook page index the page occupied
        QJsonObject pageJson;   ///< Page::toJson() snapshot
        QString previousUuid;   ///< Page before it, empty if it was the first
    };

    // Page-structure payload (grouped: a batch delete/import pushes one action).
    // For PageDelete the snapshots are the removed pages; for PageInsert they are
    // the inserted pages (both use the same {index, pageJson} shape).
    QVector<DeletedPageSnapshot> deletedPages;
    int focusPageIndex = 0;     ///< Page to focus after undo/redo of a PageDelete

    /// PageMove: which page it came after, before and now. Empty: it was the first.
    /// In the order they have on that side, so that one can follow the other.
    struct MovedPage {
        QString uuid;
        QString after;
    };
    QVector<MovedPage> movedFrom;
    QVector<MovedPage> movedTo;

    /**
     * @brief A stroke segment residing in a single container (page or tile).
     *
     * pageIndex is used in paged mode; tileCoord is used in edgeless mode.
     */
    struct StrokeSegment {
        int pageIndex = -1;
        QString pageUuid;  ///< Which page that is, see DocumentSession::push()
        Document::TileCoord tileCoord = {0, 0};
        VectorStroke stroke;
        /// Layer this stroke lives in. -1 means "use the action's layerIndex".
        /// Needed once one action can span several containers (an eraser drag
        /// across pages), each with its own active layer.
        int layerIndex = -1;
        QString layerId;  ///< Which layer that is, see DocumentSession::push()
        /// Draw-order slot in the layer, or -1 to append on top. ErasePartial
        /// records it so undo/redo put fragments back where they were instead
        /// of lifting them above everything drawn later.
        int zIndex = -1;
    };

    // Single-stroke actions
    QVector<StrokeSegment> segments;

    // TransformSelection compound actions
    QVector<StrokeSegment> removedSegments;
    QVector<StrokeSegment> addedSegments;

    /// RemakeInk: text that came or went with them
    struct ChangedObject {
        int pageIndex = -1;
        QString pageUuid;  ///< Which page that is, see DocumentSession::push()
        Document::TileCoord tileCoord = {0, 0};
        QString id;
        QJsonObject data;
    };
    QVector<ChangedObject> removedObjects, addedObjects;
    /// RemakeAllInk
    std::shared_ptr<StepsOnDisk> steps;

    /// CorrectInk: for each of `segments`, whose strokes only have an id
    QVector<Says> saysBefore, saysAfter;

    // RecolorStrokes: target color. Each per-segment stroke snapshot in
    // `segments` carries the OLD color; redo applies `recolorNewColor` while
    // preserving each stroke's existing alpha (so marker / highlighter
    // opacity is kept).
    QColor recolorNewColor;
    /// For see-through strokes, which have the same colour on every paper (DarkPaper.h)
    QColor recolorNewMarker;
    /// The colour of a stroke on the wanted side, if it has @p current now and had
    /// @p old before.
    QColor recolored(const QColor& current, const QColor& old, bool back) const {
        if (back) return old;
        QColor color = current.alpha() < 255 ? recolorNewMarker : recolorNewColor;
        color.setAlpha(current.alpha());
        return color;
    }

    /// Pages of a paged document that it changes.
    QSet<int> pages() const {
        QSet<int> result;
        for (const auto* list : {&segments, &removedSegments, &addedSegments})
            for (const StrokeSegment& segment : *list) result.insert(segment.pageIndex);
        for (const auto* list : {&removedObjects, &addedObjects})
            for (const ChangedObject& object : *list) result.insert(object.pageIndex);
        for (const ChangedLink& link : links) result.insert(link.pageIndex);
        result << objectPageIndex << objectOldPageIndex << objectNewPageIndex;
        result.remove(-1);
        return result;
    }

    // ===== Object fields =====
    int objectPageIndex = -1;                      ///< Container page (paged mode)
    Document::TileCoord objectTileCoord = {0, 0};  ///< Container tile (edgeless mode)
    QJsonObject objectData;
    QImage objectImageSnapshot;                       ///< Shared full-resolution recovery pixels
    QByteArray objectImageEncodedData;                ///< Original file bytes, when available
    QByteArray objectImageFormat;                     ///< Safe original format/extension
    QString objectId;
    QPointF objectOldPosition;
    QPointF objectNewPosition;
    int objectOldPageIndex = -1;                   ///< Cross-page move: source page
    int objectNewPageIndex = -1;                   ///< Cross-page move: destination page
    QString objectPageUuid;                        ///< Which pages these are, see DocumentSession::push()
    QString objectOldPageUuid;
    QString objectNewPageUuid;
    Document::TileCoord objectOldTile = {0, 0};    ///< Cross-tile move: source tile
    Document::TileCoord objectNewTile = {0, 0};    ///< Cross-tile move: destination tile
    int objectOldAffinity = -1;
    int objectNewAffinity = -1;
    QSizeF objectOldSize;
    QSizeF objectNewSize;
    qreal objectOldRotation = 0.0;
    qreal objectNewRotation = 0.0;
    bool objectOldAspectLock = true;
    bool objectNewAspectLock = true;
    /// ObjectResize only carries a text-box state when the object is one;
    /// ObjectTextEdit always does.
    bool objectHasTextBoxState = false;
    TextBoxState objectOldTextBoxState;
    TextBoxState objectNewTextBoxState;

    /// ObjectRegionChange: the annotation's highlight geometry before/after an
    /// Adjust session. position/size are carried in objectOld/NewPosition and
    /// objectOld/NewSize, since re-ranging moves the region's bounding box.
    HighlightRegion objectOldRegion;
    HighlightRegion objectNewRegion;
    /// Also carried because recolouring the mark re-derives the badge tint from
    /// it, so the two have to travel together. Equal on both sides for an
    /// Adjust session, which only moves geometry.
    QColor objectOldIconColor;
    QColor objectNewIconColor;

    /// LinkChange: all of a LinkObject, before and after. Several if both ends of a link are.
    struct ChangedLink {
        int pageIndex = -1;
        QString pageUuid;  ///< Which page that is, see DocumentSession::push()
        Document::TileCoord tileCoord = {0, 0};
        QString id;
        QJsonObject before;
        QJsonObject after;
    };
    QVector<ChangedLink> links;
    /// Files of notes that come or go with it, or are changed: LinkChange, ObjectDelete.
    /// Null: there is none on that side.
    struct ChangedNote {
        QString id;
        QByteArray before;
        QByteArray after;
    };
    QVector<ChangedNote> notes;
};
