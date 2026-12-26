#pragma once

// ============================================================================
// MarkdownMath - TeX math spans in markdown note previews
// ============================================================================
// MathJax-style math is written inline in markdown with the usual TeX
// delimiters:
//   $...$      \(...\)      inline math
//   $$...$$    \[...\]      display math
//   \begin{equation}...\end{equation}  display environments
//
// The note editor stores the source verbatim; the preview converts those
// spans to TeX math images before handing the rest of the note to Qt's
// Markdown renderer.
// ============================================================================

#include <QColor>
#include <QFont>
#include <QString>
#include <QTextDocument>
#include <QVector>

namespace MarkdownMath {

struct FormulaSpan {
    int start = 0;          ///< Start offset in the markdown source.
    int end = 0;            ///< End offset (exclusive) in the markdown source.
    QString latex;          ///< Formula source (without outer delimiters).
    bool display = false;   ///< Display-style formula.
    bool standalone = false;///< Display formula occupying its own block.
};

/**
 * @brief Locate TeX math spans in markdown source.
 *
 * Fenced code blocks, inline code spans and escaped dollars are ignored.
 */
QVector<FormulaSpan> findFormulas(const QString& markdown);

/**
 * @brief Render markdown into @p document with TeX math spans typeset.
 *
 * @param document        Target QTextDocument (cleared and replaced).
 * @param markdown        Markdown note source.
 * @param baseFont        Font used for math sizing and rendering.
 * @param textColor       Ink color for formulas.
 * @param maxDisplayWidth Maximum width for standalone display formulas
 *                        (<= 0 disables scaling).
 */
void renderMarkdown(QTextDocument* document,
                    const QString& markdown,
                    const QFont& baseFont,
                    const QColor& textColor,
                    qreal maxDisplayWidth = -1.0);

} // namespace MarkdownMath
