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
        QVector<int> reach(backgrounds.size(), kFar);
        for (int b = 0; b < backgrounds.size(); ++b) {
            for (int o = 0; o < backgrounds.size(); ++o) {
                if (o != b) {
                    reach[b] = std::clamp(distance(backgrounds[b], backgrounds[o]) / 2, kNear, reach[b]);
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
                    if (d <= reach[b]) m |= quint8(1u << b);
                }
                if (nearest > kFar) s |= ink;
                if (nearest > kNear) m |= ink;
                sure[y * width + x] = s;
                maybe[y * width + x] = m;
            }
        }
        dropSoftEdges(image, ink);
    }

    /// The soft edge of a line can have the colour of another background, all
    /// along it. It is a single row of pixels, darker than what is on one side and
    /// lighter than on the other: then it surely is nothing.
    void dropSoftEdges(const QImage& image, quint8 ink)
    {
        const QVector<quint8> all = sure;
        const auto at = [&](int x, int y) {
            return x >= 0 && y >= 0 && x < width && y < height ? all[y * width + x] : quint8(0);
        };
        for (int y = 1; y + 1 < height; ++y) {
            for (int x = 1; x + 1 < width; ++x) {
                quint8& own = sure[y * width + x];
                if ((own & ~ink) == 0) {
                    continue;
                }
                quint8 areas = 0;
                for (const int dy : {-1, 1}) {
                    for (const int dx : {-1, 1}) {
                        areas |= at(x + dx, y) & at(x, y + dy) & at(x + dx, y + dy);
                    }
                }
                if ((own & ~areas & ~ink) == 0) {
                    continue;
                }
                const int grey = qGray(image.pixel(x, y));
                for (const QPoint d : {QPoint(1, 0), QPoint(0, 1), QPoint(1, 1), QPoint(1, -1)}) {
                    const int a = qGray(image.pixel(x - d.x(), y - d.y())) - grey;
                    const int b = grey - qGray(image.pixel(x + d.x(), y + d.y()));
                    if ((a > kNear && b > kNear) || (a < -kNear && b < -kNear)) {
                        own &= quint8(areas | ink);
                    }
                }
            }
        }
    }

    /// Per pixel, everything the 3x3 pixels around it may belong to.
    QVector<quint8> around() const
    {
        QVector<quint8> rows(maybe.size()), out(maybe.size());
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const int i = y * width + x;
                rows[i] = quint8(maybe[i] | (x > 0 ? maybe[i - 1] : 0)
                                 | (x + 1 < width ? maybe[i + 1] : 0));
            }
        }
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const int i = y * width + x;
                out[i] = quint8(rows[i] | (y > 0 ? rows[i - width] : 0)
                                | (y + 1 < height ? rows[i + width] : 0));
            }
        }
        return out;
    }
};

/// The average of the 3x3 pixels around each pixel (fewer at the border).
QImage averaged(const QImage& image)
{
    const int width = image.width(), height = image.height();
    // Sums of three rows per column, moved down one row at a time
    struct Sum { int r = 0, g = 0, b = 0; };
    QVector<Sum> columns(width);
    const auto addRow = [&](int y, int sign) {
        const auto* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < width; ++x) {
            columns[x].r += sign * qRed(line[x]);
            columns[x].g += sign * qGreen(line[x]);
            columns[x].b += sign * qBlue(line[x]);
        }
    };
    QImage out(image.size(), QImage::Format_RGB32);
    addRow(0, 1);
    for (int y = 0; y < height; ++y) {
        if (y + 1 < height) {
            addRow(y + 1, 1);
        }
        if (y >= 2) {
            addRow(y - 2, -1);
        }
        const int rows = std::min(height - 1, y + 1) - std::max(0, y - 1) + 1;
        auto* to = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const int from = std::max(0, x - 1), last = std::min(width - 1, x + 1);
            Sum s;
            for (int i = from; i <= last; ++i) {
                s.r += columns[i].r;
                s.g += columns[i].g;
                s.b += columns[i].b;
            }
            const int n = rows * (last - from + 1);
            to[x] = qRgb(s.r / n, s.g / n, s.b / n);
        }
    }
    return out;
}

/// Clears marks in groups of fewer than @p atLeast that touch each other;
/// returns how many marks are left.
int keepClusters(QVector<quint8>& marks, int width, int height, int atLeast)
{
    int left = 0;
    QVector<int> cluster;
    for (int start = 0; start < marks.size(); ++start) {
        if (marks[start] != 1) {  // 1: marked, 2: counted
            continue;
        }
        cluster = {start};
        marks[start] = 2;
        for (int next = 0; next < cluster.size(); ++next) {
            const int x = cluster[next] % width, y = cluster[next] / width;
            for (int j = std::max(0, y - 1); j <= std::min(height - 1, y + 1); ++j) {
                for (int i = std::max(0, x - 1); i <= std::min(width - 1, x + 1); ++i) {
                    if (marks[j * width + i] == 1) {
                        marks[j * width + i] = 2;
                        cluster.append(j * width + i);
                    }
                }
            }
        }
        if (cluster.size() < atLeast) {
            for (int i : std::as_const(cluster)) {
                marks[i] = 0;
            }
        } else {
            left += int(cluster.size());
        }
    }
    return left;
}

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
    const QImage referenceAverage = averaged(reference);
    const QImage frameAverage = averaged(frame);
    QVector<quint8> missing(a.sure.size()), extra(a.sure.size());
    const QVector<quint8> aroundA = a.around();
    const QVector<quint8> aroundB = b.around();
    for (int i = 0; i < missing.size(); ++i) {
        missing[i] = (a.sure[i] & ~aroundB[i]) != 0;
        extra[i] = (b.sure[i] & ~aroundA[i]) != 0;
    }
    const int atLeast = std::max(kShapeCluster,
                                 qRound(kShapeCluster * referenceIn.devicePixelRatio()));
    result.missing = keepClusters(missing, reference.width(), reference.height(), atLeast);
    result.extra = keepClusters(extra, reference.width(), reference.height(), atLeast);

    result.diff = QImage(reference.size(), QImage::Format_RGB32);
    result.diff.setDevicePixelRatio(referenceIn.devicePixelRatio());
    qint64 close = 0;
    for (int y = 0; y < reference.height(); ++y) {
        const auto* r = reinterpret_cast<const QRgb*>(reference.constScanLine(y));
        const auto* f = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
        const auto* ra = reinterpret_cast<const QRgb*>(referenceAverage.constScanLine(y));
        const auto* fa = reinterpret_cast<const QRgb*>(frameAverage.constScanLine(y));
        auto* d = reinterpret_cast<QRgb*>(result.diff.scanLine(y));
        for (int x = 0; x < reference.width(); ++x) {
            const int i = y * reference.width() + x;
            const int grey = qGray(r[x]) / 3;
            d[x] = qRgb(grey, grey, grey);
            if (distance(r[x], f[x]) <= kColourTolerance
                || distance(ra[x], fa[x]) <= kColourTolerance) {
                ++close;
            } else {
                d[x] = qRgb(255, 0, 255);
            }
            if (missing[i]) {
                d[x] = qRgb(255, 0, 0);
            }
            if (extra[i]) {
                d[x] = qRgb(0, 80, 255);
            }
        }
    }
    result.colourPercent = 100.0 * double(close) / (double(reference.width()) * reference.height());
    result.colourOk = result.colourPercent >= kColourPercent;
    result.shapeOk = result.missing == 0 && result.extra == 0;
    return result;
}
