#pragma once

// ============================================================================
// SelectionHandles - sizes of the transform handles on selections
// ============================================================================
// Part of the R1 viewport split (docs/private/R1_VIEWPORT_SPLIT_SUBPLAN.md).
// Shared by the lasso selection (LassoController) and the object selection
// (still in DocumentViewport), so both draw and hit-test the same handles.
// ============================================================================

#include <QLineF>
#include <QPointF>
#include <QRectF>
#include <QtGlobal>

namespace SelectionHandles {

/// Drawn size of a handle, in viewport pixels.
constexpr qreal kVisualSize = 8.0;
/// Hit area of a handle, in viewport pixels (touch-friendly).
constexpr qreal kHitSize = 20.0;
/// The same for a finger.
constexpr qreal kFingerSize = 44.0;
/// Drawn size where fingers use them (the new UI).
constexpr qreal kFingerVisualSize = 12.0;
/// How far beside a thing a finger still means it, in viewport pixels.
constexpr qreal kFingerSlack = 8.0;
/// Distance of the rotation handle above the top edge, in viewport pixels.
constexpr qreal kRotateOffset = 25.0;

/// Does @p pos take hold of the handle @p at of @p box? All in viewport pixels, before turning.
/// A finger reaches further, but into a small box only a quarter of it, or nothing would be
/// left to move it by.
inline bool grabs(QPointF pos, QPointF at, const QRectF& box, bool finger)
{
    if (QLineF(pos, at).length() > (finger ? kFingerSize : kHitSize) / 2.0) {
        return false;
    }
    if (!finger || !box.contains(pos)) {
        return true;
    }
    const auto within = [](qreal way, qreal length) { return qAbs(way) <= qMin(kFingerSize / 2.0, length / 4.0); };
    const bool side = qFuzzyCompare(1 + at.x(), 1 + box.left()) || qFuzzyCompare(1 + at.x(), 1 + box.right());
    const bool edge = qFuzzyCompare(1 + at.y(), 1 + box.top()) || qFuzzyCompare(1 + at.y(), 1 + box.bottom());
    return (!side || within(pos.x() - at.x(), box.width())) && (!edge || within(pos.y() - at.y(), box.height()));
}

}  // namespace SelectionHandles
