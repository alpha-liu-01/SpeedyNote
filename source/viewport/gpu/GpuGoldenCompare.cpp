// ============================================================================
// GpuGoldenCompare - Implementation
// ============================================================================

#include "GpuGoldenCompare.h"

#include <algorithm>
#include <cstdlib>

namespace {

// A pixel is surely of a colour within kNear of it, and possibly of it within
// kFar. The gap absorbs antialiasing: an edge pixel one rasteriser covers by a
// quarter and the other by half is "possibly" in both. Backgrounds closer to
// each other than that (white paper on the light grey canvas) get a smaller
// radius, half their distance, or one could stand in for the other.
constexpr int kNear = 16;
constexpr int kFar = 64;

int distance(QRgb a, QRgb b)
{
    return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                     std::abs(qBlue(a) - qBlue(b))});
}

/// Which shapes each pixel surely and possibly belongs to, one bit per shape:
/// the backgrounds in order, then ink.
struct ShapeMasks {
    QVector<quint8> sure, maybe;
    int width = 0, height = 0;

    ShapeMasks(const QImage& image, const QVector<QRgb>& backgrounds)
        : sure(image.width() * image.height()), maybe(sure.size()),
          width(image.width()), height(image.height())
    {
        const quint8 ink = quint8(1u << backgrounds.size());
        QVector<int> far(backgrounds.size(), kFar);
        for (int b = 0; b < backgrounds.size(); ++b) {
            for (int o = 0; o < backgrounds.size(); ++o) {
                if (o != b) {
                    far[b] = std::clamp(distance(backgrounds[b], backgrounds[o]) / 2, kNear, far[b]);
                }
            }
        }
        for (int y = 0; y < height; ++y) {
            const auto* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
            for (int x = 0; x < width; ++x) {
                int nearest = 255;
                quint8 s = 0, m = 0;
                for (int b = 0; b < backgrounds.size(); ++b) {
                    const int d = distance(line[x], backgrounds[b]);
                    nearest = std::min(nearest, d);
                    if (d <= kNear) s |= quint8(1u << b);
                    if (d <= far[b]) m |= quint8(1u << b);
                }
                if (nearest > kFar) s |= ink;
                if (nearest > kNear) m |= ink;
                sure[y * width + x] = s;
                maybe[y * width + x] = m;
            }
        }
    }

    /// Everything the 3x3 pixels around (x, y) may belong to.
    quint8 around(int x, int y) const
    {
        quint8 bits = 0;
        for (int j = std::max(0, y - 1); j <= std::min(height - 1, y + 1); ++j) {
            for (int i = std::max(0, x - 1); i <= std::min(width - 1, x + 1); ++i) {
                bits |= maybe[j * width + i];
            }
        }
        return bits;
    }
};

} // namespace

QString GpuGoldenResult::summary() const
{
    return QStringLiteral("colour %1% (%2), shape missing %3 extra %4 (%5)")
        .arg(colourPercent, 0, 'f', 3)
        .arg(colourOk ? QStringLiteral("ok") : QStringLiteral("FAIL"))
        .arg(missing)
        .arg(extra)
        .arg(shapeOk ? QStringLiteral("ok") : QStringLiteral("FAIL"));
}

GpuGoldenResult GpuGolden::compare(const QImage& referenceIn, const QImage& frameIn,
                                   const QVector<QColor>& backgroundsIn)
{
    GpuGoldenResult result;
    if (referenceIn.isNull() || referenceIn.size() != frameIn.size()) {
        return result;
    }
    const QImage reference = referenceIn.convertToFormat(QImage::Format_RGB32);
    const QImage frame = frameIn.convertToFormat(QImage::Format_RGB32);
    QVector<QRgb> backgrounds;
    for (const QColor& c : backgroundsIn) {
        if (!backgrounds.contains(c.rgb())) {
            backgrounds.append(c.rgb());
        }
    }
    Q_ASSERT(backgrounds.size() < 8);  // one bit each, plus ink

    const ShapeMasks a(reference, backgrounds);
    const ShapeMasks b(frame, backgrounds);
    result.diff = QImage(reference.size(), QImage::Format_RGB32);
    qint64 close = 0;
    for (int y = 0; y < reference.height(); ++y) {
        const auto* r = reinterpret_cast<const QRgb*>(reference.constScanLine(y));
        const auto* f = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
        auto* d = reinterpret_cast<QRgb*>(result.diff.scanLine(y));
        for (int x = 0; x < reference.width(); ++x) {
            const int i = y * reference.width() + x;
            const int grey = qGray(r[x]) / 3;
            d[x] = qRgb(grey, grey, grey);
            if (distance(r[x], f[x]) <= kColourTolerance) {
                ++close;
            } else {
                d[x] = qRgb(255, 0, 255);
            }
            if (a.sure[i] & ~b.around(x, y)) {
                ++result.missing;
                d[x] = qRgb(255, 0, 0);
            }
            if (b.sure[i] & ~a.around(x, y)) {
                ++result.extra;
                d[x] = qRgb(0, 80, 255);
            }
        }
    }
    result.colourPercent = 100.0 * double(close) / (double(reference.width()) * reference.height());
    result.colourOk = result.colourPercent >= kColourPercent;
    result.shapeOk = result.missing == 0 && result.extra == 0;
    return result;
}
