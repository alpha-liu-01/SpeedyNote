#pragma once

// ============================================================================
// CanvasContainer - one page or one edgeless tile in the view (R1 Q1.3)
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Pages and edgeless tiles are both Page objects with an origin in document
// space; the camera and the scene work on containers so only layout and
// creation need to know which kind they hold.
// ============================================================================

#include "../core/Document.h"  // Document::TileCoord

#include <QPointF>
#include <QSizeF>

class Page;

struct CanvasContainer {
    enum class Kind { Page, Tile };

    Kind kind = Kind::Page;
    int pageIndex = -1;                ///< Kind::Page: index in the document
    Document::TileCoord tile{0, 0};    ///< Kind::Tile: tile coordinate
    QPointF originDoc;                 ///< Top-left in document coordinates
    QSizeF size;                       ///< Layout size (pages) or tile size
    Page* content = nullptr;           ///< Resolved by the scene build; null for an empty tile
};
