#pragma once

// ============================================================================
// CanvasSheets - how an edgeless canvas is cut into the pages of a PDF
// ============================================================================
// First the exporter tells what is where, tile by tile. Then arrange() lays a
// grid of sheets over it, of which those without anything on them are left out.
// Neighbours overlap a little, so that a line can be followed from one to the
// next. In document units; nothing here knows of PDF.
// ============================================================================

#include <QHash>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <array>
#include <map>
#include <optional>
#include <utility>

struct VectorStroke;

class CanvasSheets {
public:
    /// Of the paper. The smallest one first.
    enum class Size { A4, A3, A2, A1, A0 };
    static constexpr std::array<Size, 5> kSizes{Size::A4, Size::A3, Size::A2, Size::A1, Size::A0};

    /// Without a chosen size, the smallest one that gives no more sheets than this.
    static constexpr int kGoodCount = 100;
    /// More than these are never made.
    static constexpr int kMostSheets = 10'000;

    enum Side { Left, Right, Up, Down };

    struct Sheet {
        int column = 0;
        int row = 0;
        QRectF area;                  ///< What it shows
        QRectF ownArea;               ///< The same without what neighbours show too
        std::array<int, 4> next{-1, -1, -1, -1};  ///< The next sheet on each Side, or -1
        QString name() const { return nameOf(column, row); }
    };

    // ----- What is on the canvas -----

    /// @p stroke: in units of a tile that starts at @p origin
    void add(const VectorStroke& stroke, const QPointF& origin);
    void add(const QRectF& rect);
    bool isEmpty() const { return m_bounds.isNull(); }
    /// What is covered, with a margin.
    QRectF bounds() const;

    // ----- Sheets -----

    /**
     * @brief Lay the sheets, upright or on their side, whatever needs fewer.
     * @return false if that would be more than kMostSheets, or nothing is there.
     */
    bool arrange(std::optional<Size> size);

    /// Row by row.
    const QVector<Sheet>& sheets() const { return m_sheets; }
    Size size() const { return m_size; }
    /// The whole paper; its margin is around what a sheet shows.
    QSizeF paper() const { return m_paper; }
    qreal margin() const { return marginOf(m_paper); }
    /// Those that show a part of @p rect, in no order.
    QVector<int> showing(const QRectF& rect) const;

    /// As on a map: A1, B1 to the right of it, A2 below. After Z comes AA.
    static QString nameOf(int column, int row);
    static QSizeF paperOf(Size size);  ///< upright
    static qreal marginOf(const QSizeF& paper) { return qMin(paper.width(), paper.height()) * 0.05; }

private:
    static constexpr int kCell = 32;    ///< Units
    static constexpr int kBlock = 32;   ///< Cells; a block is as large as a tile
    using Block = std::array<quint32, kBlock>;  ///< A bit for each cell, row by row
    using Place = std::pair<int, int>;  ///< Row and column

    struct Grid {
        QPointF start;     ///< Where the first sheet's own area starts
        QSizeF step;       ///< From one sheet to the next
        qreal overlap = 0;
        std::pair<qint64, qint64> columns(qreal left, qreal right) const;
        std::pair<qint64, qint64> rows(qreal top, qreal bottom) const;
    };
    Grid gridFor(const QSizeF& paper) const;
    /// The places in @p grid with something on them; nothing if more than @p most.
    std::optional<QVector<Place>> used(const Grid& grid, int most) const;

    QHash<std::pair<int, int>, Block> m_blocks;
    QVector<QRectF> m_large;   ///< Not entered in m_blocks
    QRectF m_bounds;

    Grid m_grid;
    Size m_size = Size::A4;
    QSizeF m_paper;
    QVector<Sheet> m_sheets;
    std::map<Place, int> m_places;
};
