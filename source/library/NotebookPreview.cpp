// ============================================================================
// NotebookPreview - Implementation
// ============================================================================

#include "NotebookPreview.h"

#include "../core/BundleAssets.h"
#include "../core/DeviceStore.h"
#include "../core/Document.h"
#include "../core/NewId.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookHistory.h"
#include "../core/PageBackground.h"
#include "../objects/InsertedObject.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

QPixmap NotebookPreview::page(Document& document, int index, int width, qreal dpr)
{
    Document* doc = &document;
    // Get page size from metadata
    QSizeF pageSize = doc->pageSizeAt(index);
    if (pageSize.isEmpty()) {
        pageSize = QSizeF(612, 792);  // Default US Letter
    }
    
    // Calculate dimensions
    qreal aspectRatio = pageSize.height() / pageSize.width();
    int thumbnailHeight = static_cast<int>(width * aspectRatio);
    
    int physicalWidth = static_cast<int>(width * dpr);
    int physicalHeight = static_cast<int>(thumbnailHeight * dpr);
    
    // Create pixmap
    QPixmap thumbnail(physicalWidth, physicalHeight);
    thumbnail.setDevicePixelRatio(dpr);
    thumbnail.fill(Qt::white);
    
    QPainter painter(&thumbnail);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    
    // Calculate scale factor
    qreal scale = static_cast<qreal>(width) / pageSize.width();
    painter.scale(scale, scale);
    
    // Get the page (may trigger lazy load)
    Page* page = doc->page(index);
    if (!page) {
        qWarning() << "NotebookPreview: no page" << index;
        painter.end();
        return thumbnail;  // Return white placeholder
    }
    
    // Defensive check: verify page has layers (should always have at least 1)
    int layerCount = page->layerCount();
    if (layerCount <= 0) {
        qWarning() << "NotebookPreview: page has no layers";
    }
    
    // Render PDF background if available (resolve the page's own PDF source)
    QPixmap pdfBackground;
    if (page->backgroundType == Page::BackgroundType::PDF && page->pdfPageNumber >= 0
        && doc->providerForSource(page->pdfSourceId)) {
        qreal pdfDpi = (width * dpr) / (pageSize.width() / 72.0);
        pdfDpi = qMin(pdfDpi, 150.0);  // Cap at 150 DPI

        QImage pdfImage = doc->renderPdfPageToImage(page->pdfSourceId, page->pdfPageNumber, pdfDpi);
        if (!pdfImage.isNull()) {
            pdfBackground = QPixmap::fromImage(pdfImage);
        }
    }
    
    // Render background
    page->renderBackground(painter, pdfBackground.isNull() ? nullptr : &pdfBackground, 1.0);
    
    // Render vector layers (with bounds check)
    for (int layerIdx = 0; layerIdx < layerCount; ++layerIdx) {
        VectorLayer* layer = page->layer(layerIdx);
        if (layer && layer->visible) {
            layer->render(painter);
        }
    }
    
    // Render inserted objects
    page->renderObjects(painter, 1.0);
    
    painter.end();
    return thumbnail;
}

QPixmap NotebookPreview::canvas(Document& document, QPointF center, qreal viewExtent, int width, qreal dpr)
{
    Document* doc = &document;
    int physicalWidth = static_cast<int>(width * dpr);
    int physicalHeight = static_cast<int>(width * dpr);
    
    int tileSize = Document::EDGELESS_TILE_SIZE;
    
    QRectF viewRect(center.x() - viewExtent / 2.0, center.y() - viewExtent / 2.0,
                    viewExtent, viewExtent);
    
    // The existing tiles with something to see there: around it, for the thickness
    // of strokes, and those with objects that reach in. In the order of drawing.
    const auto tilesSeenIn = [doc](const QRectF& view) {
        constexpr qreal margin = TileReach::kMargin;
        QVector<Document::TileCoord> tiles =
            doc->tilesInRect(view.adjusted(-margin, -margin, margin, margin));
        tiles += doc->tilesReachingInto(view);
        std::sort(tiles.begin(), tiles.end(), Document::inDrawingOrder);
        tiles.removeIf([doc](const Document::TileCoord& coord) {
            return !doc->getTile(coord.first, coord.second);
        });
        return tiles;
    };
    QVector<Document::TileCoord> allTiles = tilesSeenIn(viewRect);
    
    // Fallback: if no tiles with content near the center, try the first tile
    if (allTiles.isEmpty()) {
        QVector<Document::TileCoord> allCoords = doc->allKnownTileCoords();
        if (!allCoords.isEmpty()) {
            // Use first tile and re-center viewport on it
            auto firstCoord = allCoords.first();
            center = QPointF(firstCoord.first * tileSize + tileSize / 2.0,
                             firstCoord.second * tileSize + tileSize / 2.0);
            viewRect = QRectF(center.x() - viewExtent / 2.0, center.y() - viewExtent / 2.0,
                              viewExtent, viewExtent);
            allTiles = tilesSeenIn(viewRect);
        }
    }
    
    // Create the thumbnail pixmap
    QPixmap thumbnail(physicalWidth, physicalHeight);
    thumbnail.setDevicePixelRatio(dpr);
    thumbnail.fill(doc->defaultBackgroundColor);
    
    QPainter painter(&thumbnail);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    
    // Calculate scale: map viewExtent doc units to width logical pixels
    qreal scale = static_cast<qreal>(width) / viewExtent;
    
    // Transform: translate so viewRect.topLeft maps to (0,0), then scale
    painter.scale(scale, scale);
    painter.translate(-viewRect.left(), -viewRect.top());
    
    // Pre-calculate visible tile range for background pass
    int minVisibleTx = static_cast<int>(std::floor(viewRect.left() / tileSize));
    int maxVisibleTx = static_cast<int>(std::floor(viewRect.right() / tileSize));
    int minVisibleTy = static_cast<int>(std::floor(viewRect.top() / tileSize));
    int maxVisibleTy = static_cast<int>(std::floor(viewRect.bottom() / tileSize));
    
    // ===== PASS 1: Render backgrounds for visible tiles =====
    // Render all tile positions in the view, even empty ones (they get default background)
    for (int tx = minVisibleTx; tx <= maxVisibleTx; ++tx) {
        for (int ty = minVisibleTy; ty <= maxVisibleTy; ++ty) {
            QRectF tileRect(tx * tileSize, ty * tileSize, tileSize, tileSize);
            Page* tile = doc->getTile(tx, ty);
            
            if (tile) {
                PageBackground::paintPaper(painter, tileRect, tile->backgroundColor,
                                           PageBackground::Style::of(*tile), 1.0);
            } else {
                PageBackground::paintPaper(painter, tileRect, doc->defaultBackgroundColor,
                                           PageBackground::Style::ofNewPages(*doc), 1.0);
            }
        }
    }
    
    // If no tiles with content exist, we're done (thumbnail shows just the background)
    if (allTiles.isEmpty()) {
        painter.end();
        return thumbnail;
    }
    
    // ===== PASS 2: Render objects with default affinity (-1) =====
    // These render below all stroke layers
    const auto& layers = doc->edgelessLayers();
    auto renderObjectsWithAffinity = [&](int affinity) {
        // Check if the tied layer is visible (affinity K ties to Layer K+1)
        int tiedLayerIndex = affinity + 1;
        if (tiedLayerIndex >= 0 && tiedLayerIndex < static_cast<int>(layers.size())) {
            if (!layers[tiedLayerIndex].visible) return;
        }
        
        for (const auto& coord : allTiles) {
            Page* tile = doc->getTile(coord.first, coord.second);
            if (!tile) continue;
            
            auto it = tile->objectsByAffinity.find(affinity);
            if (it == tile->objectsByAffinity.end() || it->second.empty()) continue;
            
            QPointF tileOrigin(coord.first * tileSize, coord.second * tileSize);
            
            // Sort by z-order
            std::vector<InsertedObject*> objs = it->second;
            std::sort(objs.begin(), objs.end(),
                      [](InsertedObject* a, InsertedObject* b) {
                          return a->zOrder < b->zOrder;
                      });
            
            for (InsertedObject* obj : objs) {
                if (!obj->visible) continue;
                painter.save();
                painter.translate(tileOrigin);
                obj->render(painter, 1.0);
                painter.restore();
            }
        }
    };
    
    renderObjectsWithAffinity(-1);
    
    // ===== PASS 3: Interleaved layer strokes and objects =====
    int maxLayerCount = 0;
    for (const auto& coord : allTiles) {
        Page* tile = doc->getTile(coord.first, coord.second);
        if (tile) {
            maxLayerCount = qMax(maxLayerCount, tile->layerCount());
        }
    }
    
    for (int layerIdx = 0; layerIdx < maxLayerCount; ++layerIdx) {
        // PASS 3a: Render this layer's strokes from all tiles
        for (const auto& coord : allTiles) {
            Page* tile = doc->getTile(coord.first, coord.second);
            if (!tile) continue;
            if (layerIdx >= tile->layerCount()) continue;
            
            VectorLayer* layer = tile->layer(layerIdx);
            if (!layer || !layer->visible) continue;
            
            QPointF tileOrigin(coord.first * tileSize, coord.second * tileSize);
            painter.save();
            painter.translate(tileOrigin);
            layer->render(painter);
            painter.restore();
        }
        
        // PASS 3b: Render objects with affinity = layerIdx
        renderObjectsWithAffinity(layerIdx);
    }
    
    painter.end();
    return thumbnail;
}

// ============================================================================
// Just a part of a notebook
// ============================================================================

namespace {

/// Whether a tile has something to draw in a square part of a canvas. With one more in
/// each direction, for what is less than a tile over the border.
bool reaches(const QJsonObject& tile, QPointF center, qreal extent)
{
    const auto tileAt = [](qreal position) { return static_cast<int>(std::floor(position / Document::EDGELESS_TILE_SIZE)); };
    const QString id = tile.value(QLatin1String("id")).toString();
    const int x = id.section(QLatin1Char(','), 0, 0).toInt();
    const int y = id.section(QLatin1Char(','), 1).toInt();
    const TileReach::Span reach = TileReach::Span::fromJson(tile.value(QLatin1String("reach")).toArray());
    return x + reach.right + 1 >= tileAt(center.x() - extent / 2) && x - reach.left - 1 <= tileAt(center.x() + extent / 2)
        && y + reach.bottom + 1 >= tileAt(center.y() - extent / 2) && y - reach.top - 1 <= tileAt(center.y() + extent / 2);
}

QJsonArray tilesReaching(const QJsonArray& tiles, QPointF center, qreal extent)
{
    QJsonArray found;
    for (const auto& tile : tiles) {
        if (reaches(tile.toObject(), center, extent)) {
            found.append(tile);
        }
    }
    return found;
}

/// A notebook in @p folder with only @p entries of the @p list of pages or tiles, with
/// the files that @p read has.
std::unique_ptr<Document> openPart(const QString& folder, QJsonObject main, const char* list, const QJsonArray& entries,
                                   const QString& bundle, const QJsonObject& pdfPaths,
                                   const std::function<std::optional<QByteArray>(const QString&)>& read)
{
    const auto bringIn = [&](const QString& file) -> std::optional<QByteArray> {
        // The names are from a file that may have been made to do harm
        if (QDir::cleanPath(file) != file || file.startsWith(QLatin1String("..")) || QDir::isAbsolutePath(file)) {
            return std::nullopt;
        }
        const std::optional<QByteArray> data = read(file);
        QFile out(folder + QLatin1Char('/') + file);
        if (data && QDir().mkpath(QFileInfo(out).path()) && out.open(QIODevice::WriteOnly)) {
            out.write(*data);
        }
        return data;
    };
    main[QLatin1String(list)] = entries;
    // Another one: nothing that is known about the notebook on this device is about it
    main[QStringLiteral("id")] = NewId::make();

    QSet<QString> pdfs;
    for (const auto& entry : entries) {
        const QString file = QLatin1String(list) + QLatin1Char('/')
            + entry.toObject().value(QLatin1String("id")).toString() + QStringLiteral(".json");
        if (const std::optional<QByteArray> data = bringIn(file)) {
            const QStringList assets = BundleAssets::of(QJsonDocument::fromJson(*data).object());
            for (const QString& asset : assets) {
                bringIn(asset);
            }
        }
        pdfs.insert(entry.toObject().value(QLatin1String("pdf")).toString());
    }
    // The PDFs stay where they are
    QJsonArray sources = main.value(QLatin1String("pdfs")).toArray();
    for (auto&& value : sources) {
        QJsonObject source = value.toObject();
        const QString id = source.value(QLatin1String("id")).toString();
        QString path = pdfPaths.value(id).toString();
        if (path.isEmpty() || !QFileInfo::exists(path)) {
            path = QDir(bundle).absoluteFilePath(source.value(QLatin1String("relative_path")).toString());
        }
        source[QStringLiteral("relative_path")] = QDir(folder).relativeFilePath(path);
        value = source;
        if (const QString file = source.value(QLatin1String("bundled_file")).toString();
            !file.isEmpty() && pdfs.contains(id)) {
            bringIn(file);
        }
    }
    main[QStringLiteral("pdfs")] = sources;
    QFile out(folder + QLatin1Char('/') + QLatin1String(NotebookFile::kName));
    if (!out.open(QIODevice::WriteOnly) || out.write(NotebookFile::toData(main)) < 0) {
        return nullptr;
    }
    out.close();
    return Document::loadBundle(folder);
}

} // namespace

QImage NotebookPreview::ofUnopened(const QString& bundlePath, int width, qreal dpr)
{
    const NotebookFile::Contents contents = NotebookFile::read(bundlePath);
    const QTemporaryDir folder;
    if (!contents.ok() || !folder.isValid()) {
        return {};
    }
    QJsonObject view = DeviceStore::view(contents.id(), bundlePath);
    if (view.isEmpty()) {
        view = contents.view;
    }
    const auto open = [&](const char* list, const QJsonArray& entries) {
        return openPart(folder.path(), contents.json, list, entries, bundlePath,
                        view.value(QLatin1String("pdf_paths")).toObject(),
                        [&bundlePath](const QString& file) -> std::optional<QByteArray> {
            QFile in(bundlePath + QLatin1Char('/') + file);
            return in.open(QIODevice::ReadOnly) ? std::optional(in.readAll()) : std::nullopt;
        });
    };
    if (!contents.isEdgeless()) {
        const QJsonArray pages = contents.json.value(QLatin1String("pages")).toArray();
        const std::unique_ptr<Document> doc = pages.isEmpty() ? nullptr : open("pages", {pages.first()});
        return doc && doc->pageCount() == 1 ? page(*doc, 0, width, dpr).toImage() : QImage();
    }
    const qreal extent = Document::EDGELESS_TILE_SIZE;
    const QJsonArray all = contents.json.value(QLatin1String("tiles")).toArray();
    const QJsonArray position = view.value(QLatin1String("position")).toArray();
    QPointF center(position.at(0).toDouble(), position.at(1).toDouble());
    QJsonArray tiles = tilesReaching(all, center, extent);
    if (tiles.isEmpty() && !all.isEmpty()) {
        const QString first = all.first().toObject().value(QLatin1String("id")).toString();
        center = QPointF(first.section(QLatin1Char(','), 0, 0).toInt() + 0.5,
                         first.section(QLatin1Char(','), 1).toInt() + 0.5) * extent;
        tiles = tilesReaching(all, center, extent);
    }
    const std::unique_ptr<Document> doc = open("tiles", tiles);
    return doc ? canvas(*doc, center, extent, width, dpr).toImage() : QImage();
}

// ============================================================================
// Earlier versions
// ============================================================================

namespace NotebookPreview {

Version::Version(const NotebookHistory& history, const QString& notebookId, const QString& bundlePath, qint64 point)
    : m_history(history)
    , m_bundle(bundlePath)
    , m_point(point)
    , m_main(history.mainFileAt(point))
    , m_view(DeviceStore::view(notebookId, bundlePath))
{
    const QJsonArray pages = m_main.value(QLatin1String("pages")).toArray();
    for (const auto& page : pages) {
        m_pages.append(page.toObject().value(QLatin1String("id")).toString());
    }
}

std::unique_ptr<Document> Version::open(const QString& folder, const char* list, const QJsonArray& entries) const
{
    return openPart(folder, m_main, list, entries, m_bundle, m_view.value(QLatin1String("pdf_paths")).toObject(),
                    [this](const QString& file) { return m_history.at(m_point, file); });
}

QPixmap Version::page(const QString& id, int width, qreal dpr) const
{
    const QTemporaryDir folder;
    const QJsonArray pages = m_main.value(QLatin1String("pages")).toArray();
    const qsizetype index = m_pages.indexOf(id);
    if (index < 0) {
        return {};
    }
    const std::unique_ptr<Document> doc = open(folder.path(), "pages", {pages.at(index)});
    return doc && doc->pageCount() == 1 ? NotebookPreview::page(*doc, 0, width, dpr) : QPixmap();
}

QPixmap Version::canvas(QPointF center, qreal extent, int width, qreal dpr) const
{
    const QTemporaryDir folder;
    const QJsonArray tiles = tilesReaching(m_main.value(QLatin1String("tiles")).toArray(), center, extent);
    const std::unique_ptr<Document> doc = open(folder.path(), "tiles", tiles);
    return doc ? NotebookPreview::canvas(*doc, center, extent, width, dpr) : QPixmap();
}

} // namespace NotebookPreview
