#include "AdjacentPageRender.h"

#include "../objects/LinkObject.h"
#include "../objects/TextBoxObject.h"
#include "DarkModeUtils.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QImageReader>
#include <QThread>
#include <algorithm>
#include <QThreadPool>
#include <utility>

namespace AdjacentPageRender {

namespace {
std::atomic_bool stopping{false};
}

QThreadPool* pool()
{
    static QThreadPool worker;
    static const bool configured = [] {
        worker.setMaxThreadCount(1);
        // Use an isolated single worker, never consuming an exact PDF render slot.
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
        worker.setThreadPriority(QThread::LowestPriority);
#endif
        // Stop drawing QImages/text before QApplication tears down its font
        // and image backends. Closing a note itself only cancels its token.
        if (auto* app = QCoreApplication::instance()) {
            QObject::connect(app, &QCoreApplication::aboutToQuit, app, [] {
                stopping.store(true, std::memory_order_relaxed);
                worker.waitForDone();
            });
        }
        return true;
    }();
    Q_UNUSED(configured);
    return &worker;
}

QSize fitRasterSize(QSizeF pageSize, QSizeF viewportPixels)
{
    // Use the physical fit-to-page resolution (including DPR), with a cap
    // that covers normal 4K viewports without allowing unbounded allocations.
    constexpr qreal maxSide = 4096;
    constexpr qreal maxPixels = 8 * 1024 * 1024;
    if (pageSize.isEmpty() || viewportPixels.isEmpty()
        || !qIsFinite(pageSize.width()) || !qIsFinite(pageSize.height())
        || !qIsFinite(viewportPixels.width()) || !qIsFinite(viewportPixels.height())) return {};

    const qreal scale = qMin(viewportPixels.width() / pageSize.width(),
                             viewportPixels.height() / pageSize.height());
    QSizeF fitted = pageSize * scale;
    fitted *= qMin(1.0, maxSide / qMax(fitted.width(), fitted.height()));
    fitted *= qMin(1.0, qSqrt(maxPixels / (fitted.width() * fitted.height())));
    return QSize(qMax(1, qRound(fitted.width())), qMax(1, qRound(fitted.height())));
}

namespace {
bool captureLoaded(const Page& page, Request& req, bool allowOcrPreview)
{
    // Rare pathological pages should not turn an idle callback into a long
    // GUI loop. The precise renderer remains authoritative on arrival.
    if (page.layerCount() > 64 || page.objectCount() > 192
        || !page.customBackground.isNull()) return false;
    req.background = page.backgroundType;
    req.paper = page.backgroundColor;
    req.grid = page.gridColor;
    req.gridSpacing = page.gridSpacing;
    req.lineSpacing = page.lineSpacing;
    req.pdfPage = page.pdfPageNumber;
    req.pdfSourceId = page.pdfSourceId;
    req.layers.reserve(page.layerCount());
    for (int i = 0; i < page.layerCount(); ++i) {
        const VectorLayer* layer = page.layer(i);
        req.layers.append({layer->visible, layer->opacity, layer->strokes()});
    }
    req.objects.reserve(page.objectCount());
    for (const auto& obj : page.objects) {
        if (!obj->visible) continue;
        if (auto image = dynamic_cast<const ImageObject*>(obj.get())) {
            if (!image->assetPersisted() && image->encodedAssetData().isEmpty()) return false;
            req.objects.append({image->toJsonWithoutRecoveryData(), image->encodedAssetData()});
        } else if (auto link = dynamic_cast<const LinkObject*>(obj.get())) {
            if (link->region.rects.size() > 128) return false;
            req.objects.append({link->toJson(), {}});
        } else if (auto text = dynamic_cast<const TextBoxObject*>(obj.get())) {
            // Use the textbox appearance for locked OCR, without serializing
            // its derived per-word geometry or copying its layout cache.
            if ((allowOcrPreview || text->type() == QLatin1String("textbox") || text->locked)
                && text->text.size() <= 20000) {
                auto data = text->TextBoxObject::toJson();
                data["type"] = QStringLiteral("textbox");
                req.objects.append({std::move(data), {}});
            } else return false;
        } else return false;
    }
    return true;
}
} // namespace

bool capture(const Document& doc, int index, Request& req)
{
    const QString uuid = doc.pageUuidAt(index);
    if (uuid.isEmpty()) return false;
    req.bundlePath = doc.bundlePath();
    req.pageSize = doc.storedPageSize(index);
    if (req.pageSize.isEmpty()) return false;
    if (const Page* page = doc.loadedPage(index)) {
        if (!captureLoaded(*page, req, false)) return false;
    } else {
        if (req.bundlePath.isEmpty()) return false;
        req.pageFile = req.bundlePath + QStringLiteral("/pages/") + uuid + QStringLiteral(".json");
        const auto binding = doc.storedPdfPage(index);
        req.pdfSourceId = binding.first;
        req.pdfPage = binding.second;
        req.background = req.pdfPage >= 0 ? Page::BackgroundType::PDF : Page::BackgroundType::None;
        req.paper = doc.defaultBackgroundColor;
        req.grid = doc.defaultGridColor;
        req.gridSpacing = doc.defaultGridSpacing;
        req.lineSpacing = doc.defaultLineSpacing;
    }
    if (req.pdfPage >= 0) {
        if (const auto* src = doc.pdfSourceById(req.pdfSourceId)) req.pdf = *src;
    }
    return true;
}

bool captureCanvas(const Document& doc, CanvasRequest& req)
{
    if (!doc.isEdgeless() || req.bounds.isEmpty() || req.pixels.isEmpty()) return false;
    Request& defaults = req.defaults;
    defaults.bundlePath = doc.bundlePath();
    defaults.background = doc.defaultBackgroundType;
    defaults.paper = doc.defaultBackgroundColor;
    defaults.grid = doc.defaultGridColor;
    defaults.gridSpacing = doc.defaultGridSpacing;
    defaults.lineSpacing = doc.defaultLineSpacing;
    defaults.pageSize = QSizeF(Document::EDGELESS_TILE_SIZE, Document::EDGELESS_TILE_SIZE);
    if (doc.edgelessLayerCount() > 64) return false;
    for (const auto& layer : doc.edgelessLayers()) req.layers.append(layer);

    // Include boundary-crossing strokes and pasted objects without loading a
    // cold tile into the live document. Bound GUI enumeration even for a huge
    // pasted object or an unusually zoomed-out document.
    const qreal margin = qMax(100, doc.maxObjectExtent());
    const auto first = doc.tileCoordForPoint(req.bounds.topLeft() - QPointF(margin, margin));
    const auto last = doc.tileCoordForPoint(req.bounds.bottomRight() + QPointF(margin, margin));
    if (qint64(last.first) - first.first >= 32 || qint64(last.second) - first.second >= 32)
        return false;
    int capturedObjects = 0;
    for (int y = first.second; y <= last.second; ++y) {
        for (int x = first.first; x <= last.first; ++x) {
            const Document::TileCoord coord{x, y};
            const Page* tile = doc.loadedTile(coord);
            if (!tile && !doc.tileExistsOnDisk(coord)) continue;
            if (req.tiles.size() >= 64) return false;
            const QPointF origin(x * defaults.pageSize.width(), y * defaults.pageSize.height());
            Request content = defaults;
            if (tile) {
                capturedObjects += tile->objectCount();
                if (capturedObjects > 192 || !captureLoaded(*tile, content, true)) return false;
            } else {
                content.pageFile = defaults.bundlePath + QStringLiteral("/tiles/%1,%2.json").arg(x).arg(y);
            }
            req.tiles.append({origin, std::move(content)});
        }
    }
    return true;
}

namespace {

bool cancelled(const Request& req)
{
    return stopping.load(std::memory_order_relaxed)
        || (req.cancelled && req.cancelled->load(std::memory_order_relaxed));
}

bool readColdPage(Request& req, const QVector<LayerDefinition>* canvasLayers = nullptr,
                  qint64* remainingBytes = nullptr)
{
    if (req.pageFile.isEmpty()) return true;
    QFile file(req.pageFile);
    if (!file.open(QIODevice::ReadOnly)) {
        // Only an intentionally absent pristine PDF page can use the manifest.
        return !file.exists() && req.pdfPage >= 0;
    }
    constexpr qint64 maxJsonBytes = 12 * 1024 * 1024;
    const qint64 limit = remainingBytes ? qMin(*remainingBytes, maxJsonBytes) : maxJsonBytes;
    if (file.size() > limit || cancelled(req)) return false;
    const QByteArray data = file.read(limit + 1);
    if (data.size() > limit || cancelled(req)) return false;
    if (remainingBytes) *remainingBytes -= data.size();
    const auto json = QJsonDocument::fromJson(data);
    if (!json.isObject() || cancelled(req)) return false;
    const auto page = json.object();
    const bool compactTile = canvasLayers && page.contains("coord_x") && page.contains("coord_y");
    const auto readStrokes = [&](const QJsonObject& source, Layer& layer) {
        if (layer.visible) {
            const auto strokes = source["strokes"].toArray();
            layer.strokes.reserve(strokes.size());
            for (const auto& stroke : strokes) {
                if (cancelled(req)) return false;
                layer.strokes.append(VectorStroke::fromJson(stroke.toObject()));
            }
        }
        return true;
    };
    const auto layers = page["layers"].toArray();
    if (layers.size() > 64) return false;
    if (compactTile) {
        QHash<QString, QJsonObject> byId;
        for (const auto& item : layers) {
            const auto layer = item.toObject();
            byId.insert(layer["id"].toString(), layer);
        }
        for (const auto& def : *canvasLayers) {
            Layer result{def.visible, def.opacity, {}};
            if (!readStrokes(byId.value(def.id), result)) return false;
            req.layers.append(std::move(result));
        }
    } else {
        req.background = static_cast<Page::BackgroundType>(page["backgroundType"].toInt());
        req.paper = QColor(page["backgroundColor"].toString(QStringLiteral("#ffffffff")));
        req.grid = QColor(page["gridColor"].toString(QStringLiteral("#c8c8c8")));
        req.gridSpacing = page["gridSpacing"].toInt(32);
        req.lineSpacing = page["lineSpacing"].toInt(32);
        // Never draw a different PDF behind a page if its JSON and the manifest
        // disagree (e.g. a save raced this read).
        if (page["pdfSourceId"].toString() != req.pdfSourceId
            || page["pdfPageNumber"].toInt(-1) != req.pdfPage) req.pdfPage = -1;
        for (const auto& item : layers) {
            const auto layer = item.toObject();
            Layer result{layer["visible"].toBool(true), layer["opacity"].toDouble(1.0), {}};
            if (!readStrokes(layer, result)) return false;
            req.layers.append(std::move(result));
        }
    }
    if (req.layers.isEmpty()) req.layers.append({true, 1.0, {}});
    const auto objects = page["objects"].toArray();
    if (objects.size() > 512) return false;
    for (const auto& item : objects) req.objects.append({item.toObject(), {}});
    return true;
}

bool renderPdf(QPainter& p, const Request& req)
{
    if (req.pdfPage < 0 || req.pdf.id.isEmpty() || cancelled(req)) return false;
    bool bundled = false;
    auto provider = Document::openPdfForAdjacentRender(req.pdf, req.bundlePath, bundled);
    if (!provider || cancelled(req)) return false;
    const int index = bundled ? req.pdf.pageMap.value(req.pdfPage, -1) : req.pdfPage;
    if (index < 0 || index >= provider->pageCount()) return false;
    if (bundled) {
        for (auto it = req.pdf.pageMap.cbegin(); it != req.pdf.pageMap.cend(); ++it) {
            if (it.value() == index && it.key() != req.pdfPage) return false;
        }
    }
    const QSizeF points = provider->pageSize(index);
    if (points.isEmpty()) return false;
    const qreal dpi = 72.0 * qMin(req.pixels.width() / points.width(),
                                  req.pixels.height() / points.height());
    QImage image = provider->renderPageToImage(index, dpi);
    if (image.isNull() || cancelled(req)) return false;
    if (req.pdfDark) {
        const auto masks = req.invertImages ? QVector<QRect>() : provider->imageRegions(index, dpi);
        DarkModeUtils::invertImageLightness(image, masks);
    }
    p.drawImage(QRectF(QPointF(), req.pageSize), image, image.rect());
    return !cancelled(req);
}

bool renderObject(QPainter& p, const Request& req, const Object& obj)
{
    const auto& data = obj.data;
    const QString type = data["type"].toString();
    const QRectF target(data["x"].toDouble(), data["y"].toDouble(),
                        data["width"].toDouble(), data["height"].toDouble());
    const qreal angle = data["rotation"].toDouble();
    QTransform transform;
    transform.translate(target.center().x(), target.center().y());
    transform.rotate(angle);
    transform.translate(-target.center().x(), -target.center().y());
    if (type == QLatin1String("image")) {
        QImage image;
        {
            QByteArray encoded = obj.encodedImage;
            const auto embedded = data["embeddedImageData"].toString();
            if (encoded.isEmpty() && !embedded.isEmpty()) encoded = QByteArray::fromBase64(embedded.toLatin1());
            QBuffer buffer(&encoded);
            QImageReader reader;
            if (!encoded.isEmpty()) {
                buffer.open(QIODevice::ReadOnly);
                reader.setDevice(&buffer);
            } else {
                const QString path = data["imagePath"].toString();
                if (path.isEmpty()) return false;
                reader.setFileName(QDir::isAbsolutePath(path) || req.bundlePath.isEmpty() ? path
                                   : req.bundlePath + QStringLiteral("/assets/images/") + path);
            }
            const QSize size = reader.size();
            if (size.isEmpty()) return false;
            const QSize desired(qBound(1, qRound(target.width() * p.transform().m11()), 2560),
                                qBound(1, qRound(target.height() * p.transform().m22()), 2560));
            QSize scaled = size.scaled(desired, Qt::KeepAspectRatioByExpanding);
            scaled.scale(QSize(2560, 2560), Qt::KeepAspectRatio);
            if (scaled.width() < size.width() && scaled.height() < size.height()) reader.setScaledSize(scaled);
            if (qint64(size.width()) * size.height() > 24 * 1024 * 1024
                && (!reader.supportsOption(QImageIOHandler::ScaledSize) || !reader.scaledSize().isValid())) return false;
            image = reader.read();
        }
        if (image.isNull()) return false;
        p.save();
        p.setTransform(transform, true);
        p.drawImage(target, image, image.rect());
        p.restore();
    } else if (type == QLatin1String("textbox") || type == QLatin1String("ocr_text")) {
        if (data["text"].toString().size() > 20000) return false;
        TextBoxObject text;
        text.loadFromJson(data);
        text.render(p, 1.0);
    } else if (type == QLatin1String("link")) {
        LinkObject link;
        link.loadFromJson(data);
        if (link.region.rects.size() > 128) return false;
        link.renderPreview(p);
    } else return false;
    return true;
}

}

QImage render(Request req)
{
    if (req.pixels.isEmpty() || req.pageSize.isEmpty() || cancelled(req)
        || !readColdPage(req) || cancelled(req)) return {};
    QImage image(req.pixels, QImage::Format_RGB32);
    if (image.isNull()) return {};
    const bool pdf = req.background == Page::BackgroundType::PDF;
    image.fill(pdf ? (req.pdfDark ? DarkModeUtils::invertColorLightness(Qt::white) : QColor(Qt::white))
                   : req.paper);
    QPainter p(&image);
    const QRectF bounds(QPointF(), req.pageSize);
    p.scale(req.pixels.width() / bounds.width(), req.pixels.height() / bounds.height());
    p.setClipRect(bounds);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    if (pdf && !renderPdf(p, req)) return {};
    if (!pdf && req.background != Page::BackgroundType::None
        && req.background != Page::BackgroundType::Grid
        && req.background != Page::BackgroundType::Lines) return {};

    if (req.background == Page::BackgroundType::Grid || req.background == Page::BackgroundType::Lines) {
        p.setPen(QPen(req.grid, 0));
        const qreal gx = qMax<qreal>(req.gridSpacing, qMax(2.0, bounds.width() / 2048));
        const qreal gy = req.background == Page::BackgroundType::Grid ? gx
            : qMax<qreal>(req.lineSpacing, qMax(2.0, bounds.height() / 2048));
        if (req.background == Page::BackgroundType::Grid) {
            for (qreal x = gx; x < bounds.width(); x += gx)
                p.drawLine(QPointF(x, 0), QPointF(x, bounds.height()));
        }
        for (qreal y = gy; y < bounds.height(); y += gy)
            p.drawLine(QPointF(0, y), QPointF(bounds.width(), y));
    }
    p.setRenderHint(QPainter::Antialiasing);
    const auto affinity = [](const Object& obj) { return obj.data["layerAffinity"].toInt(-1); };
    std::stable_sort(req.objects.begin(), req.objects.end(), [&](const Object& a, const Object& b) {
        if (affinity(a) != affinity(b)) return affinity(a) < affinity(b);
        return a.data["zOrder"].toInt() < b.data["zOrder"].toInt();
    });
    // Never publish a partial composite: a missing asset or cancelled job
    // leaves the standard rendering path in charge, not a white placeholder.
    const auto drawObjects = [&](int layer) {
        for (const auto& obj : std::as_const(req.objects)) {
            if (cancelled(req)) return false;
            if (affinity(obj) == layer && obj.data["visible"].toBool(true)
                && !renderObject(p, req, obj)) return false;
        }
        return true;
    };
    if (!req.layers.isEmpty() && req.layers.first().visible && !drawObjects(-1)) return {};
    for (int i = 0; i < req.layers.size(); ++i) {
        const auto& layer = req.layers.at(i);
        if (!layer.visible) continue;
        p.save();
        p.setOpacity(qBound(0.0, layer.opacity, 1.0));
        for (const auto& stroke : layer.strokes) {
            if (cancelled(req)) {
                p.restore();
                return {};
            }
            VectorLayer::renderStroke(p, stroke);
        }
        p.restore();
        if (!drawObjects(i)) return {};
    }
    p.end();
    return cancelled(req) ? QImage() : image;
}

QImage renderCanvas(CanvasRequest req)
{
    const Request& defaults = req.defaults;
    if (req.pixels.isEmpty() || req.bounds.isEmpty() || cancelled(defaults)) return {};
    qint64 remainingBytes = 24 * 1024 * 1024;
    for (auto& tile : req.tiles) {
        if (cancelled(defaults) || !readColdPage(tile.content, &req.layers, &remainingBytes)) return {};
        std::stable_sort(tile.content.objects.begin(), tile.content.objects.end(),
                         [](const Object& a, const Object& b) {
            return a.data["zOrder"].toInt() < b.data["zOrder"].toInt();
        });
    }

    QImage image(req.pixels, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return {};
    image.fill(defaults.paper);
    QPainter p(&image);
    const qreal scale = req.pixels.width() / req.bounds.width();
    p.scale(scale, req.pixels.height() / req.bounds.height());
    p.translate(-req.bounds.x(), -req.bounds.y());
    p.setClipRect(req.bounds);

    const qreal tileSize = defaults.pageSize.width();
    const auto drawPaper = [&](const QRectF& rect, const Request& style) {
        // At this sampling rate dense ruling would alias into solid bars.
        const qreal grid = qMax(1, style.gridSpacing);
        const qreal line = qMax(1, style.lineSpacing);
        const qreal spacing = style.background == Page::BackgroundType::Grid ? grid : line;
        const auto type = spacing * scale >= 3 ? style.background : Page::BackgroundType::None;
        Page::renderBackgroundPattern(p, rect, style.paper, type, style.grid, grid, line, 1 / scale);
    };
    const int minX = qFloor(req.bounds.left() / tileSize);
    const int maxX = qFloor(req.bounds.right() / tileSize);
    const int minY = qFloor(req.bounds.top() / tileSize);
    const int maxY = qFloor(req.bounds.bottom() / tileSize);
    for (int y = minY; y <= maxY; ++y) {
        for (int x = minX; x <= maxX; ++x) {
            if (cancelled(defaults)) return {};
            const QPointF origin(x * tileSize, y * tileSize);
            const auto it = std::find_if(req.tiles.cbegin(), req.tiles.cend(),
                                         [&](const CanvasRequest::Tile& tile) { return tile.origin == origin; });
            drawPaper(QRectF(origin, defaults.pageSize), it == req.tiles.cend() ? defaults : it->content);
        }
    }

    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto drawObjects = [&](int affinity) {
        // Same layer attachment rule as the precise edgeless renderer.
        if (affinity + 1 < req.layers.size() && !req.layers[affinity + 1].visible) return true;
        for (const auto& tile : std::as_const(req.tiles)) {
            for (const auto& obj : tile.content.objects) {
                if (cancelled(defaults)) return false;
                const auto& data = obj.data;
                if (!data["visible"].toBool(true) || data["layerAffinity"].toInt(-1) != affinity) continue;
                const QPointF pos(data["x"].toDouble(), data["y"].toDouble());
                const QSizeF size(data["width"].toDouble(), data["height"].toDouble());
                const qreal radius = qMax(size.width(), size.height());
                if (!req.bounds.intersects(QRectF(tile.origin + pos, size).adjusted(-radius, -radius, radius, radius)))
                    continue;
                p.save();
                p.translate(tile.origin);
                const bool ok = renderObject(p, tile.content, obj);
                p.restore();
                if (!ok) return false;
            }
        }
        return true;
    };
    int layers = static_cast<int>(req.layers.size());
    for (const auto& tile : std::as_const(req.tiles)) layers = qMax(layers, static_cast<int>(tile.content.layers.size()));
    if (!drawObjects(-1)) return {};
    for (int i = 0; i < layers; ++i) {
        for (const auto& tile : std::as_const(req.tiles)) {
            if (cancelled(defaults)) return {};
            if (i >= tile.content.layers.size()) continue;
            const auto& layer = tile.content.layers[i];
            if (!layer.visible) continue;
            const QRectF localBounds = req.bounds.translated(-tile.origin).adjusted(-2, -2, 2, 2);
            p.save();
            p.translate(tile.origin);
            p.setOpacity(qBound(0.0, layer.opacity, 1.0));
            bool complete = true;
            for (const auto& stroke : layer.strokes) {
                if (cancelled(defaults)) { complete = false; break; }
                if (stroke.boundingBox.intersects(localBounds)) VectorLayer::renderStroke(p, stroke);
            }
            p.restore();
            if (!complete) return {};
        }
        if (!drawObjects(i)) return {};
    }
    p.end();
    return cancelled(defaults) ? QImage() : image;
}

}
