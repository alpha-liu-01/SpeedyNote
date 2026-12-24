#pragma once

// ============================================================================
// GpuGoldenCompare - is a GPU frame the same picture as the CPU's? (R3 Q7.1)
// ============================================================================
// Two rasterisers never agree to the byte, so two tolerant checks:
//
//   Colour  at least 99.5% of pixels agree within 8/255 per channel, either
//           themselves or in the average of the 3x3 pixels around them. The
//           average forgives how a rasteriser splits an edge between two
//           pixels, which on a page full of ink is most of what differs, but
//           not a line that is too dark, too light or too wide.
//   Shape   every pixel clearly part of something in one frame has a pixel of
//           the same thing within 1 px in the other, both ways. "Something" is
//           each given background colour, unless it is the soft edge between two
//           others, and everything that is none of them (ink). A thin stroke
//           that goes missing, moves or fattens by 2 px fails here even though it
//           is a tiny share of the pixels. Fewer than kShapeCluster such pixels
//           together (times the device pixel ratio) are rounding, not a shape.
// ============================================================================

#include <QColor>
#include <QImage>
#include <QString>
#include <QVector>

struct GpuGoldenResult {
    bool colourOk = false;
    bool shapeOk = false;
    double colourPercent = 0.0;  ///< Pixels within the colour tolerance
    int missing = 0;             ///< Reference shape pixels the frame lacks
    int extra = 0;               ///< Frame shape pixels the reference lacks
    QImage diff;                 ///< Magenta: colour. Red: missing. Blue: extra.

    bool ok() const { return colourOk && shapeOk; }
    QString summary() const;
};

namespace GpuGolden {

constexpr int kColourTolerance = 8;        // of 255, per channel
constexpr double kColourPercent = 99.5;
constexpr int kShapeCluster = 5;           // touching pixels; a faint dot covers 2x2

/// @p backgrounds: the flat colours under the content (canvas and paper).
GpuGoldenResult compare(const QImage& reference, const QImage& frame,
                        const QVector<QColor>& backgrounds);

} // namespace GpuGolden
