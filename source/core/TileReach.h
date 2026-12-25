#pragma once

// ============================================================================
// TileReach - which tiles have objects that can be seen in other tiles
// ============================================================================
// An object belongs to the tile its corner is in, however large it is. To draw a
// part of the canvas, or to find what was tapped, the tiles whose objects reach
// there are needed as well, also if they aren't loaded. (Strokes need nothing of
// the kind: they are cut at the borders.)
//
// The notebook has the reach of each tile in its list of tiles. Here it can be
// asked for by place, at a cost that depends on what is there and not on the size
// of the canvas or of its largest object.
// ============================================================================

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRectF>
#include <QVector>

#include <map>
#include <utility>

class Page;

class TileReach {
public:
    using TileCoord = std::pair<int, int>;

    /// Document units that things may stick out of their tile without a note here.
    /// Whoever searches a part of the canvas looks this much further anyway.
    static constexpr int kMargin = 100;

    /// How many tiles the objects of one cover, beyond their own, in each direction.
    struct Span {
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;

        /// @p bounds: what an object covers, in coordinates of its tile
        void add(const QRectF& bounds);
        bool isNull() const { return left == 0 && top == 0 && right == 0 && bottom == 0; }
        bool operator==(const Span& o) const
        {
            return left == o.left && top == o.top && right == o.right && bottom == o.bottom;
        }
        QJsonArray toJson() const { return {left, top, right, bottom}; }
        static Span fromJson(const QJsonArray& json);
    };
    static Span of(const Page& tile);
    /// The same from the file of a tile
    static Span of(const QJsonObject& tileJson);

    /// @return true if that is something new
    bool set(TileCoord tile, const Span& span);
    Span at(TileCoord tile) const;
    /// Those that reach out.
    QVector<TileCoord> tiles() const;
    void clear();

    /// The tiles that reach into the tiles from @p first to @p last, but aren't among
    /// those. Row by row.
    QVector<TileCoord> into(TileCoord first, TileCoord last) const;

private:
    /// More than these are not entered for each tile they cover.
    static constexpr qint64 kMostCells = 64;
    static qint64 cells(const Span& span);
    void enter(TileCoord tile, const Span& span, bool on);

    std::map<TileCoord, Span> m_spans;                  ///< Only those that reach out
    QHash<TileCoord, QVector<TileCoord>> m_into;        ///< Tile -> who reaches into it
    QVector<TileCoord> m_large;                         ///< With very large objects
};
