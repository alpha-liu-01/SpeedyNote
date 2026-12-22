// ============================================================================
// ContainerFile - Implementation
// ============================================================================

#include "ContainerFile.h"

#include "../objects/ImageObject.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

QString ContainerRequest::pathStem() const
{
    return isPage() ? bundlePath + QStringLiteral("/pages/") + uuid
                    : bundlePath + QStringLiteral("/tiles/%1,%2").arg(tile.first).arg(tile.second);
}

ContainerFile ContainerFile::read(const ContainerRequest& request)
{
    ContainerFile out;
    QFile file(request.pathStem() + QStringLiteral(".json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return out;
    }
    QJsonParseError parseError;
    out.json = QJsonDocument::fromJson(file.readAll(), &parseError).object();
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
            std::make_unique<VectorLayer>(VectorLayer::fromJson(layer.toObject())));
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

    QFile ocr(request.pathStem() + QStringLiteral(".ocr.json"));
    if (ocr.exists() && ocr.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(ocr.readAll(), &parseError);
        if (parseError.error == QJsonParseError::NoError) {
            out.ocr = doc.object();
        }
    }
    return out;
}
