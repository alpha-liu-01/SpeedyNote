#pragma once

// ============================================================================
// MuPdfExporterParts - what the files of MuPdfExporter share
// ============================================================================
// Writing content streams, and the part of a page or canvas that is being put
// together. Only for MuPdfExporter.cpp and MuPdfCanvasExport.cpp.
// ============================================================================

#include "MuPdfExporter.h"

#ifdef SPEEDYNOTE_MUPDF_EXPORT

#include "CanvasSheets.h"
#include "InkTextPdf.h"
#include "PdfStreams.h"
#include "../core/Document.h"
#include "../core/PageBackground.h"
#include "../objects/HighlightRegion.h"

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <QByteArray>
#include <QColor>
#include <QPointF>
#include <QPainterPath>
#include <QTransform>
#include <QVector>

#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <map>

/// SpeedyNote units (96 per inch) to PDF points (72).
static constexpr float SN_TO_PDF_SCALE = 72.0f / 96.0f;

namespace PdfParts {

/**
 * @brief Append a number and a space: up to four decimals, always with a point.
 * @tparam Decimals Three are enough for a shape: a thousandth of a point
 *
 * Never printf(): it follows the system's language, and a decimal comma makes
 * a page that other programs show empty (#393).
 */
template <int Decimals = 4>
void appendNumber(QByteArray& out, double value)
{
    static_assert(Decimals == 3 || Decimals == 4);
    if (!(std::abs(value) < 1e12)) {
        value = 0.0;  // not a number, or no place on any page
    }
    const qint64 scaled = std::llround(value * (Decimals == 4 ? 10000.0 : 1000.0));
    quint64 digits = scaled < 0 ? quint64(-scaled) : quint64(scaled);
    char text[24];
    char* const end = text + sizeof(text);
    char* p = end;
    int decimals = Decimals;
    while (decimals > 0 && digits % 10 == 0) {
        digits /= 10;
        --decimals;
    }
    if (decimals > 0) {
        for (; decimals > 0; --decimals, digits /= 10) {
            *--p = char('0' + digits % 10);
        }
        *--p = '.';
    }
    do {
        *--p = char('0' + digits % 10);
        digits /= 10;
    } while (digits > 0);
    if (scaled < 0) {
        *--p = '-';
    }
    out.append(p, int(end - p));
    out.append(' ');
}

inline QByteArray operands(std::initializer_list<qreal> values)
{
    QByteArray out;
    for (const qreal v : values) {
        appendNumber(out, v);
    }
    return out;
}

inline QByteArray colorOperands(const QColor& c)
{
    return operands({c.redF(), c.greenF(), c.blueF()});
}

inline QByteArray matrixOperator(const QTransform& m)
{
    // The scale and the turn need more decimals than a place on the page
    QByteArray out;
    for (const qreal v : {m.m11(), m.m12(), m.m21(), m.m22()}) {
        out += QByteArray::number(v, 'f', 6) + ' ';
    }
    return out + operands({m.dx(), m.dy()}) + "cm\n";
}

/// Page units (96 per inch, y downwards) to PDF points (72, upwards).
inline QTransform toPdfSpace(qreal pageHeightSn)
{
    return QTransform(SN_TO_PDF_SCALE, 0, 0, -SN_TO_PDF_SCALE, 0, pageHeightSn * SN_TO_PDF_SCALE);
}

inline fz_rect fzRect(const QRectF& r)
{
    return fz_make_rect(float(r.left()), float(r.top()), float(r.right()), float(r.bottom()));
}

/// Kappa for approximating a quarter circle with a cubic curve: 4 * (sqrt(2) - 1) / 3.
constexpr qreal CIRCLE_KAPPA = 0.5522847498;

/**
 * @brief Append a circle as a subpath, in PDF space.
 * @param toPdf As from toPdfSpace(): scaled and flipped, not turned
 *
 * Doesn't fill it: the caller does that once for all subpaths, so that shapes
 * that overlap (a stroke and its round ends) are one area, and translucent ink
 * isn't twice as dark there. For that all circles must turn the same way.
 */
inline void appendCircle(QByteArray& ops, const QPointF& center, qreal radius, const QTransform& toPdf)
{
    if (!(radius > 0)) {
        return;
    }
    const QPointF c = toPdf.map(center);
    const qreal cx = c.x();
    const qreal cy = c.y();
    const qreal r = radius * toPdf.m11();
    const qreal k = r * CIRCLE_KAPPA;
    ops += operands({cx + r, cy}) + "m\n"
        + operands({cx + r, cy + k, cx + k, cy + r, cx, cy + r}) + "c\n"
        + operands({cx - k, cy + r, cx - r, cy + k, cx - r, cy}) + "c\n"
        + operands({cx - r, cy - k, cx - k, cy - r, cx, cy - r}) + "c\n"
        + operands({cx + k, cy - r, cx + r, cy - k, cx + r, cy}) + "c\nh\n";
}

/// Append @p path, which is in PDF space. Not filled.
template <int Decimals = 3>
void appendPath(QByteArray& ops, const QPainterPath& path)
{
    const auto add = [&](const QPainterPath::Element& e) {
        appendNumber<Decimals>(ops, e.x);
        appendNumber<Decimals>(ops, e.y);
    };
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        add(e);
        if (e.isMoveTo()) {
            ops += "m\n";
        } else if (e.isLineTo()) {
            ops += "l\n";
        } else {  // a curve's first control point; the other two follow
            add(path.elementAt(++i));
            add(path.elementAt(++i));
            ops += "c\n";
        }
    }
}

inline QByteArray pathOperators(const QPainterPath& path)
{
    QByteArray out;
    appendPath<4>(out, path);
    return out;
}

/// Put @p object (our reference, which is taken) into a category of the resources.
inline void addResource(fz_context* ctx, pdf_document* doc, pdf_obj* resources, pdf_obj* category,
                        const char* name, pdf_obj* object)
{
    pdf_obj* dict = pdf_dict_get(ctx, resources, category);
    if (!dict) {
        // resources keeps it alive; dict stays a borrowed pointer.
        dict = pdf_new_dict(ctx, doc, 4);
        pdf_dict_put_drop(ctx, resources, category, dict);
    }
    pdf_dict_puts_drop(ctx, dict, name, object);
}

} // namespace PdfParts

/// A page, or a part of a tile, while it is being put together: its content
/// stream and what that uses.
struct MuPdfExporter::PageContent {
    const Page* page = nullptr;
    QTransform toPdf;              ///< from the units of @c page
    QVector<bool> layersShown;
    QByteArray ops;
    pdf_obj* resources = nullptr;  ///< ours
    int images = 0;
    std::map<int, QByteArray> opacities;  ///< per mille -> its graphics state
    int objects = 0;                      ///< from m_firstObject on
    size_t firstObject = 0;               ///< in m_placedObjects
    QVector<QRectF> areas;                ///< of the objects that were added
    QRectF inkArea;                       ///< of the strokes

    /// Objects of affinity K belong to layer K + 1, and are hidden with it.
    bool areObjectsShown(int affinity) const
    {
        const int layer = qMax(affinity, -1) + 1;
        return layer >= layersShown.size() || layersShown[layer];
    }
};

/// What becomes annotations of a page: marked text and web addresses. In the
/// units of the page or canvas.
struct MuPdfExporter::Marks {
    struct Highlight {
        QVector<QRectF> rects;
        HighlightRegion::Style style = HighlightRegion::Style::None;
        QColor color;
        QString id;
        QString comment;
    };
    struct WebLink {
        QRectF rect;
        QByteArray address;
    };
    std::vector<Highlight> highlights;
    std::vector<WebLink> webLinks;
};

/// An edgeless canvas, whose tiles are stored one after the other and then drawn
/// on the pages.
struct MuPdfExporter::Canvas {
    /// The strokes or objects of one layer on one tile, a form in the PDF.
    struct Part {
        int form = 0;       ///< Object number
        int simple = 0;     ///< The same with simpler lines, or 0
        Document::TileCoord tile;
        QRectF area;        ///< On the canvas
    };
    struct Paper {
        QColor color;       ///< As exported
        quint64 background = 0;  ///< PageBackground::id()
        int pattern = 0;    ///< A form with the lines of one tile. 0: none
    };
    
    /// All tiles of one step are drawn before the next one: the objects below all
    /// strokes (-1), the strokes of layer L (2L), the objects tied to it (2L + 1).
    std::map<int, std::vector<Part>> steps;
    std::vector<Paper> papers;                    ///< The first is for where no tile is
    std::map<Document::TileCoord, size_t> paperOf;  ///< Only those with another one
    /// How exact the simpler lines are, for the overview of a large canvas, in
    /// units. 0: it has the same ones as the sheets.
    qreal simpleTolerance = 0.0;
    CanvasSheets sheets;
    Marks marks;
    /// What the handwriting says, by the tile a word is in the middle of
    struct Said {
        int order = 0;
        InkTextPdf::Word word;
    };
    std::map<Document::TileCoord, std::vector<Said>> said;
    int words = 0;
    void addWords(const QVector<InkTextPdf::Word>& more);
    QVector<InkTextPdf::Word> wordsIn(const QRectF& area) const;
    std::vector<pdf_obj*> pages;                  ///< ours
    bool hasOverview = false;
    int font = 0;
};

#endif // SPEEDYNOTE_MUPDF_EXPORT
