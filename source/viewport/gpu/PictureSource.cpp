// ============================================================================
// PictureSource - Implementation
// ============================================================================

#include "PictureSource.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {

/// In the format of windows, Qt on Windows would draw text with coloured edges
/// (ClearType), and on something transparent blur them into grey. In this one it
/// smooths text as the other systems do.
#ifdef Q_OS_WIN
constexpr QImage::Format kPaintFormat = QImage::Format_RGBA8888_Premultiplied;
#else
constexpr QImage::Format kPaintFormat = QImage::Format_ARGB32_Premultiplied;
#endif

} // namespace

QSize PictureLevel::pixels() const
{
    const auto length = [this](qreal units) {
        return std::max(1, int(std::ceil(units * scale - 1e-3)));
    };
    return QSize(length(bounds.width()), length(bounds.height()));
}

QRect PictureLevel::cellsIn(const QRectF& part) const
{
    const QRect all(QPoint(0, 0), pixels());
    if (side == 0) {
        return part.intersects(bounds) ? QRect(0, 0, 1, 1) : QRect();
    }
    const QRect seen = QRectF((part.topLeft() - bounds.topLeft()) * scale, part.size() * scale)
                           .toAlignedRect() & all;
    return seen.isEmpty() ? QRect()
                          : QRect(QPoint(seen.left() / side, seen.top() / side),
                                  QPoint(seen.right() / side, seen.bottom() / side));
}

QRect PictureLevel::cell(QPoint at) const
{
    const QRect all(QPoint(0, 0), pixels());
    return side == 0 ? all : QRect(at * side, QSize(side, side)) & all;
}

QRect PictureLevel::texture(QPoint at) const
{
    return cell(at).adjusted(-kMargin, -kMargin, kMargin, kMargin) & QRect(QPoint(0, 0), pixels());
}

QRectF PictureLevel::units(const QRect& pixels) const
{
    return QRectF(bounds.topLeft() + QPointF(pixels.topLeft()) / scale,
                  QSizeF(pixels.size()) / scale);
}

qreal PictureLevel::bucket(qreal scale)
{
    return std::exp2(std::ceil(2.0 * std::log2(scale) - 0.01) / 2.0);
}

PictureLevels PictureLevels::ofPainted(QRectF bounds, qreal scale, const QPointF& topLeft)
{
    const auto beyond = [](qreal v) { return v - std::floor(v + 1e-6); };
    bounds.adjust(-beyond(topLeft.x()) / scale, -beyond(topLeft.y()) / scale, 0, 0);
    const qreal largest = std::min(kMaxSide / std::max(bounds.width(), bounds.height()),
                                   std::sqrt(kMaxPixels / (bounds.width() * bounds.height())));
    PictureLevels out;
    if (scale <= largest) {
        out.whole = {bounds, scale, 0};
    } else {
        // The same at every scale from here on
        out.whole = {bounds, PictureLevel::bucket(largest / std::sqrt(2.0)), 0};
        out.cells = {bounds, scale, kCellSide};
    }
    return out;
}

PictureLevels PictureLevels::ofImage(const QSize& size, qreal scale)
{
    const QRectF bounds(QPointF(0, 0), size);
    const int longest = std::max(size.width(), size.height());
    const qreal largest = std::min(1.0, qreal(kMaxSide) / longest);
    const qreal needed = scale * (1.0 - 1e-6);
    PictureLevels out;
    out.whole = {bounds, largest, 0};
    if (largest < 1.0 && scale > largest * 1.1) {
        qreal halved = 1.0;
        while (halved / 2.0 >= needed) {
            halved /= 2.0;
        }
        out.cells = {bounds, halved, kCellSide};
        return out;
    }
    while (out.halvings < kMaxHalvings && out.whole.scale / 2.0 >= needed) {
        out.whole.scale /= 2.0;
        ++out.halvings;
    }
    return out;
}

QImage PictureSource::render(const PictureLevel& level, const QRect& part, bool bgra) const
{
    QImage out;
    if (paint) {
        out = QImage(part.size(), kPaintFormat);
        out.fill(Qt::transparent);
        QPainter painter(&out);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing
                               | QPainter::SmoothPixmapTransform);
        painter.translate(-part.topLeft());
        painter.scale(level.scale, level.scale);
        painter.translate(-level.bounds.topLeft());
        paint(painter);
    } else {
        const QRect whole = image.rect();
        const QSizeF perPixel(1.0 / level.scale, 1.0 / level.scale);
        // Cells begin on whole pixels of the image, because it is only ever
        // halved for them. The last ones may reach beyond its edge.
        const QRect from(int(std::lround(part.x() * perPixel.width())),
                         int(std::lround(part.y() * perPixel.height())),
                         int(std::lround(part.width() * perPixel.width())),
                         int(std::lround(part.height() * perPixel.height())));
        out = part.topLeft().isNull() && part.size() == level.pixels()
            ? image : image.copy(from & whole);
        if (out.size() != part.size()) {
            out = out.scaled(part.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
    }
    const bool opaque = !out.hasAlphaChannel();
    return std::move(out).convertToFormat(
        !bgra ? QImage::Format_RGBA8888_Premultiplied
              : opaque ? QImage::Format_RGB32 : QImage::Format_ARGB32_Premultiplied);
}
