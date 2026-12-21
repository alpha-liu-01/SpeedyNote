#pragma once

// ============================================================================
// GpuGoldenCompare - is a GPU frame the same picture as the CPU's? (R3 Q7.1)
// ============================================================================
// Two rasterisers never agree to the byte, so two tolerant checks:
//
//   Colour  at least 99.5% of pixels within 8/255 per channel.
//   Shape   every pixel clearly part of something in one frame has a pixel of
//           the same thing within 1 px in the other, both ways. "Something" is
//           each given background colour, and everything that is none of them
//           (ink). A thin stroke that goes missing, moves or fattens by 2 px
//           fails here even though it is a tiny share of the pixels.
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

/// @p backgrounds: the flat colours under the content (canvas and paper).
GpuGoldenResult compare(const QImage& reference, const QImage& frame,
                        const QVector<QColor>& backgrounds);

} // namespace GpuGolden
