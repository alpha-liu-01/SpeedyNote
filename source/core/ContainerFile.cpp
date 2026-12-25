// ============================================================================
// ContainerFile - Implementation
// ============================================================================

#include "ContainerFile.h"

#include "BundleSave.h"

#include "../objects/ImageObject.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include <charconv>
#include <cstring>

namespace {

/// A JSON number at @p at, which is moved past it.
bool readNumber(const char*& at, const char* end, double& out)
{
    const auto digit = [end](const char* c) { return c < end && *c >= '0' && *c <= '9'; };
    if (!digit(at) && !(*at == '-' && digit(at + 1))) {
        return false;
    }
#ifdef __cpp_lib_to_chars
    const auto [next, error] = std::from_chars(at, end, out);
    at = next;
    return error == std::errc();
#else
    const char* begin = at;
    while (digit(at) || (at < end && std::strchr("+-.eE", *at))) {
        ++at;
    }
    bool ok = false;
    out = QByteArrayView(begin, at).toDouble(&ok);
    return ok;
#endif
}

/// The points of a stroke as StrokePoint::toJson() writes them, from after the
/// "[" at @p at to after the "]". False if anything else is there.
bool readPoints(const char*& at, const char* end, QVector<StrokePoint>& out)
{
    const auto next = [&](char c) { return at < end && *at == c && (++at, true); };
    out.clear();
    if (next(']')) {
        return true;
    }
    do {
        StrokePoint point = StrokePoint::fromJson({});
        if (!next('{')) {
            return false;
        }
        do {
            double value = 0.0;
            if (end - at < 5 || at[0] != '"' || at[2] != '"' || at[3] != ':') {
                return false;
            }
            const char key = at[1];
            at += 4;
            if (!readNumber(at, end, value)) {
                return false;
            }
            switch (key) {
            case 'x': point.pos.setX(value); break;
            case 'y': point.pos.setY(value); break;
            case 'p': point.pressure = value; break;
            case 't': point.timestamp = static_cast<qint64>(value); break;
            default: return false;
            }
        } while (next(','));
        if (!next('}')) {
            return false;
        }
        out.append(point);
    } while (next(','));
    return next(']');
}

/**
 * @brief Takes the strokes' points out of a page's or tile's JSON.
 * @return The JSON with each list of points replaced by its index in @p lists.
 *
 * Points are nearly all of a file, and QJsonDocument makes an object of each:
 * ten times the work of reading the numbers. A list not written as expected
 * stays where it is, for QJsonDocument to read.
 */
QByteArray takePoints(const QByteArray& json, QVector<QVector<StrokePoint>>& lists)
{
    // Unescaped quotes: these are keys, never text that contains the same.
    static constexpr QByteArrayView kLayers("\"layers\":["), kPoints("\"points\":["),
        kObjects("\"objects\":");
    QByteArray out;
    const char* const end = json.constData() + json.size();
    qsizetype copied = 0;
    qsizetype from = json.indexOf(kLayers);
    QVector<StrokePoint> points;
    while (from >= 0) {
        const qsizetype key = json.indexOf(kPoints, from);
        // Objects may have points of another kind
        if (key < 0 || QByteArrayView(json).sliced(from, key - from).contains(kObjects)) {
            break;
        }
        const qsizetype list = key + kPoints.size();
        const char* at = json.constData() + list;
        from = list;
        if (readPoints(at, end, points)) {
            out.append(json.constData() + copied, list - 1 - copied);
            out.append(QByteArray::number(lists.size()));
            lists.append(QVector<StrokePoint>(points.cbegin(), points.cend()));  // no spare room
            from = copied = at - json.constData();
        }
    }
    out.append(json.constData() + copied, json.size() - copied);
    return out;
}

} // namespace

QString ContainerRequest::pathStem() const
{
    return isPage() ? bundlePath + QStringLiteral("/pages/") + uuid
                    : bundlePath + QStringLiteral("/tiles/%1,%2").arg(tile.first).arg(tile.second);
}

ContainerFile ContainerFile::read(const ContainerRequest& request)
{
    ContainerFile out;
    const QString stem = request.pathStem().mid(request.bundlePath.size() + 1);
    QFile file(BundleSave::currentPath(request.bundlePath, stem + QStringLiteral(".json")));
    if (!file.open(QIODevice::ReadOnly)) {
        if (file.exists()) {
            out.status = Status::Broken;
            out.error = file.errorString();
        }
        return out;
    }
    QJsonParseError parseError;
    QVector<QVector<StrokePoint>> points;
    out.json = QJsonDocument::fromJson(takePoints(file.readAll(), points), &parseError).object();
    file.close();
    if (parseError.error != QJsonParseError::NoError) {
        out.status = Status::Broken;
        out.error = parseError.errorString();
        return out;
    }
    out.status = Status::Ok;

    const QJsonArray layers = out.json.value(QStringLiteral("layers")).toArray();
    for (const auto& layer : layers) {
        out.layers.push_back(
            std::make_unique<VectorLayer>(VectorLayer::fromJson(layer.toObject(), &points)));
    }
    out.json.remove(QStringLiteral("layers"));

    const QJsonArray objects = out.json.value(QStringLiteral("objects")).toArray();
    for (const auto& value : objects) {
        const QJsonObject object = value.toObject();
        if (object.value(QStringLiteral("type")).toString() != QLatin1String("image")
            || object.contains(QStringLiteral("embeddedImageData"))) {
            continue;
        }
        const QString path = ImageObject::resolvePath(
            object.value(QStringLiteral("imagePath")).toString(), request.bundlePath);
        if (path.isEmpty() || out.images.contains(path)) {
            continue;
        }
        const QImage image(path);
        if (!image.isNull()) {
            // The format pixmaps have, so that making one does not convert
            out.images.insert(path, image.convertToFormat(
                image.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied
                                        : QImage::Format_RGB32));
        }
    }

    QFile ocr(BundleSave::currentPath(request.bundlePath, stem + QStringLiteral(".ocr.json")));
    if (ocr.exists() && ocr.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(ocr.readAll(), &parseError);
        if (parseError.error == QJsonParseError::NoError) {
            out.ocr = doc.object();
        }
    }
    return out;
}
