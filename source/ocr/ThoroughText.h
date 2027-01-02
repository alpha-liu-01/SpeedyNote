#pragma once

// ============================================================================
// ThoroughText - what the large model said, made into the text of our lines
// ============================================================================
// The model answers with a text for a picture of one or more lines, with formulas in LaTeX
// and now and then a whole row as one formula. Here it becomes rows with formulas as $…$,
// each row finds its line, and each word its place in the ink.
//
// It is not always right: it may leave a line out, repeat itself or make something up. What
// the small engine has read is there to compare with, and stays where there is doubt.
// ============================================================================

#include "InkText.h"
#include "InkWords.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace ThoroughText {

/// As it comes from the model. May end within a character
struct Piece {
    QByteArray text;
    float sure = 1;
};

/// What a line says
struct Said {
    QString text;
    QVector<float> sure;   ///< Of each character, 0 to 1

    double log() const;    ///< The mean logarithm of that: 0 is as sure as can be
    bool operator==(const Said& o) const { return text == o.text && sure == o.sure; }
};

/// The rows of an answer that say something
QVector<Said> rows(const QVector<Piece>& pieces);

/// For comparing: without spaces, commands and signs of LaTeX, upper and lower case
QString plain(const QString& text);
/// A formula as one sees it, for searching: x2+1=5 for $x^2+1=5$
QString seen(const QString& formula);
/// 0: the same, 1: nothing in common
double apart(const QString& a, const QString& b);

/// Which row belongs to which line, in the same order, by what the small engine has read. -1: none
QVector<int> match(const QVector<Said>& rows, const QStringList& lines);
/// What each line says. Also if several lines came in one row. Empty: nothing was said about it
QVector<Said> divide(const QVector<Said>& rows, const QStringList& lines);

/// Not written by anybody: letters of a script among others, or the same again and again
bool isInvented(const QString& text);
/// The line should be looked at by itself
bool isDoubtful(const Said& said, const QString& small);
/// After that: better keep what the small engine has read
bool isWorse(const Said& said, const QString& small);

/// Words, single characters of Chinese and Japanese, and whole formulas
QStringList split(const QString& text);
/// Is this word a formula?
bool isFormula(const QString& word);

/// The words of @p said where they stand in the line. What only the small engine (@p small) has seen stays.
/// @p strokes: from where to where each goes, all within @p whole
QVector<InkWord> lay(const Said& said, const QVector<InkWord>& small, const QVector<InkWords::Span>& strokes, const InkWords::Span& whole);

} // namespace ThoroughText
