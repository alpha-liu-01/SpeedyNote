// ============================================================================
// CanvasSheets - Implementation
// ============================================================================

#include "CanvasSheets.h"

#include "../strokes/VectorStroke.h"

#include <QSet>
#include <QtAlgorithms>

#include <algorithm>
#include <cmath>

namespace {
constexpr qreal kUnitsPerMm = 96 / 25.4;
constexpr qreal kBlockSize = 1024.0;
constexpr int kMostBlocks = 64;  ///< An object that covers more is kept as it is
constexpr qreal kFarthest = 1e9; ///< Coordinates that a cell can have

int blockOf(qreal v)
{
    return int(std::floor(v / kBlockSize));
}
} // namespace

void CanvasSheets::add(const VectorStroke& stroke, const QPointF& origin)
{
    // Piece by piece: a long line across the canvas isn't on the sheets beside it
    for (qsizetype i = 0; i < stroke.points.size(); ++i) {
        const StrokePoint& to = stroke.points[i];
        const StrokePoint& from = stroke.points[qMax<qsizetype>(i - 1, 0)];
        const QPointF way = to.pos - from.pos;
        const qreal half = stroke.baseThickness * qMax(from.pressure, to.pressure) / 2;
        const qreal length = qMax(std::abs(way.x()), std::abs(way.y()));
        const int parts = length < kBlockSize * 200 ? qMax(1, int(std::ceil(length / kCell))) : 1;
        for (int k = 0; k < parts; ++k) {
            const QPointF a = from.pos + way * (qreal(k) / parts);
            const QPointF b = from.pos + way * (qreal(k + 1) / parts);
            add(QRectF(a, b).normalized().adjusted(-half, -half, half, half).translated(origin));
        }
    }
}

void CanvasSheets::add(const QRectF& rect)
{
    const QRectF r = rect.normalized();
    if (!(r.left() > -kFarthest && r.top() > -kFarthest && r.right() < kFarthest
          && r.bottom() < kFarthest)) {
        return;  // or not a number
    }
    // Not united(), which leaves out what has no width or height
    m_bounds = m_bounds.isNull()
        ? r.adjusted(0, 0, 0.01, 0.01)
        : QRectF(QPointF(qMin(m_bounds.left(), r.left()), qMin(m_bounds.top(), r.top())),
                 QPointF(qMax(m_bounds.right(), r.right()), qMax(m_bounds.bottom(), r.bottom())));

    const int left = blockOf(r.left()), right = blockOf(r.right());
    const int top = blockOf(r.top()), bottom = blockOf(r.bottom());
    if ((qint64(right) - left + 1) * (qint64(bottom) - top + 1) > kMostBlocks) {
        m_large.append(r);
        return;
    }
    const auto cell = [](qreal v, int block) {
        return qBound(0, int(std::floor((v - block * kBlockSize) / kCell)), kBlock - 1);
    };
    for (int by = top; by <= bottom; ++by) {
        for (int bx = left; bx <= right; ++bx) {
            const int first = cell(r.left(), bx), last = cell(r.right(), bx);
            const quint32 bits = (~0u >> (kBlock - 1 - (last - first))) << first;
            auto it = m_blocks.find({bx, by});
            if (it == m_blocks.end()) {
                it = m_blocks.insert({bx, by}, Block{});
            }
            for (int y = cell(r.top(), by); y <= cell(r.bottom(), by); ++y) {
                (*it)[size_t(y)] |= bits;
            }
        }
    }
}

QRectF CanvasSheets::bounds() const
{
    constexpr qreal margin = 48.0;
    return isEmpty() ? QRectF() : m_bounds.adjusted(-margin, -margin, margin, margin);
}

QSizeF CanvasSheets::paperOf(Size size)
{
    static constexpr std::array<std::pair<int, int>, 5> mm{
        {{210, 297}, {297, 420}, {420, 594}, {594, 841}, {841, 1189}}};
    const auto [width, height] = mm[size_t(size)];
    return QSizeF(width, height) * kUnitsPerMm;
}

QString CanvasSheets::nameOf(int column, int row)
{
    QString letters;
    for (int c = column; c >= 0; c = c / 26 - 1) {
        letters.prepend(QChar('A' + c % 26));
    }
    return letters + QString::number(row + 1);
}

std::pair<qint64, qint64> CanvasSheets::Grid::columns(qreal left, qreal right) const
{
    return {qint64(std::floor((left - start.x()) / step.width())),
            qint64(std::floor((right - start.x()) / step.width()))};
}

std::pair<qint64, qint64> CanvasSheets::Grid::rows(qreal top, qreal bottom) const
{
    return {qint64(std::floor((top - start.y()) / step.height())),
            qint64(std::floor((bottom - start.y()) / step.height()))};
}

CanvasSheets::Grid CanvasSheets::gridFor(const QSizeF& paper) const
{
    Grid grid;
    const qreal margin = marginOf(paper);
    grid.overlap = margin;
    grid.step = QSizeF(paper.width() - 3 * margin, paper.height() - 3 * margin);
    // As much room on the one side as on the other
    const QRectF all = bounds();
    const qreal across = qMax(1.0, std::ceil(all.width() / grid.step.width()));
    const qreal down = qMax(1.0, std::ceil(all.height() / grid.step.height()));
    grid.start = all.center() - QPointF(across * grid.step.width(), down * grid.step.height()) / 2;
    return grid;
}

std::optional<QVector<CanvasSheets::Place>> CanvasSheets::used(const Grid& grid, int most) const
{
    // A sheet can't have more blocks than this on it, so there are more sheets
    const qint64 blocksOnOne = (qint64(grid.step.width() / kBlockSize) + 2)
        * (qint64(grid.step.height() / kBlockSize) + 2);
    if (m_blocks.size() > blocksOnOne * most) {
        return std::nullopt;
    }
    QSet<Place> places;
    const auto enter = [&](const QRectF& r) {
        const auto [left, right] = grid.columns(r.left(), r.right());
        const auto [top, bottom] = grid.rows(r.top(), r.bottom());
        if ((right - left + 1) > most || (right - left + 1) * (bottom - top + 1) > most) {
            return false;
        }
        for (qint64 row = top; row <= bottom; ++row) {
            for (qint64 column = left; column <= right; ++column) {
                places.insert({int(row), int(column)});
            }
        }
        return places.size() <= most;
    };
    for (const QRectF& r : m_large) {
        if (!enter(r)) {
            return std::nullopt;
        }
    }
    for (auto it = m_blocks.begin(); it != m_blocks.end(); ++it) {
        const QPointF origin(it.key().first * kBlockSize, it.key().second * kBlockSize);
        for (int y = 0; y < kBlock; ++y) {
            // Runs of cells: a full row is one
            for (quint32 bits = (*it)[size_t(y)]; bits != 0;) {
                const int first = int(qCountTrailingZeroBits(bits));
                const quint32 rest = ~(bits >> first);
                const int length = rest == 0 ? kBlock : int(qCountTrailingZeroBits(rest));
                bits &= first + length >= kBlock ? 0u : ~0u << (first + length);
                const QRectF run(origin + QPointF(first, y) * kCell, QSizeF(length, 1) * kCell);
                // Not the cells that only touch it. And the margin is no part of it.
                if (!enter(run.intersected(m_bounds).adjusted(0.001, 0.001, -0.001, -0.001))) {
                    return std::nullopt;
                }
            }
        }
    }
    QVector<Place> sorted(places.begin(), places.end());
    std::sort(sorted.begin(), sorted.end());
    return sorted;
}

bool CanvasSheets::arrange(std::optional<Size> size)
{
    m_sheets.clear();
    m_places.clear();
    if (isEmpty()) {
        return false;
    }
    std::optional<QVector<Place>> places;
    for (const Size candidate : kSizes) {
        if (size && candidate != *size) {
            continue;
        }
        const bool isLast = size || candidate == kSizes.back();
        const int most = isLast ? kMostSheets : kGoodCount;
        const QSizeF upright = paperOf(candidate);
        for (const QSizeF& paper : {upright, upright.transposed()}) {
            const Grid grid = gridFor(paper);
            auto found = used(grid, most);
            if (found && (!places || found->size() < places->size())) {
                places = std::move(found);
                m_grid = grid;
                m_paper = paper;
                m_size = candidate;
            }
        }
        if (places) {
            break;
        }
    }
    if (!places || places->isEmpty()) {
        return false;
    }

    // The first row and column with something on them are A and 1
    int firstColumn = places->first().second;
    for (const Place& p : *places) {
        firstColumn = qMin(firstColumn, p.second);
    }
    const int firstRow = places->first().first;
    m_grid.start += QPointF(firstColumn * m_grid.step.width(), firstRow * m_grid.step.height());
    m_sheets.reserve(places->size());
    std::map<int, int> lastInColumn;
    for (const Place& p : *places) {
        Sheet sheet;
        sheet.row = p.first - firstRow;
        sheet.column = p.second - firstColumn;
        sheet.ownArea = QRectF(m_grid.start + QPointF(sheet.column * m_grid.step.width(),
                                                      sheet.row * m_grid.step.height()),
                               m_grid.step);
        const qreal more = m_grid.overlap / 2;
        sheet.area = sheet.ownArea.adjusted(-more, -more, more, more);
        const int index = int(m_sheets.size());
        if (index > 0 && m_sheets[index - 1].row == sheet.row) {
            sheet.next[Left] = index - 1;
            m_sheets[index - 1].next[Right] = index;
        }
        if (const auto above = lastInColumn.find(sheet.column); above != lastInColumn.end()) {
            sheet.next[Up] = above->second;
            m_sheets[above->second].next[Down] = index;
        }
        lastInColumn[sheet.column] = index;
        m_places[{sheet.row, sheet.column}] = index;
        m_sheets.append(sheet);
    }
    return true;
}

QVector<int> CanvasSheets::showing(const QRectF& rect) const
{
    QVector<int> found;
    const qreal more = m_grid.overlap / 2;
    const QRectF r = rect.adjusted(-more, -more, more, more);
    const auto [left, right] = m_grid.columns(r.left(), r.right());
    const auto [top, bottom] = m_grid.rows(r.top(), r.bottom());
    if (right - left >= m_sheets.size() || bottom - top >= m_sheets.size()
        || (right - left + 1) * (bottom - top + 1) >= m_sheets.size()) {
        for (int i = 0; i < m_sheets.size(); ++i) {
            const Sheet& s = m_sheets[i];
            if (s.column >= left && s.column <= right && s.row >= top && s.row <= bottom) {
                found.append(i);
            }
        }
        return found;
    }
    for (qint64 row = top; row <= bottom; ++row) {
        for (qint64 column = left; column <= right; ++column) {
            if (const auto it = m_places.find({int(row), int(column)}); it != m_places.end()) {
                found.append(it->second);
            }
        }
    }
    return found;
}
