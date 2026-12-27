#pragma once

// ============================================================================
// ThemeIcons - the icons of a style, and what is soft around its surfaces
// ============================================================================
// SVG files in one colour, which is put in when they are drawn. They may come from
// strangers: only shapes are taken over from them, nothing that could load a file or
// run (alpha3 7.3).
//
// Any thread.
// ============================================================================

#include "Style.h"

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QString>
#include <QVector>

namespace ThemeIcons {

/// The shapes in an SVG file, with @p color where it has "currentColor" or #232629,
/// which is what icons are drawn in. Empty if it is no SVG file, or a strange one.
QByteArray shapes(const QByteArray& svg, const QColor& color);

/// Draws the icon in the middle of a square, @p size in pixels. Null if there is none.
QImage draw(const QString& file, const QColor& color, int size);

/// The shadow of a rounded shape, to be stretched from its middle. In pixels of @p dpr.
/// The shape itself is empty; around it are kShadowRoom logical pixels on each side.
inline constexpr int kShadowRoom = 48;
QImage shadow(const QVector<Style::Shadow>& layers, int corner, qreal dpr);

} // namespace ThemeIcons
