#pragma once

// ============================================================================
// PageBackground - a paper template as data (R4 Task 4.3)
// ============================================================================
// What lies on the paper, under the ink: ruled lines, a grid, an image. A
// template (PageBackground::make) says what there is, once; the two canvas
// renderers, the thumbnails and the PDF export draw that, and know nothing of
// templates.
//
// To add a template: give Page::BackgroundType a value, and make() a case that
// fills in the items. No renderer changes.
//
// ----- The items -----
//   Line   from p1 to p2. An upright one ends flat, a slanted one round.
//   Path   the outline of a QPainterPath: curves, polygons, anything open or
//          closed. Round ends and corners. Not filled.
//   Shape  a QPainterPath, filled.
//   Text   in a rectangle, wrapped at words, cut where it ends. The font's
//          pixel size is in page units.
//   Rect   filled.
//   Dot    filled disc around p1.
//   Image  a pixmap, scaled into rect.
//
// Coordinates and widths are page units, from the page's (or tile's) top left.
// A width of 0 is a hairline: as thin as looks right on the target, whatever
// the zoom. Items are drawn in order, and end at the page's edge. (An item that
// reaches over an edgeless tile's edge does not go on in the next tile: put it in
// both, by repeating it from -step.)
//
// Repeat instead of adding thousands of items: a page of dots is one item. That
// keeps the list short, and what is out of view is skipped without looking at
// it.
//
// Colours may be translucent. Where items overlap they blend, but one Path does
// not blend with itself.
//
// On the GPU, Shape and Text are textures, everything else is triangles. A small
// one that is repeated costs next to nothing; one as large as the page takes as
// much memory as an image of it, and is made anew after zooming.
// ============================================================================

#include "Page.h"

#include <QColor>
#include <QFont>
#include <QPainterPath>
#include <QPixmap>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <memory>

class Document;
class QPainter;

class PageBackground {
public:
    struct Item {
        enum class Kind { Line, Path, Shape, Text, Rect, Dot, Image };

        Kind kind = Kind::Line;
        QColor color;
        qreal width = 0.0;         ///< Line and Path; 0: hairline
        QPointF p1, p2;            ///< Line; p1 is a Dot's centre
        qreal radius = 0.0;        ///< Dot
        QRectF rect;               ///< Rect, Image and Text
        QPainterPath path;         ///< Path and Shape
        QString text;              ///< Text
        QFont font;
        Qt::Alignment alignment = Qt::AlignLeft | Qt::AlignTop;
        QPixmap image;             ///< Image

        // The item is there columns x rows times, each this much further.
        int columns = 1, rows = 1;
        qreal columnStep = 0.0, rowStep = 0.0;

        static Item line(QPointF from, QPointF to, const QColor& color, qreal width = 0.0);
        static Item outline(const QPainterPath& path, const QColor& color, qreal width = 0.0);
        static Item shape(const QPainterPath& path, const QColor& color);
        static Item label(const QString& text, const QRectF& rect, const QFont& font,
                          const QColor& color, Qt::Alignment alignment = Qt::AlignLeft | Qt::AlignTop);
        static Item filled(const QRectF& rect, const QColor& color);
        static Item dot(QPointF centre, qreal radius, const QColor& color);
        static Item picture(const QPixmap& image, const QRectF& rect);
        /// This item, @p columns x @p rows times.
        Item repeated(int columns, qreal columnStep, int rows, qreal rowStep) const;

        bool isUpright() const { return p1.x() == p2.x() || p1.y() == p2.y(); }  ///< Line
        /// What the first one covers, a hairline having no width.
        QRectF bounds() const;

        /// Shape and Text: what is filled, the letters as outlines.
        QPainterPath filledPath() const;

        /// Calls @p f with the offset of each one that may show in @p view
        /// (page units; null: everything), row by row.
        template <typename F>
        void forEach(const QRectF& view, F&& f) const
        {
            const QRectF own = bounds();
            const auto range = [&](int count, qreal step, qreal low, qreal high, qreal viewLow,
                                   qreal viewHigh) {
                std::pair<int, int> r(0, count);
                if (!view.isNull() && step > 0.0) {
                    const auto clamped = [count](qreal v) {
                        return int(std::clamp(v, 0.0, qreal(count)));
                    };
                    r = {clamped(std::ceil((viewLow - high) / step)),
                         clamped(std::floor((viewHigh - low) / step) + 1.0)};
                }
                return r;
            };
            const auto [left, right] =
                range(columns, columnStep, own.left(), own.right(), view.left(), view.right());
            const auto [top, bottom] =
                range(rows, rowStep, own.top(), own.bottom(), view.top(), view.bottom());
            for (int row = top; row < bottom; ++row) {
                for (int column = left; column < right; ++column) {
                    f(QPointF(column * columnStep, row * rowStep));
                }
            }
        }
    };

    /// Everything a template depends on, apart from the size of the page.
    struct Style {
        Page::BackgroundType type = Page::BackgroundType::None;
        QColor lineColor;
        qreal gridSpacing = 0.0;
        qreal lineSpacing = 0.0;
        QPixmap image;             ///< BackgroundType::Custom

        static Style of(const Page& page, PaperLook look = {});
        static Style ofNewPages(const Document& doc, PaperLook look = {});
        bool operator==(const Style& other) const;
    };

    /// The template's items for a page of @p size. PDF pages have none: their
    /// picture comes from the PDF.
    static QVector<Item> make(const Style& style, const QSizeF& size);

    /// The background for @p style, made once and shared; the last few are kept.
    /// Any thread.
    static std::shared_ptr<const PageBackground> of(const Style& style, const QSizeF& size);

    PageBackground(const Style& style, const QSizeF& size);

    const QVector<Item>& items() const { return m_items; }
    QSizeF size() const { return m_size; }
    /// Tells it from every other one there has been, for caches.
    quint64 id() const { return m_id; }

    /**
     * @brief Draw it with QPainter.
     * @param topLeft Where the page's top left goes, in the painter's coordinates.
     * @param hairline Width of a hairline, in the painter's coordinates.
     * @param view What is visible, in page units; the rest may be left out. Null: all.
     */
    void paint(QPainter& painter, const QPointF& topLeft, qreal hairline,
               const QRectF& view = QRectF()) const;

    /// The first of item number @p index where it is on the page, in page units.
    /// Shape and Text only. Any thread.
    void paintOne(QPainter& painter, int index) const;

    /// Fills @p rect with @p paper and draws the background of @p style on it.
    static void paintPaper(QPainter& painter, const QRectF& rect, const QColor& paper,
                           const Style& style, qreal hairline, const QRectF& view = QRectF());

#if defined(SPEEDYNOTE_DEBUG) || defined(SPEEDYNOTE_BENCH)
    /// Tests and benchmarks: items for BackgroundType::Custom pages without an image.
    /// Set it before the first such page is drawn; backgrounds are kept.
    static inline QVector<Item> (*testTemplate)(const QSizeF& size) = nullptr;
#endif

private:
    QVector<Item> m_items;
    QSizeF m_size;
    quint64 m_id;
    bool m_clip = false;  ///< An item reaches over the edge
};
