#pragma once

// ============================================================================
// InkWords - which ink is which word of a line?
// ============================================================================
// Used for what an engine has read, which is only roughly placed, and for what a person
// types instead (InkCorrection).
// ============================================================================

#include <QString>
#include <QStringList>
#include <QVector>

#include <utility>

namespace InkWords {

/// A part of the line, from its beginning
using Span = std::pair<double, double>;

/// Words, and single characters of Chinese and Japanese. A space that wouldn't be there by
/// itself (InkText::isApart) stays at the end of the word before it.
QStringList split(const QString& text);

/// Where these words are, if they fill @p whole: by their length, and then to the gaps of
/// the ink (@p strokes) that are close by.
QVector<Span> guess(const QStringList& words, const QVector<Span>& strokes, const Span& whole);

/// To which word each stroke belongs. There has to be a word.
QVector<int> assign(const QVector<Span>& strokes, const QVector<Span>& words);

/// Around those strokes that belong to the word, or as it was if none does
QVector<Span> fitted(const QVector<Span>& words, const QVector<Span>& strokes, const QVector<int>& wordOf);

} // namespace InkWords
