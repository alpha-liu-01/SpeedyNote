#pragma once

// ============================================================================
// InkPieces - ink to be read, as it was written
// ============================================================================
// A page is one container, an edgeless canvas has one for each tile. There, strokes are
// cut at the borders. For reading they are put together again: what was written says the
// same wherever the borders are.
//
// For editing, that is done in StrokeTiles. This here needs no notebook, only the strokes,
// and runs on the thread of InkReader.
//
// Then the ink is split into blocks: what is further apart than three times its height has
// nothing to do with each other. So a change only concerns its own block, and the work
// doesn't grow with the page or the canvas.
// ============================================================================

#include "InkText.h"
#include "../strokes/Says.h"
#include "../strokes/VectorStroke.h"

#include <QHash>
#include <QSet>
#include <QVector>

#include <cmath>
#include <map>
#include <utility>

class Page;

struct InkPieces {
    using Tile = InkText::Tile;
    static constexpr double kTileSize = 1024;

    /// What is on a page or tile
    struct Container {
        /// Those that are shown, by number. Hidden ones are empty
        QVector<QVector<VectorStroke>> layers;
        QString ink;             ///< InkText::inkOf()
        InkText text;            ///< As it was read before
        bool savePage = false;   ///< See Page::saysFromSidecar
        static Container of(const Page& page);
    };

    struct Piece {
        Tile tile{0, 0};
        QString id;
        QRectF box;              ///< In the document, only the line itself
    };
    struct Stroke {
        VectorStroke ink;        ///< In the document. With the id of its first piece
        QVector<Piece> pieces;
        Says says;
        double time = 0;         ///< When it was written. Of old strokes, that of one below
        double height = 0;
        bool isLong = false;     ///< Longer than a tile: it holds nothing together
    };

    /// All strokes that may be writing, in the order they were written. @p missing gets the
    /// tiles in which some of them go on. Shapes and what isn't to be read are left out.
    static QVector<Stroke> join(const std::map<Tile, Container>& containers, bool isCanvas, QSet<Tile>* missing = nullptr);

    /// How far ink reaches that belongs together
    static constexpr double kReach = 128, kTimes = 3, kMaxReach = 384;
    static double reachOf(double height) { return qBound(kReach, height * kTimes, kMaxReach); }

    /// Finds what belongs to a stroke.
    class Neighbours {
    public:
        explicit Neighbours(const QVector<Stroke>& strokes);
        /// Those close to it, each once, in no particular order. Without those that
        /// @p skip says, which saves most of the work
        template <typename Skip>
        QVector<int> of(int stroke, Skip skip) const
        {
            QVector<int> close;
            QSet<int> seen{stroke};
            forCells(stroke, 1, [&](const std::pair<int, int>& cell) {
                const auto there = m_cells.constFind(cell);
                if (there == m_cells.cend()) {
                    return;
                }
                for (const int other : *there) {
                    if (!skip(other) && !seen.contains(other)) {
                        seen.insert(other);
                        if (areClose(stroke, other)) {
                            close.append(other);
                        }
                    }
                }
            });
            return close;
        }
        bool areClose(int a, int b) const;
    private:
        /// Those its pieces are in, and @p around them
        template <typename Function>
        void forCells(int stroke, int around, Function function) const
        {
            if (m_strokes[stroke].isLong) {
                return;
            }
            for (const Piece& piece : m_strokes[stroke].pieces) {
                const auto cell = [](double place) { return int(std::floor(place / kMaxReach)); };
                for (int x = cell(piece.box.left()) - around; x <= cell(piece.box.right()) + around; ++x) {
                    for (int y = cell(piece.box.top()) - around; y <= cell(piece.box.bottom()) + around; ++y) {
                        function(std::pair<int, int>(x, y));
                    }
                }
            }
        }
        const QVector<Stroke>& m_strokes;
        QHash<std::pair<int, int>, QVector<int>> m_cells;  ///< By the boxes of pieces
    };

    /// Of one page: numbers of strokes, in the order of writing. By their first stroke
    static QVector<QVector<int>> blocks(const QVector<Stroke>& strokes);

    static Tile tileAt(const QPointF& point);
};
