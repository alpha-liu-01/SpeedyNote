// ============================================================================
// PageSnapshot - Implementation
// ============================================================================

#include "PageSnapshot.h"

#include <QJsonArray>
#include <QJsonDocument>

PageSnapshot::PageSnapshot(const Page& page)
    : m_objectIds(page.objectIds())
    , m_state(page.fileState())
    , m_ocrBlocks(page.ocrTextBlocks)
    , m_ocrSuppressed(page.suppressedStrokeIds)
    , m_ocrDismissed(page.dismissedOcrBlockKeys)
{
    for (const auto& object : page.objects) {
        if (!object->cameAs.isEmpty()) {
            m_cameAs.insert(object->id, object->cameAs);
        }
    }
}

void PageSnapshot::add(const VectorLayer& layer, const QJsonObject& properties, bool listed)
{
    m_layers.push_back({layer.id, properties, layer.strokes(), listed});
}

PageSnapshot PageSnapshot::ofPage(const Page& page, bool forOldFormat)
{
    PageSnapshot snapshot(page);
    snapshot.m_json = page.propertiesToJson();
    snapshot.m_json[QStringLiteral("objects")] = page.objectsToJson(forOldFormat);
    for (const auto& layer : page.vectorLayers) {
        snapshot.add(*layer, layer->propertiesToJson(), true);
    }
    return snapshot;
}

PageSnapshot PageSnapshot::ofTile(const Page& tile, std::pair<int, int> coord, bool forOldFormat)
{
    PageSnapshot snapshot(tile);
    snapshot.m_isTile = true;
    snapshot.m_json = tile.unknown;
    if (!tile.objects.empty()) {
        snapshot.m_json[QStringLiteral("objects")] = tile.objectsToJson(forOldFormat);
    }
    // Only for debugging: the name of the file counts
    snapshot.m_json[QStringLiteral("coord_x")] = coord.first;
    snapshot.m_json[QStringLiteral("coord_y")] = coord.second;
    const auto add = [&](const VectorLayer& layer, bool listed) {
        // Without content it is only noted that it was there
        QJsonObject properties;
        if (!layer.isEmpty() || !layer.unknown.isEmpty()) {
            properties = layer.unknown;
            properties[QStringLiteral("id")] = layer.id;
        }
        snapshot.add(layer, properties, listed);
    };
    for (const auto& layer : tile.vectorLayers) {
        add(*layer, true);
    }
    for (const auto& layer : tile.unlistedLayers) {
        add(*layer, false);
    }
    return snapshot;
}

PageSnapshot PageSnapshot::ofEmptyTile(const Page::FileState& state, std::pair<int, int> coord)
{
    PageSnapshot snapshot;
    snapshot.m_isTile = true;
    snapshot.m_state = state;
    snapshot.m_json[QStringLiteral("empty")] = true;
    snapshot.m_json[QStringLiteral("coord_x")] = coord.first;
    snapshot.m_json[QStringLiteral("coord_y")] = coord.second;
    return snapshot;
}

QByteArray PageSnapshot::toData()
{
    Page::FileContent content;
    QJsonArray layers, properties;
    for (const Layer& layer : m_layers) {
        if (layer.listed) {
            content.ids.append(layer.id);
            content.colors.append(0);
            for (const VectorStroke& stroke : layer.strokes) {
                content.addStroke(stroke);
            }
            properties.append(layer.properties);
        }
        if (!layer.properties.isEmpty()) {
            QJsonObject json = layer.properties;
            json[QStringLiteral("strokes")] = VectorLayer::strokesToJson(layer.strokes);
            layers.append(json);
        }
    }
    content.ids += m_objectIds;
    if (!m_isTile) {  // the main file has the properties of its layers
        content.fields = m_json;
        content.fields[QStringLiteral("layers")] = properties;
    } else if (!m_objectIds.isEmpty()) {
        content.fields[QStringLiteral("objects")] = m_json.value(QStringLiteral("objects"));
    }
    content.cameAs = m_cameAs;
    m_state.next(content);

    QJsonObject json = m_json;
    json[QStringLiteral("layers")] = layers;
    m_state.revision.write(json);
    if (!m_state.deleted.isEmpty()) {
        json[QStringLiteral("deleted")] = m_state.deleted;
    }
    if (!m_state.changed.isEmpty()) {
        json[QStringLiteral("changed")] = m_state.changed;
    }
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}

bool PageSnapshot::hasOcr() const
{
    return !m_ocrBlocks.isEmpty() || !m_ocrSuppressed.isEmpty() || !m_ocrDismissed.isEmpty();
}

QByteArray PageSnapshot::ocrToData() const
{
    const auto toArray = [](const QSet<QString>& texts) {
        QJsonArray array;
        for (const QString& text : texts) {
            array.append(text);
        }
        return array;
    };
    QJsonObject json;
    json[QStringLiteral("version")] = 1;
    if (!m_ocrBlocks.isEmpty()) {
        json[QStringLiteral("engineId")] = m_ocrBlocks.first().engineId;
    }
    QJsonArray blocks;
    for (const OcrTextBlock& block : m_ocrBlocks) {
        blocks.append(block.toJson());
    }
    json[QStringLiteral("blocks")] = blocks;
    if (!m_ocrSuppressed.isEmpty()) {
        json[QStringLiteral("suppressedStrokeIds")] = toArray(m_ocrSuppressed);
    }
    if (!m_ocrDismissed.isEmpty()) {
        json[QStringLiteral("dismissedBlockKeys")] = toArray(m_ocrDismissed);
    }
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}
