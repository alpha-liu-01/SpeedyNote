#pragma once

// ============================================================================
// PictureSource - what QPainter draws for the GPU canvas (R4 Task 4.5)
// ============================================================================
// Text, and whatever else is simpler to draw with QPainter than with triangles,
// becomes a texture, and so do images. A source draws any part of its picture at
// any scale, on any thread.
//
// PictureLevel is the arithmetic: a picture at one scale, in one piece or cut
// into cells, so that only what is in view needs to be made when it is large.
// ============================================================================

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QRectF>
#include <QSize>

#include <cmath>
#include <functional>

class QPainter;

struct PictureLevel {
    /// Cells carry this many pixels of their neighbours, for smooth scaling.
    static constexpr int kMargin = 1;

    QRectF bounds;       ///< The picture, in units of its own
    qreal scale = 0.0;   ///< Pixels per unit; 0: there is none
    int side = 0;        ///< Of a cell, in pixels; 0: one piece

    bool isNull() const { return scale <= 0.0; }
    /// Of the same picture: whether one is as sharp as the other.
    bool matches(const PictureLevel& other) const
    {
        return same(scale, other.scale) && side == other.side;
    }
    static bool same(qreal a, qreal b) { return std::abs(a - b) <= 1e-6 * b; }

    QSize pixels() const;
    /// The cells that show @p part (units), as column and row.
    QRect cellsIn(const QRectF& part) const;
    /// The pixels a cell shows.
    QRect cell(QPoint at) const;
    /// The same with its margin: the pixels of its texture.
    QRect texture(QPoint at) const;
    /// Pixels in units.
    QRectF units(const QRect& pixels) const;

    /// The smallest power of the square root of 2 that is at least @p scale: a
    /// scale to use while zooming, without a new picture for every frame.
    static qreal bucket(qreal scale);
};

/// What to keep of a picture shown at some scale: all of it in one piece, as
/// sharp as a reasonable size allows, and where that is not enough, cells.
struct PictureLevels {
    /// A piece is at most this long, and this many pixels.
    static constexpr int kMaxSide = 2048;
    static constexpr qreal kMaxPixels = 4.0 * 1024 * 1024;
    static constexpr int kCellSide = 1024;

    /// An image is halved this often at most.
    static constexpr int kMaxHalvings = 8;

    PictureLevel whole;
    PictureLevel cells;  ///< Null: not needed
    int halvings = 0;    ///< Of an image, for the whole

    /// Something that can be drawn at any scale; @p scale in pixels per unit.
    /// @p topLeft is where that of the bounds goes on the screen. If it falls
    /// between two pixels, the picture begins at the one before, so that the
    /// pixels of both are the same.
    static PictureLevels ofPainted(QRectF bounds, qreal scale, const QPointF& topLeft = QPointF());
    /// An image of @p size, a pixel per unit. It is only ever halved, so that
    /// zooming seldom needs a new one, and the GPU makes it at most that much
    /// smaller, which it does well. Textures that hold all the halved versions
    /// (mipmaps) would do too, but take 100 ms to be ready on a Mali-T860.
    static PictureLevels ofImage(const QSize& size, qreal scale);
};

struct PictureSource {
    /// Draws the picture in its units. Or:
    std::function<void(QPainter&)> paint;
    /// It is an image: a pixel per unit.
    QImage image;

    /// Pixels @p part of @p level, as the GPU takes them: premultiplied, BGRA in
    /// memory or, if not @p bgra, RGBA.
    QImage render(const PictureLevel& level, const QRect& part, bool bgra) const;
};
