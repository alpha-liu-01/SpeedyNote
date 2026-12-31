// ============================================================================
// ThemeIcons - Implementation
// ============================================================================

#include "ThemeIcons.h"

#include <QFile>
#include <QPainter>
#include <QSet>
#include <QSvgRenderer>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <cmath>
#include <vector>

namespace {

constexpr qint64 kLargestFile = 64 * 1024;
constexpr int kMostElements = 300;
constexpr int kDeepest = 12;

bool isShape(QStringView name)
{
    static const QSet<QString> shapes{
        QStringLiteral("svg"),     QStringLiteral("g"),       QStringLiteral("path"),
        QStringLiteral("rect"),    QStringLiteral("circle"),  QStringLiteral("ellipse"),
        QStringLiteral("line"),    QStringLiteral("polygon"), QStringLiteral("polyline"),
    };
    return shapes.contains(name.toString());
}

bool isOfShape(QStringView name)
{
    static const QSet<QString> known{
        QStringLiteral("viewBox"),      QStringLiteral("width"),           QStringLiteral("height"),
        QStringLiteral("d"),            QStringLiteral("points"),          QStringLiteral("transform"),
        QStringLiteral("x"),            QStringLiteral("y"),               QStringLiteral("rx"),
        QStringLiteral("ry"),           QStringLiteral("r"),               QStringLiteral("cx"),
        QStringLiteral("cy"),           QStringLiteral("x1"),              QStringLiteral("y1"),
        QStringLiteral("x2"),           QStringLiteral("y2"),              QStringLiteral("fill"),
        QStringLiteral("fill-rule"),    QStringLiteral("fill-opacity"),    QStringLiteral("stroke"),
        QStringLiteral("stroke-width"), QStringLiteral("stroke-linecap"),  QStringLiteral("stroke-linejoin"),
        QStringLiteral("opacity"),      QStringLiteral("stroke-opacity"),  QStringLiteral("stroke-miterlimit"),
        QStringLiteral("stroke-dasharray"),
    };
    return known.contains(name.toString());
}

/// Blurs a square picture of one value for each pixel.
std::vector<float> blurred(const std::vector<float>& from, int side, double sigma)
{
    if (sigma <= 0) {
        return from;
    }
    const int reach = int(std::ceil(sigma * 3));
    std::vector<float> weight(size_t(reach) + 1);
    float sum = 0;
    for (int i = 0; i <= reach; ++i) {
        weight[size_t(i)] = float(std::exp(-i * i / (2 * sigma * sigma)));
        sum += weight[size_t(i)] * (i ? 2 : 1);
    }
    std::vector<float> row(from.size()), all(from.size());
    const auto pass = [&](const std::vector<float>& in, std::vector<float>& out, int along, int across) {
        for (int line = 0; line < side; ++line) {
            for (int at = 0; at < side; ++at) {
                float value = 0;
                for (int i = qMax(-reach, -at); i <= qMin(reach, side - 1 - at); ++i) {
                    value += in[size_t(line * across + (at + i) * along)] * weight[size_t(qAbs(i))];
                }
                out[size_t(line * across + at * along)] = value / sum;
            }
        }
    };
    pass(from, row, 1, side);
    pass(row, all, side, 1);
    return all;
}

} // namespace

QByteArray ThemeIcons::shapes(const QByteArray& svg, const QColor& color)
{
    QByteArray clean;
    QXmlStreamReader in(svg);
    in.setNamespaceProcessing(false);
    QXmlStreamWriter out(&clean);
    int elements = 0, depth = 0;
    while (!in.atEnd()) {
        switch (in.readNext()) {
        case QXmlStreamReader::DTD:
            return {};  // icons have none, and it can hold entities
        case QXmlStreamReader::StartElement: {
            if (++elements > kMostElements || depth >= kDeepest || (depth == 0 && in.name() != QLatin1String("svg"))) {
                return {};
            }
            if (!isShape(in.name())) {
                in.skipCurrentElement();
                break;
            }
            ++depth;
            out.writeStartElement(in.name().toString());
            if (depth == 1) {
                out.writeAttribute(QStringLiteral("xmlns"), QStringLiteral("http://www.w3.org/2000/svg"));
            }
            for (const QXmlStreamAttribute& attribute : in.attributes()) {
                QString value = attribute.value().toString();
                if (!isOfShape(attribute.qualifiedName()) || value.contains(QLatin1String("url"), Qt::CaseInsensitive)) {
                    continue;
                }
                if (value == QLatin1String("currentColor")
                    || value.compare(QLatin1String("#232629"), Qt::CaseInsensitive) == 0) {
                    value = color.name();
                }
                out.writeAttribute(attribute.qualifiedName().toString(), value);
            }
            break;
        }
        case QXmlStreamReader::EndElement:
            out.writeEndElement();
            --depth;
            break;
        default:
            break;
        }
    }
    return in.hasError() || elements == 0 ? QByteArray() : clean;
}

QImage ThemeIcons::draw(const QString& path, const QColor& color, int size)
{
    QFile file(path);
    if (path.isEmpty() || size <= 0 || file.size() > kLargestFile || !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QSvgRenderer renderer(shapes(file.readAll(), color));
    if (!renderer.isValid()) {
        return {};
    }
    renderer.setAspectRatioMode(Qt::KeepAspectRatio);
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter);
    return image;
}

QImage ThemeIcons::shadow(const QVector<Style::Shadow>& layers, int corner, qreal dpr)
{
    const int side = int(std::ceil((2 * (kShadowRoom + corner) + 4) * dpr));
    const double all = side / dpr;
    std::vector<float> through(size_t(side) * size_t(side), 1.0f);  // what still shines through
    for (const Style::Shadow& layer : layers) {
        QImage shape(side, side, QImage::Format_Grayscale8);
        shape.fill(0);
        {
            QPainter painter(&shape);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.scale(dpr, dpr);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::white);
            const double from = kShadowRoom - layer.grow, size = all - 2 * from;
            painter.drawRoundedRect(QRectF(from, from + layer.down, size, size), corner + layer.grow, corner + layer.grow);
        }
        std::vector<float> cover(through.size());
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                cover[size_t(y * side + x)] = shape.constScanLine(y)[x] / 255.0f;
            }
        }
        cover = blurred(cover, side, layer.blur / 2.0 * dpr);
        for (size_t i = 0; i < cover.size(); ++i) {
            through[i] *= 1.0f - float(layer.black) / 100.0f * cover[i];
        }
    }
    QImage image(side, side, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < side; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < side; ++x) {
            line[x] = qRgba(0, 0, 0, qRound(255 * (1.0f - through[size_t(y * side + x)])));
        }
    }
    return image;
}
