#pragma once

// ============================================================================
// ObjectPdf - objects drawn into a PDF by their own render()
// ============================================================================
// MuPdfExporter writes strokes, images and backgrounds itself. Every other
// object draws itself here, with the code that draws it on the screen, as one
// page of a PDF of its own. The exporter then places these pages as forms. So
// whatever an object can draw is exported, and the exporter knows none of it:
// text stays text (it can be searched and copied), and shapes stay sharp.
//
// Used by one thread at a time; it doesn't have to be the GUI thread.
// ============================================================================

#include <QBitArray>
#include <QBuffer>
#include <QByteArray>
#include <QPainter>
#include <QRectF>

#include <memory>

class InsertedObject;
class QPdfWriter;

class ObjectPdf {
public:
    /// @param dpi For what can only be a picture, such as colour emoji.
    explicit ObjectPdf(int dpi);
    ~ObjectPdf();

    /**
     * @brief Draw @p object as the next page (the first one is 0).
     * @return What the page shows, in the units and on the page @p object is
     *         on. Whole PDF points in size. Null if there is nothing to draw,
     *         or the PDF can't be written; then no page was added.
     */
    QRectF add(const InsertedObject& object);

    int pageCount() const { return m_pages; }

    /// The PDF. Nothing can be added afterwards.
    QByteArray finish();

    /**
     * @brief Correct which characters the glyphs of a font stand for.
     * @param cmap A /ToUnicode stream of the PDF
     *
     * Qt takes the first character that has the glyph. That is a tab for the
     * space, and for 216 of the most common Chinese and Japanese characters the
     * sign for a radical, so that a search for them would find nothing.
     */
    QByteArray correctedToUnicode(const QByteArray& cmap) const;

private:
    Q_DISABLE_COPY_MOVE(ObjectPdf)
    const qreal m_pictureScale;  ///< pixels per unit
    QByteArray m_data;
    QBuffer m_buffer{&m_data};
    std::unique_ptr<QPdfWriter> m_writer;
    QPainter m_painter;
    QBitArray m_characters{0x10000};  ///< those in the text of the objects
    int m_pages = 0;
};
