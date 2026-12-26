#pragma once

// ============================================================================
// LatexMath - native TeX-math typesetter for markdown note previews
// ============================================================================
// MathJax-style math input in markdown notes uses ordinary TeX delimiters
// ($...$, $$...$$, \(...\), \[...\]) and TeX math commands.  The note preview
// is a QTextBrowser (QTextDocument); Qt's rich text engine has no TeX or
// MathML support, and a JavaScript MathJax runtime is not available on every
// target platform.  This module parses the common TeX math subset and paints
// it with QPainter into a transparent image that the preview embeds inline.
// ============================================================================

#include <QColor>
#include <QFont>
#include <QImage>
#include <QSizeF>
#include <QString>

namespace LatexMath {

struct RenderResult {
    QImage image;
    QSizeF logicalSize;   ///< Size in logical (unscaled) pixels.
    qreal ascent = 0.0;   ///< Distance from image top to formula baseline.
    qreal descent = 0.0;  ///< Distance from formula baseline to image bottom.
    bool ok = false;
    QString error;
};

/**
 * @brief Render a TeX math formula into a transparent image.
 *
 * @param source           TeX source without the surrounding delimiters.
 * @param baseFont         Font whose pixel size sets the math size.
 * @param color            Ink color.
 * @param displayStyle     Use display limits for big operators.
 * @param maxWidth         If positive, scale the formula down to this width.
 * @param devicePixelRatio Supersampling factor for the rasterized image.
 */
RenderResult render(const QString& source,
                    const QFont& baseFont,
                    const QColor& color,
                    bool displayStyle = false,
                    qreal maxWidth = -1.0,
                    qreal devicePixelRatio = 3.0);

} // namespace LatexMath
