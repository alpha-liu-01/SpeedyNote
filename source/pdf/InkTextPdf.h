#pragma once

// ============================================================================
// InkTextPdf - the text of handwriting in an exported PDF
// ============================================================================
// What was read lies invisible on the ink, word by word and as slanted as the line. So every
// viewer finds it, and it can be selected and copied there.
//
// It has a font of its own, in which each character is an empty box, half as wide as high.
// Each word is stretched to be as long as its ink.
// ============================================================================

#include "../ocr/InkText.h"

#include <QByteArray>
#include <QHash>
#include <QPointF>
#include <QString>
#include <QTransform>
#include <QVector>

struct fz_context;
struct pdf_document;
struct pdf_obj;
class PdfStreams;

class InkTextPdf {
public:
    /// A word, or the space after one. In the units of the page or canvas
    struct Word {
        QString text;
        QPointF from, to;    ///< On the line the letters stand on
        double height = 0;   ///< Of the whole line
        QPointF middle() const { return (from + to) / 2; }
    };
    /// @p origin: of the tile on the canvas
    static QVector<Word> wordsOf(const QVector<InkLine>& lines, const QPointF& origin = {});

    /// What goes at the end of a page. Empty without words
    QByteArray operators(const QVector<Word>& words, const QTransform& toPage);

    // Both throw as MuPDF does, and do nothing if there is no text.
    /// Adds the font to the resources of a page.
    void addTo(fz_context* ctx, pdf_document* doc, pdf_obj* resources);
    /// The font itself, after the last page: it has to know all characters.
    void finish(fz_context* ctx, pdf_document* doc, PdfStreams& streams);

private:
    QByteArray codesOf(const QString& text);

    int m_font = 0;                       ///< Object number
    /// Characters that need two in UTF-16 have a place where no others are
    QHash<char32_t, int> m_large;
};
