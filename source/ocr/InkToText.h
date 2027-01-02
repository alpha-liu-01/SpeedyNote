#pragma once

// ============================================================================
// InkToText - handwriting becomes text boxes
// ============================================================================
// From the lines that were read (InkText) and their strokes: lines that belong together
// become one box, in the same place, with the size, the colours, the indents and the line
// breaks of the ink. Formulas stay formulas.
//
// What wasn't read isn't touched, like drawings and underlines. Nor are formulas that only the
// small engine has read: of a fraction it sees the letters, but not how they stand.
// ============================================================================

#include "InkText.h"
#include "../objects/TextBoxObject.h"
#include "../strokes/VectorStroke.h"

#include <QHash>
#include <QString>
#include <QVector>

#include <memory>
#include <vector>

namespace InkToText {

struct Look {
    QString font;          ///< Empty: that of the system
    bool onlyWhole = false;///< Lines of which something is missing stay ink
    double paperLine = 0;  ///< How far the lines of the paper are apart. 0: it has none
    double wide = 0;       ///< Of the paper: no line goes beyond it. 0: it has no end
};

struct Made {
    std::unique_ptr<TextBoxObject> box;  ///< Its place is that of the strokes: on the page, or in the document
    QVector<int> strokes;                ///< What it stands for
};

/// @p numberOf: which stroke has an id. Words of whose ink not everything is there stay ink.
/// @p formulas: how many lines stayed ink because they would have to be read thoroughly
std::vector<Made> made(const QVector<VectorStroke>& strokes, const QHash<QString, int>& numberOf, const QVector<InkLine>& lines, const Look& look, int* formulas = nullptr);

} // namespace InkToText
