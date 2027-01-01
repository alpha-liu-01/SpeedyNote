#include "InkPieces.h"

#include "../core/Page.h"
#include "../strokes/Shape.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

using Tile = InkPieces::Tile;

QPointF originOf(const Tile& tile, bool isCanvas)
{
    return isCanvas ? QPointF(tile.first * InkPieces::kTileSize, tile.second * InkPieces::kTileSize) : QPointF();
}

/// A piece as it is stored
struct Found {
    const VectorStroke* stroke;
    Tile tile;
    int layer;
    double time;
    int next = -1;
    bool hasPrevious = false;
};

/// Where a piece from an older version goes on. Shared points are the same but for rounding
struct Crossing {
    qint64 x, y;
    int layer;
    bool operator==(const Crossing& o) const { return x == o.x && y == o.y && layer == o.layer; }
    friend size_t qHash(const Crossing& c, size_t seed = 0) { return qHashMulti(seed, c.x, c.y, c.layer); }
};

} // namespace

InkPieces::Tile InkPieces::tileAt(const QPointF& point)
{
    return {int(std::floor(point.x() / kTileSize)), int(std::floor(point.y() / kTileSize))};
}

InkPieces::Container InkPieces::Container::of(const Page& page)
{
    Container container;
    container.ink = InkText::inkOf(page);
    container.text = page.inkText;
    container.savePage = page.saysFromSidecar;
    for (const auto& layer : page.vectorLayers) {
        container.layers.append(layer && layer->visible ? std::as_const(*layer).strokes() : QVector<VectorStroke>());
    }
    return container;
}

QVector<InkPieces::Stroke> InkPieces::join(const std::map<Tile, Container>& containers, bool isCanvas, QSet<Tile>* missing)
{
    QVector<Found> found;
    for (const auto& [tile, container] : containers) {
        double time = 0;  // goes on over the layers, so that merging them changes nothing
        for (int layer = 0; layer < container.layers.size(); ++layer) {
            for (const VectorStroke& stroke : container.layers[layer]) {
                if (stroke.points.isEmpty()) {
                    continue;
                }
                for (const StrokePoint& point : stroke.points) {
                    if (point.timestamp > 0) {
                        time = double(point.timestamp);
                        break;
                    }
                }
                found.append({&stroke, tile, layer, time});
            }
        }
    }

    if (isCanvas) {
        // By their joints, or for older ones by the line over the border that both have
        QHash<std::pair<QString, int>, int> starts;
        QHash<Crossing, QVector<int>> oldStarts;
        const auto inDocument = [&](const Found& piece, qsizetype point) {
            return piece.stroke->points[point].pos + originOf(piece.tile, true);
        };
        const auto cross = [&](const Found& piece, qsizetype point, int dx, int dy) {
            const QPointF at = inDocument(piece, point);
            return Crossing{qint64(std::floor(at.x() * 10)) + dx, qint64(std::floor(at.y() * 10)) + dy, piece.layer};
        };
        const auto same = [](const QPointF& a, const QPointF& b) { return std::abs(a.x() - b.x()) <= 0.01 && std::abs(a.y() - b.y()) <= 0.01; };
        const auto isOld = [](const Found& piece) { return piece.stroke->joints.isEmpty() && piece.stroke->points.size() >= 2; };
        for (int i = 0; i < found.size(); ++i) {
            const Found& piece = found[i];
            if (const QString joint = piece.stroke->joints.start(); !joint.isEmpty()) {
                starts.insert({joint, piece.layer}, i);
            } else if (isOld(piece) && (tileAt(inDocument(piece, 0)) != piece.tile || tileAt(inDocument(piece, 1)) != piece.tile)) {
                oldStarts[cross(piece, 0, 0, 0)].append(i);
            }
        }
        const auto wants = [&](const Found& piece, const QPointF& a, const QPointF& b) {
            if (!missing) {
                return;
            }
            const Tile from = tileAt({std::min(a.x(), b.x()), std::min(a.y(), b.y())});
            const Tile to = tileAt({std::max(a.x(), b.x()), std::max(a.y(), b.y())});
            for (int x = from.first; x <= to.first; ++x) {
                for (int y = from.second; y <= to.second; ++y) {
                    if (Tile(x, y) != piece.tile && containers.find({x, y}) == containers.cend()) {
                        missing->insert({x, y});
                    }
                }
            }
        };
        for (int i = 0; i < found.size(); ++i) {
            Found& piece = found[i];
            const qsizetype count = piece.stroke->points.size();
            if (const QString joint = piece.stroke->joints.end(); !joint.isEmpty()) {
                const int next = starts.value({joint, piece.layer}, -1);
                if (next >= 0 && next != i && !found[next].hasPrevious) {
                    piece.next = next;
                    found[next].hasPrevious = true;
                } else if (next < 0 && count >= 2) {
                    wants(piece, inDocument(piece, count - 2), inDocument(piece, count - 1));
                }
            } else if (isOld(piece)) {
                const QPointF a = inDocument(piece, count - 2), b = inDocument(piece, count - 1);
                if (tileAt(a) == piece.tile && tileAt(b) == piece.tile) {
                    continue;
                }
                int best = -1;
                for (int dx = -1; dx <= 1; ++dx) {
                    for (int dy = -1; dy <= 1; ++dy) {
                        const auto there = oldStarts.constFind(cross(piece, count - 2, dx, dy));
                        for (const int other : there == oldStarts.cend() ? QVector<int>() : *there) {
                            const Found& o = found[other];
                            if (other != i && !o.hasPrevious && o.tile != piece.tile && same(inDocument(o, 0), a) && same(inDocument(o, 1), b)
                                && o.stroke->color.rgba() == piece.stroke->color.rgba()
                                && (best < 0 || found[best].stroke->points.size() < o.stroke->points.size())) {
                                best = other;
                            }
                        }
                    }
                }
                if (best >= 0) {
                    piece.next = best;
                    found[best].hasPrevious = true;
                } else {
                    wants(piece, a, b);
                }
            }
        }
        // And back, if only the end of a stroke is here
        for (const Found& piece : std::as_const(found)) {
            if (!piece.hasPrevious && piece.stroke->points.size() >= 2
                && (!piece.stroke->joints.start().isEmpty() || (isOld(piece) && tileAt(inDocument(piece, 0)) != piece.tile))) {
                wants(piece, inDocument(piece, 0), inDocument(piece, 1));
            }
        }
    }

    QVector<Stroke> strokes;
    strokes.reserve(found.size());
    for (const Found& first : std::as_const(found)) {
        if (first.hasPrevious || Shape::mayBe(*first.stroke)) {
            continue;  // (a box around a word is no letter)
        }
        Stroke whole;
        whole.ink = *first.stroke;
        whole.time = first.time;
        bool notRead = false;
        for (const Found* piece = &first;; piece = &found[piece->next]) {
            const QPointF origin = originOf(piece->tile, isCanvas);
            QRectF box;
            if (isCanvas) {
                const QVector<StrokePoint>& points = piece->stroke->points;
                double x0 = points[0].pos.x(), x1 = x0, y0 = points[0].pos.y(), y1 = y0;
                for (const StrokePoint& point : points) {
                    x0 = std::min(x0, point.pos.x());
                    x1 = std::max(x1, point.pos.x());
                    y0 = std::min(y0, point.pos.y());
                    y1 = std::max(y1, point.pos.y());
                }
                box = QRectF(QPointF(x0, y0), QPointF(x1, y1)).translated(origin);
                if (piece == &first) {
                    whole.ink.points.clear();
                }
                for (qsizetype k = piece == &first ? 0 : 2; k < points.size(); ++k) {
                    whole.ink.points.append(points[k]);
                    whole.ink.points.last().pos += origin;
                }
            }
            whole.pieces.append({piece->tile, piece->stroke->id, box});
            if (!whole.says.isValid()) {
                whole.says = Says::of(*piece->stroke);
            }
            notRead = notRead || (whole.says.isValid() && whole.says.text.isEmpty());
            if (piece->next < 0) {
                break;
            }
        }
        if (notRead) {
            continue;
        }
        double x0 = whole.ink.points[0].pos.x(), x1 = x0, y0 = whole.ink.points[0].pos.y(), y1 = y0;
        for (const StrokePoint& point : std::as_const(whole.ink.points)) {
            x0 = std::min(x0, point.pos.x());
            x1 = std::max(x1, point.pos.x());
            y0 = std::min(y0, point.pos.y());
            y1 = std::max(y1, point.pos.y());
        }
        if (isCanvas) {
            whole.ink.joints = {};
            whole.ink.updateBoundingBox();
        } else {
            whole.pieces[0].box = QRectF(QPointF(x0, y0), QPointF(x1, y1));
        }
        whole.height = y1 - y0;
        whole.isLong = std::max(x1 - x0, y1 - y0) > kTileSize;
        strokes.append(std::move(whole));
    }
    std::stable_sort(strokes.begin(), strokes.end(), [](const Stroke& a, const Stroke& b) { return a.time < b.time; });
    return strokes;
}

// ============================================================================
// Blocks
// ============================================================================

InkPieces::Neighbours::Neighbours(const QVector<Stroke>& strokes) : m_strokes(strokes)
{
    for (int i = 0; i < strokes.size(); ++i) {
        forCells(i, 0, [&](const std::pair<int, int>& at) {
            QVector<int>& cell = m_cells[at];
            if (cell.isEmpty() || cell.last() != i) {
                cell.append(i);
            }
        });
    }
}

bool InkPieces::Neighbours::areClose(int a, int b) const
{
    const Stroke& s = m_strokes[a];
    const Stroke& t = m_strokes[b];
    if (s.isLong || t.isLong) {
        return false;
    }
    const double reach = reachOf(std::max(s.height, t.height));
    // The real distance, as boxes depend on where a canvas is cut
    double best = std::numeric_limits<double>::max();
    for (const Piece& p : s.pieces) {
        for (const Piece& q : t.pieces) {
            const double dx = std::max({0.0, p.box.left() - q.box.right(), q.box.left() - p.box.right()});
            const double dy = std::max({0.0, p.box.top() - q.box.bottom(), q.box.top() - p.box.bottom()});
            best = std::min(best, dx * dx + dy * dy);
        }
    }
    if (best > reach * reach) {
        return false;
    }
    for (const StrokePoint& p : s.ink.points) {
        for (const StrokePoint& q : t.ink.points) {
            const QPointF d = p.pos - q.pos;
            if (d.x() * d.x() + d.y() * d.y() <= reach * reach) {
                return true;
            }
        }
    }
    return false;
}

QVector<QVector<int>> InkPieces::blocks(const QVector<Stroke>& strokes)
{
    const Neighbours neighbours(strokes);
    QVector<bool> done(strokes.size(), false);
    QVector<QVector<int>> all;
    for (int first = 0; first < strokes.size(); ++first) {
        if (done[first]) {
            continue;
        }
        QVector<int> block{first};
        done[first] = true;
        for (qsizetype i = 0; i < block.size(); ++i) {
            const QVector<int> close = neighbours.of(block[i], [&](int other) { return done[other]; });
            for (const int other : close) {
                done[other] = true;
                block.append(other);
            }
        }
        std::sort(block.begin(), block.end());
        all.append(block);
    }
    return all;
}
