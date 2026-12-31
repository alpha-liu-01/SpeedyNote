#pragma once

#include <QtGlobal>

// ============================================================================
// ToolType - Available drawing/editing tools
// ============================================================================
// Part of the new SpeedyNote document architecture
// All tools are vector-based with full undo/redo support.
// ============================================================================

/**
 * @brief Available drawing and editing tools.
 * 
 * All tools work with vector strokes stored in VectorLayer.
 * The pixmap-based tools from the old InkCanvas are obsolete.
 */
enum class ToolType {
    Pen,        ///< Vector pen - pressure-sensitive drawing with undo support
    Marker,     ///< Vector marker - semi-transparent strokes
    Eraser,     ///< Vector eraser - stroke-based removal
    Highlighter,///< Vector highlighter - highlight blend mode (Phase 2B)
    Lasso,      ///< Selection tool - select and manipulate strokes (Phase 2B)
    ObjectSelect,///< Object selection tool - select and manipulate inserted objects (Phase O2)
    Pan,        ///< Hand tool - click-drag to pan the viewport
    Laser       ///< Laser pointer - glows for a moment, never part of the notebook
};

/// What the eraser does
enum class EraserMode {
    Normal,       ///< Whole-stroke eraser: touching a stroke deletes all of it
    Partial,      ///< Split eraser: removes only the stretch the disc covered
    Lasso,        ///< Draw a region, delete all strokes touching it on release
    LassoPartial  ///< Draw a region, cut strokes at its edge and keep the rest
};

/// What a highlight looks like. The numbers are stored in the settings and match
/// HighlightRegion::Style. None is no longer offered: selecting text without
/// highlighting it is a switch of its own.
enum class HighlightStyle {
    None = 0,
    Cover = 1,            ///< A thick line over the text
    Underline = 2,        ///< A thin line below each line of text
    DottedUnderline = 3,  ///< Round dots below each line of text
};

/// Where the highlighter finds text: in the PDF, or in what OCR has read, which
/// works on any page that has been scanned. The numbers are stored.
enum class HighlighterMode { Pdf = 0, Ocr = 1 };

/// What fingers may do to the view. The numbers are stored.
enum class TouchGestureMode {
    Disabled,
    YAxisOnly,  ///< Scroll up and down, no zoom
    Full        ///< Scroll and zoom
};

// Qt5 does not auto-generate qHash for enum class types used as QHash keys.
// Qt6 provides it automatically via QHashPrivate::Stores enum specialization.
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#include <QtCore/qhashfunctions.h>
inline uint qHash(ToolType key, uint seed = 0) noexcept
{
    return qHash(static_cast<int>(key), seed);
}
#endif
