// ============================================================================
// Page - Implementation
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.1.2)
// ============================================================================

#include "Page.h"

#include "BundleAssets.h"
#include "ChangeList.h"
#include "NewId.h"
#include "PageBackground.h"
#include "UnknownFields.h"
#include "../ocr/OldRecognizedText.h"
#include "../strokes/Says.h"
#include "../objects/TextBoxObject.h"
#include "../objects/UnknownObject.h"
#include <QUuid>       // Phase C.0.1: UUID generation for LinkObject position links
#include <algorithm>
#include <climits>  // For INT_MIN (Phase O3.5.5: affinity filtering)

// ===== Constructors =====

Page::Page()
    : uuid(NewId::make())  // Phase C.0.1
    , size(816, 1056)  // Default: US Letter at 96 DPI (consistent with Document::defaultPageSize)
{
    // Create one default layer
    vectorLayers.push_back(std::make_unique<VectorLayer>("Layer 1"));
}

Page::Page(const QSizeF& pageSize)
    : uuid(NewId::make())  // Phase C.0.1
    , size(pageSize)
{
    // Create one default layer
    vectorLayers.push_back(std::make_unique<VectorLayer>("Layer 1"));
}

// ===== Layer Management =====

VectorLayer* Page::activeLayer()
{
    if (activeLayerIndex >= 0 && activeLayerIndex < static_cast<int>(vectorLayers.size())) {
        return vectorLayers[activeLayerIndex].get();
    }
    return nullptr;
}

const VectorLayer* Page::activeLayer() const
{
    if (activeLayerIndex >= 0 && activeLayerIndex < static_cast<int>(vectorLayers.size())) {
        return vectorLayers[activeLayerIndex].get();
    }
    return nullptr;
}

VectorLayer* Page::addLayer(const QString& name)
{
    auto layer = std::make_unique<VectorLayer>(name);
    VectorLayer* ptr = layer.get();
    vectorLayers.push_back(std::move(layer));
    activeLayerIndex = static_cast<int>(vectorLayers.size()) - 1;
    // What is above all layers stays there
    const int above = activeLayerIndex - 1;
    for (auto& object : objects) {
        if (object->layerAffinity >= above) {
            ++object->layerAffinity;
        }
    }
    rebuildAffinityMap();
    modified = true;
    return ptr;
}

bool Page::removeLayer(int index)
{
    // Don't remove the last layer
    if (vectorLayers.size() <= 1) {
        return false;
    }
    
    if (index < 0 || index >= static_cast<int>(vectorLayers.size())) {
        return false;
    }
    
    // Phase O3.5.7: Adjust object affinities before removing the layer
    handleLayerDeleted(index);
    
    vectorLayers.erase(vectorLayers.begin() + index);
    
    // The active one stays, or the one that took its place
    if (index < activeLayerIndex) {
        --activeLayerIndex;
    }
    if (activeLayerIndex >= static_cast<int>(vectorLayers.size())) {
        activeLayerIndex = static_cast<int>(vectorLayers.size()) - 1;
    }
    
    modified = true;
    return true;
}

// -----------------------------------------------------------------------------
// Phase O3.5.7: Handle object affinities when a layer is deleted
// Option C: Move objects to layer below, shift higher affinities down
// -----------------------------------------------------------------------------
void Page::handleLayerDeleted(int deletedLayerIndex)
{
    if (objects.empty()) {
        return;  // No objects to adjust
    }
    
    // Objects with affinity = deletedLayerIndex - 1 are tied to the deleted layer
    // Option C: Move them down by 1 (to the layer below)
    // Objects with higher affinity also shift down by 1
    
    int deletedAffinity = deletedLayerIndex - 1;
    
    for (auto& obj : objects) {
        if (obj->layerAffinity >= deletedAffinity) {
            // This object was tied to the deleted layer or a layer above it
            // Shift down by 1 (but not below -1, the background)
            obj->layerAffinity = std::max(-1, obj->layerAffinity - 1);
        }
        // Objects with lower affinity are unaffected
    }
    
    // Rebuild the affinity map since affinities changed
    rebuildAffinityMap();
}

bool Page::moveLayer(int from, int to)
{
    int layerCount = static_cast<int>(vectorLayers.size());
    if (from < 0 || from >= layerCount ||
        to < 0 || to >= layerCount ||
        from == to) {
        return false;
    }
    
    // Move the layer
    auto layer = std::move(vectorLayers[from]);
    vectorLayers.erase(vectorLayers.begin() + from);
    vectorLayers.insert(vectorLayers.begin() + to, std::move(layer));
    
    // Adjust active layer index
    if (activeLayerIndex == from) {
        activeLayerIndex = to;
    } else if (from < activeLayerIndex && to >= activeLayerIndex) {
        activeLayerIndex--;
    } else if (from > activeLayerIndex && to <= activeLayerIndex) {
        activeLayerIndex++;
    }
    
    modified = true;
    
    // Phase O3.5.6: Adjust object affinities after layer move
    adjustObjectAffinitiesAfterLayerMove(from, to);
    
    return true;
}

// -----------------------------------------------------------------------------
// Phase O3.5.6: Adjust object affinities after a layer move
// -----------------------------------------------------------------------------
void Page::adjustObjectAffinitiesAfterLayerMove(int from, int to)
{
    if (objects.empty()) {
        return;  // No objects to adjust
    }
    
    // When a layer moves from index `from` to index `to`:
    // - The layer that was at `from` is now at `to`
    // - Layers between them shift by 1 in the opposite direction
    //
    // For affinity (which is layerIndex - 1):
    // - Objects with affinity (from - 1) should get affinity (to - 1)
    // - Other objects need adjustment based on the shift direction
    
    // Calculate the new affinity for each original affinity value
    // using the layer index remapping logic
    for (auto& obj : objects) {
        int oldAffinity = obj->layerAffinity;
        int oldLayerIndex = oldAffinity + 1;  // The layer this object was tied to
        int newLayerIndex = oldLayerIndex;
        
        // Determine new layer index based on how layers shifted
        if (oldLayerIndex == from) {
            // This object was tied to the moved layer
            newLayerIndex = to;
        } else if (from < to) {
            // Layer moved up: layers from (from+1) to (to) shift down by 1
            if (oldLayerIndex > from && oldLayerIndex <= to) {
                newLayerIndex = oldLayerIndex - 1;
            }
        } else if (from > to) {
            // Layer moved down: layers from (to) to (from-1) shift up by 1
            if (oldLayerIndex >= to && oldLayerIndex < from) {
                newLayerIndex = oldLayerIndex + 1;
            }
        }
        
        int newAffinity = newLayerIndex - 1;
        if (newAffinity != oldAffinity) {
            obj->layerAffinity = newAffinity;
        }
    }
    
    // Rebuild the affinity map since affinities changed
    rebuildAffinityMap();
}

void Page::moveObjectsToLayer(int from, int to)
{
    for (auto& object : objects) {
        if (object->layerAffinity == from - 1) {
            object->layerAffinity = to - 1;
        }
    }
    rebuildAffinityMap();
}

bool Page::mergeLayers(int targetIndex, const QVector<int>& sourceIndices)
{
    int count = static_cast<int>(vectorLayers.size());
    
    // Validate target index
    if (targetIndex < 0 || targetIndex >= count) {
        return false;
    }
    
    // Validate all source indices
    for (int idx : sourceIndices) {
        if (idx < 0 || idx >= count || idx == targetIndex) {
            return false;
        }
    }
    
    // Ensure we don't remove all layers
    if (sourceIndices.size() >= count) {
        return false;
    }
    
    VectorLayer* target = vectorLayers[targetIndex].get();
    
    // Collect strokes from source layers into target
    for (int srcIdx : sourceIndices) {
        VectorLayer* source = vectorLayers[srcIdx].get();
        if (source) {
            for (VectorStroke& stroke : source->strokes()) {
                target->addStroke(std::move(stroke));
            }
            source->clear();
        }
        moveObjectsToLayer(srcIdx, targetIndex);
    }
    if (sourceIndices.contains(activeLayerIndex)) {
        activeLayerIndex = targetIndex;
    }
    
    // Remove source layers in reverse order to preserve indices
    QVector<int> sortedSources = sourceIndices;
    std::sort(sortedSources.begin(), sortedSources.end(), std::greater<int>());
    
    for (int srcIdx : sortedSources) {
        // Phase O3.5.7: Adjust object affinities before removing the layer
        handleLayerDeleted(srcIdx);
        
        vectorLayers.erase(vectorLayers.begin() + srcIdx);
        if (srcIdx < activeLayerIndex) {
            --activeLayerIndex;
        }
    }
    
    // Adjust active layer index if needed
    if (activeLayerIndex >= static_cast<int>(vectorLayers.size())) {
        activeLayerIndex = static_cast<int>(vectorLayers.size()) - 1;
    }
    
    modified = true;
    return true;
}

int Page::duplicateLayer(int index)
{
    int count = static_cast<int>(vectorLayers.size());
    
    // Validate index
    if (index < 0 || index >= count) {
        return -1;
    }
    
    VectorLayer* source = vectorLayers[index].get();
    if (!source) {
        return -1;
    }
    
    // Create new layer
    auto newLayer = std::make_unique<VectorLayer>();
    newLayer->name = source->name + " Copy";
    newLayer->visible = source->visible;
    newLayer->opacity = source->opacity;
    newLayer->locked = false;  // Unlock the copy for immediate editing
    newLayer->unknown = source->unknown;
    
    // Deep copy strokes with new UUIDs
    Says::NewWords words;
    for (const VectorStroke& stroke : source->strokes()) {
        VectorStroke copy = stroke;  // Copy all properties
        copy.id = NewId::make();  // New UUID
        words.rename(copy);
        newLayer->addStroke(std::move(copy));
    }
    
    // Insert above original (at index + 1)
    int newIndex = index + 1;
    vectorLayers.insert(vectorLayers.begin() + newIndex, std::move(newLayer));
    for (auto& object : objects) {
        if (object->layerAffinity >= newIndex - 1) {
            ++object->layerAffinity;  // stays with its layer, or above all of them
        }
    }
    rebuildAffinityMap();
    
    // Adjust active layer index if it's at or above the insertion point
    if (activeLayerIndex >= newIndex) {
        activeLayerIndex++;
    }
    
    modified = true;
    return newIndex;
}

VectorLayer* Page::layer(int index)
{
    if (index >= 0 && index < static_cast<int>(vectorLayers.size())) {
        return vectorLayers[index].get();
    }
    return nullptr;
}

const VectorLayer* Page::layer(int index) const
{
    if (index >= 0 && index < static_cast<int>(vectorLayers.size())) {
        return vectorLayers[index].get();
    }
    return nullptr;
}

void Page::releaseLayerCaches()
{
    for (auto& layer : vectorLayers) {
        if (layer) {
            layer->releaseStrokeCache();
            // Free the viewport-clipped focus cache too. A page outside the
            // visible-pages keep range will not be repainted at high zoom in
            // the foreseeable future, so the focus cache (max ~viewport*4
            // bytes per layer) is dead weight.
            layer->releaseFocusCache();
        }
    }
}

bool Page::hasLayerCachesAllocated() const
{
    for (const auto& layer : vectorLayers) {
        if (layer &&
            (layer->hasStrokeCacheAllocated() ||
             layer->hasFocusCacheAllocated())) {
            return true;
        }
    }
    return false;
}

// ===== Object Management =====

void Page::addObject(std::unique_ptr<InsertedObject> obj)
{
    if (obj) {
        // Add to affinity map before moving
        int affinity = obj->getLayerAffinity();
        InsertedObject* ptr = obj.get();
        
        objects.push_back(std::move(obj));
        objectsByAffinity[affinity].push_back(ptr);
        
        modified = true;
    }
}

bool Page::removeObject(const QString& id)
{
    for (size_t i = 0; i < objects.size(); ++i) {
        if (objects[i]->id == id) {
            // Remove from affinity map first
            InsertedObject* obj = objects[i].get();
            int affinity = obj->getLayerAffinity();
            
            auto it = objectsByAffinity.find(affinity);
            if (it != objectsByAffinity.end()) {
                auto& group = it->second;
                group.erase(
                    std::remove(group.begin(), group.end(), obj),
                    group.end()
                );
                // Clean up empty groups
                if (group.empty()) {
                    objectsByAffinity.erase(it);
                }
            }
            
            // Remove from objects vector
            objects.erase(objects.begin() + i);
            modified = true;
            return true;
        }
    }
    return false;
}

std::unique_ptr<InsertedObject> Page::extractObject(const QString& id)
{
    for (size_t i = 0; i < objects.size(); ++i) {
        if (objects[i]->id == id) {
            // Remove from affinity map first
            InsertedObject* obj = objects[i].get();
            int affinity = obj->getLayerAffinity();
            
            auto it = objectsByAffinity.find(affinity);
            if (it != objectsByAffinity.end()) {
                auto& group = it->second;
                group.erase(
                    std::remove(group.begin(), group.end(), obj),
                    group.end()
                );
                if (group.empty()) {
                    objectsByAffinity.erase(it);
                }
            }
            
            // Extract from objects vector (move ownership out)
            std::unique_ptr<InsertedObject> extracted = std::move(objects[i]);
            objects.erase(objects.begin() + i);
            modified = true;
            if (const QJsonObject saved = m_fileContent.object(id); !saved.isEmpty()) {
                extracted->cameAs = saved;
            }
            return extracted;
        }
    }
    return nullptr;
}

InsertedObject* Page::objectAtPoint(const QPointF& pt, int affinityFilter)
{
    // Topmost hit wins. Tracked in a single pass rather than by sorting a
    // temporary copy: this runs on every pointer move while the object tool is
    // active, so the per-call allocation and sort were pure overhead.
    InsertedObject* topmost = nullptr;
    
    for (auto& owned : objects) {
        InsertedObject* obj = owned.get();
        if (!obj || !obj->visible) {
            continue;
        }
        
        // Phase O3.5.5: Affinity filtering (Option A - Strict)
        // If an affinity filter is provided (not INT_MIN), only consider objects
        // with matching affinity. This ensures users can only select objects
        // "tied to" the current layer.
        if (affinityFilter != INT_MIN && obj->layerAffinity != affinityFilter) {
            continue;  // Skip objects with non-matching affinity
        }
        
        if (!obj->containsPoint(pt)) {
            continue;
        }
        
        if (!topmost || obj->zOrder > topmost->zOrder) {
            topmost = obj;
        }
    }
    
    return topmost;
}

InsertedObject* Page::objectById(const QString& id)
{
    for (auto& obj : objects) {
        if (obj->id == id) {
            return obj.get();
        }
    }
    return nullptr;
}

void Page::sortObjectsByZOrder()
{
    std::sort(objects.begin(), objects.end(),
              [](const std::unique_ptr<InsertedObject>& a,
                 const std::unique_ptr<InsertedObject>& b) {
                  return a->zOrder < b->zOrder;
              });
}

void Page::rebuildAffinityMap()
{
    // Clear existing map
    objectsByAffinity.clear();
    
    // Group objects by their layerAffinity value
    for (auto& obj : objects) {
        if (obj) {
            int affinity = obj->getLayerAffinity();
            objectsByAffinity[affinity].push_back(obj.get());
        }
    }
}

bool Page::updateObjectAffinity(const QString& id, int newAffinity)
{
    // Find the object
    InsertedObject* obj = objectById(id);
    if (!obj) {
        return false;
    }
    
    int oldAffinity = obj->getLayerAffinity();
    
    // If affinity unchanged, nothing to do
    if (oldAffinity == newAffinity) {
        return true;
    }
    
    // Remove from old affinity group
    auto oldIt = objectsByAffinity.find(oldAffinity);
    if (oldIt != objectsByAffinity.end()) {
        auto& oldGroup = oldIt->second;
        oldGroup.erase(
            std::remove(oldGroup.begin(), oldGroup.end(), obj),
            oldGroup.end()
        );
        // Clean up empty groups
        if (oldGroup.empty()) {
            objectsByAffinity.erase(oldIt);
        }
    }
    
    // Update the object's affinity
    obj->setLayerAffinity(newAffinity);
    
    // Add to new affinity group
    objectsByAffinity[newAffinity].push_back(obj);
    
    modified = true;
    return true;
}

// ===== Rendering =====

/**
 * @deprecated This method renders objects AFTER all layers, bypassing the affinity system.
 * The viewport renderer (QPainterCanvasRenderer::drawPage) calls renderObjectsWithAffinity() for proper
 * interleaved rendering based on layer affinity.
 * 
 * This method is kept for backward compatibility but should not be used for main rendering.
 */
void Page::render(QPainter& painter, const QPixmap* pdfBackground, qreal zoom) const
{
    // 1. Render background
    renderBackground(painter, pdfBackground, zoom);
    
    // 2. Render layers (bottom to top)
    painter.setRenderHint(QPainter::Antialiasing, true);
    for (const auto& layer : vectorLayers) {
        if (layer->visible) {
            // TODO: Handle layer opacity by rendering to intermediate pixmap
            layer->render(painter);
        }
    }
    
    // 3. Render objects (sorted by z-order)
    std::vector<InsertedObject*> sortedObjects;
    sortedObjects.reserve(objects.size());
    for (const auto& obj : objects) {
        sortedObjects.push_back(obj.get());
    }
    std::sort(sortedObjects.begin(), sortedObjects.end(),
              [](InsertedObject* a, InsertedObject* b) {
                  return a->zOrder < b->zOrder;
              });
    
    for (InsertedObject* obj : sortedObjects) {
        if (obj->visible) {
            obj->render(painter, zoom);
        }
    }
}

void Page::renderBackground(QPainter& painter, const QPixmap* pdfBackground, qreal zoom) const
{
    const QRectF pageRect(0, 0, size.width() * zoom, size.height() * zoom);
    if (backgroundType == BackgroundType::PDF) {
        painter.fillRect(pageRect, backgroundColor);
        if (pdfBackground && !pdfBackground->isNull()) {
            painter.drawPixmap(pageRect.toRect(), *pdfBackground);
        }
        return;
    }
    painter.save();
    painter.scale(zoom, zoom);
    PageBackground::paintPaper(painter, QRectF(QPointF(0, 0), size), backgroundColor,
                               PageBackground::Style::of(*this), 1.0 / zoom);
    painter.restore();
}

void Page::renderObjects(QPainter& painter, qreal zoom) const
{
    if (objects.empty()) {
        return;
    }
    
    // Sort objects by z-order
    std::vector<InsertedObject*> sortedObjects;
    sortedObjects.reserve(objects.size());
    for (const auto& obj : objects) {
        sortedObjects.push_back(obj.get());
    }
    std::sort(sortedObjects.begin(), sortedObjects.end(),
              [](InsertedObject* a, InsertedObject* b) {
                  return a->zOrder < b->zOrder;
              });
    
    // Render each visible object
    for (InsertedObject* obj : sortedObjects) {
        if (obj->visible) {
            obj->render(painter, zoom);
        }
    }
}

void Page::renderObjectsWithAffinity(QPainter& painter, qreal zoom, int affinity, 
                                      bool layerVisible,
                                      const QSet<QString>* excludeIds,
                                      const QString& suppressTextObjectId,
                                      bool turned) const
{
    // Phase O3.5.8: If the tied layer is hidden, skip rendering objects
    // Objects with affinity = K are tied to Layer K+1. When that layer is hidden,
    // the caller passes layerVisible=false.
    if (!layerVisible) {
        return;  // Layer is hidden, don't render its tied objects
    }
    
    // Find objects with the specified affinity
    auto it = objectsByAffinity.find(affinity);
    if (it == objectsByAffinity.end()) {
        return;  // No objects with this affinity
    }
    
    // Get the objects for this affinity group
    // Note: We need to copy and sort because the map stores non-const pointers
    // but we're in a const method. We sort by zOrder within this affinity group.
    std::vector<InsertedObject*> objs = it->second;
    
    std::sort(objs.begin(), objs.end(),
              [](InsertedObject* a, InsertedObject* b) {
                  return a->zOrder < b->zOrder;
              });
    
    // Render each visible object in this affinity group
    for (InsertedObject* obj : objs) {
        // Phase O4.1: Skip excluded objects (used during background snapshot capture)
        if (excludeIds && excludeIds->contains(obj->id)) {
            continue;
        }
        
        if (obj->visible) {
            if (!suppressTextObjectId.isEmpty()
                && obj->id == suppressTextObjectId
                && obj->type() == QLatin1String("textbox")) {
                static_cast<const TextBoxObject&>(obj->shown(turned))
                    .renderWithTextSuppressed(painter, zoom);
            } else {
                obj->shown(turned).render(painter, zoom);
            }
        }
    }
}

// ===== Serialization =====

namespace {

constexpr const char* kPageFields[] = {
    "uuid", "pageIndex", "width", "height", "backgroundType", "pdfPageNumber", "pdfSourceId",
    "backgroundColor", "gridColor", "gridSpacing", "lineSpacing", "inkForDark", "isBookmarked", "bookmarkLabel",
    "activeLayerIndex", "layers", "objects",
    "deleted", "changed", Revision::kNumber, Revision::kBy, Revision::kAt, Revision::kKnown,
    "coord_x", "coord_y", "empty"  // of tiles, see PageSnapshot
};

} // namespace

QJsonObject Page::toJson() const
{
    QJsonObject obj = propertiesToJson();
    
    // Layers
    QJsonArray layersArray;
    for (const auto& layer : vectorLayers) {
        layersArray.append(layer->toJson());
    }
    obj["layers"] = layersArray;
    
    obj["objects"] = objectsToJson();
    
    revision.write(obj);
    if (!deleted.isEmpty()) {
        obj["deleted"] = deleted;
    }
    if (!changed.isEmpty()) {
        obj["changed"] = changed;
    }
    
    return obj;
}

bool Page::hasInk() const
{
    return !objects.empty() || std::any_of(vectorLayers.cbegin(), vectorLayers.cend(), [](const auto& layer) { return !layer->isEmpty(); });
}

/// Whoever wrote on a darkened PDF before took light ink. Most of it says which it was.
bool Page::chosenForDark() const
{
    int light = 0, all = 0;
    const auto count = [&](const QColor& color) {
        light += color.lightness() >= 160;
        ++all;
    };
    for (const auto& layer : vectorLayers) {
        for (const VectorStroke& stroke : layer->strokes()) {
            if (stroke.color.alpha() == 255) {  // markers look the same on both
                count(stroke.color);
            }
        }
    }
    for (const auto& object : objects) {
        if (object->type() == QLatin1String("textbox")) {
            count(static_cast<const TextBoxObject&>(*object).fontColor);
        }
    }
    return 2 * light > all;
}

QJsonObject Page::propertiesToJson() const
{
    QJsonObject obj = unknown;
    
    // Identity
    obj["uuid"] = uuid;  // Phase C.0.1: For LinkObject position links
    obj["pageIndex"] = pageIndex;
    obj["width"] = size.width();
    obj["height"] = size.height();
    
    // Background
    obj["backgroundType"] = static_cast<int>(backgroundType);
    obj["pdfPageNumber"] = pdfPageNumber;
    // Only written for non-primary sources so existing single-PDF pages stay byte-identical.
    if (!pdfSourceId.isEmpty()) {
        obj["pdfSourceId"] = pdfSourceId;
    }
    obj["backgroundColor"] = backgroundColor.name(QColor::HexArgb);
    obj["gridColor"] = gridColor.name(QColor::HexRgb);  // Use 6-char hex (#RRGGBB) for clarity
    obj["gridSpacing"] = gridSpacing;
    obj["lineSpacing"] = lineSpacing;
    if (backgroundType == BackgroundType::PDF && (inkForDark || hasInk())) {
        obj["inkForDark"] = inkForDark;  // from now on it is known, see chosenForDark()
    }
    // Note: customBackground pixmap is not serialized - path should be stored separately
    
    // Bookmarks (Task 1.2.6)
    obj["isBookmarked"] = isBookmarked;
    if (!bookmarkLabel.isEmpty()) {
        obj["bookmarkLabel"] = bookmarkLabel;
    }
    
    // Active layer
    obj["activeLayerIndex"] = activeLayerIndex;
    
    return obj;
}

QJsonArray Page::objectsToJson(bool withNumbers) const
{
    QJsonArray array;
    for (const auto& object : objects) {
        QJsonObject json = object->toJson();
        json[QStringLiteral("layer")] = layerOf(*object);
        if (!withNumbers) {
            json.remove(QStringLiteral("layerAffinity"));
        }
        array.append(json);
    }
    return array;
}

QString Page::layerOf(const InsertedObject& object) const
{
    if (!object.missingLayer.isEmpty()) {
        return object.missingLayer;
    }
    const VectorLayer* tied = layer(object.layerAffinity + 1);
    return tied ? tied->id : QString();
}

bool Page::tieToLayer(InsertedObject& object, const QString& layerId) const
{
    object.setLayerAffinity(layerCount() - 1);
    if (layerId.isEmpty()) {
        return true;
    }
    for (int i = 0; i < layerCount(); ++i) {
        if (vectorLayers[i]->id == layerId) {
            object.setLayerAffinity(i - 1);
            return true;
        }
    }
    object.missingLayer = layerId;
    return false;
}

QStringList Page::objectIds() const
{
    QStringList ids;
    for (const auto& object : objects) {
        ids.append(object->id);
    }
    return ids;
}

void Page::noteFileContent(bool isTile)
{
    m_fileContent = {};
    QJsonArray layers;
    for (const auto& layer : vectorLayers) {
        m_fileContent.ids.append(layer->id);
        m_fileContent.colors.append(0);
        for (const VectorStroke& stroke : layer->strokes()) {
            m_fileContent.addStroke(stroke);
        }
        if (!isTile) {
            layers.append(layer->propertiesToJson());
        }
    }
    if (!isTile) {  // the main file has the properties of its layers
        m_fileContent.fields = propertiesToJson();
        m_fileContent.fields[QStringLiteral("layers")] = layers;
    }
    if (!objects.empty()) {
        m_fileContent.ids += objectIds();
        m_fileContent.fields[QStringLiteral("objects")] = objectsToJson();
    }
    m_fileContent.ids += replacedObjects;
}

void Page::setFileState(const FileState& state)
{
    revision = state.revision;
    deleted = state.deleted;
    changed = state.changed;
    m_fileContent = state.content;
    saysFromSidecar = false;
    for (const auto& object : objects) {
        if (m_fileContent.ids.contains(object->id)) {
            object->cameAs = {};
        }
    }
}

QJsonObject Page::FileContent::object(const QString& id) const
{
    const QJsonArray objects = fields.value(QLatin1String("objects")).toArray();
    for (const auto& object : objects) {
        if (object.toObject().value(QLatin1String("id")).toString() == id) {
            return object.toObject();
        }
    }
    return {};
}

void Page::FileContent::addStroke(const VectorStroke& stroke)
{
    ids.append(stroke.id);
    colors.append(stroke.color.rgba());
    if (stroke.part.isOf(stroke.id)) {
        partOf.insert(stroke.id, stroke.part.of());
    }
    if (Says::isOn(stroke)) {
        says.insert(stroke.id, stroke.unknown.value(Says::field()).toObject());
    }
}

Page::FileContent Page::FileContent::of(const QJsonObject& json)
{
    FileContent content;
    content.fields = json;
    QJsonArray layers;
    const QJsonArray array = json.value(QLatin1String("layers")).toArray();
    for (const auto& value : array) {
        QJsonObject layer = value.toObject();
        content.ids.append(layer.value(QLatin1String("id")).toString());
        content.colors.append(0);
        const QJsonArray strokes = layer.take(QLatin1String("strokes")).toArray();
        for (const auto& stroke : strokes) {
            const QJsonObject o = stroke.toObject();
            content.ids.append(o.value(QLatin1String("id")).toString());
            content.colors.append(QColor(o.value(QLatin1String("color")).toString()).rgba());
            if (const QString whole = o.value(QLatin1String("part_of")).toString(); !whole.isEmpty()) {
                content.partOf.insert(content.ids.last(), whole);
            }
            if (const QJsonObject says = o.value(Says::field()).toObject(); !says.isEmpty()) {
                content.says.insert(content.ids.last(), says);
            }
        }
        layers.append(layer);
    }
    content.fields[QStringLiteral("layers")] = layers;
    const QJsonArray objects = json.value(QLatin1String("objects")).toArray();
    for (const auto& object : objects) {
        content.ids.append(object.toObject().value(QLatin1String("id")).toString());
    }
    return content;
}

QLatin1String Page::objectPart(const QString& field)
{
    static constexpr const char* kPlace[] = {"x", "y", "rotation", "zOrder", "layer", "visible", "locked"};
    if (UnknownFields::contains(kPlace, field)) {
        return QLatin1String("/place");
    }
    return field == QLatin1String("width") || field == QLatin1String("height") ? QLatin1String("/size")
                                                                               : QLatin1String("");
}

QLatin1String Page::pagePart(const QString& field)
{
    static constexpr const char* kBackground[] = {"backgroundType", "pdfPageNumber", "pdfSourceId",
                                                  "backgroundColor", "gridColor", "gridSpacing", "lineSpacing"};
    if (UnknownFields::contains(kBackground, field)) {
        return QLatin1String("background");
    }
    if (field == QLatin1String("width") || field == QLatin1String("height")) {
        return QLatin1String("size");
    }
    return field == QLatin1String("isBookmarked") || field == QLatin1String("bookmarkLabel")
        ? QLatin1String("bookmark") : QLatin1String();
}

QStringList Page::FileContent::changedSince(const FileContent& before) const
{
    QStringList changed;
    const auto note = [&changed](const QString& name) {
        if (!changed.contains(name)) {
            changed.append(name);
        }
    };
    // Names of the fields with different values. Numbers may be kept in different ways.
    const auto differing = [](const QJsonObject& was, const QJsonObject& is, auto found) {
        const auto look = [&](const QString& name) {
            const QJsonValue a = was.value(name);
            const QJsonValue b = is.value(name);
            if (a != b && !(a.isDouble() && b.isDouble() && a.toDouble() == b.toDouble())) {
                found(name);
            }
        };
        for (auto it = is.constBegin(); it != is.constEnd(); ++it) {
            look(it.key());
        }
        for (auto it = was.constBegin(); it != was.constEnd(); ++it) {
            if (!is.contains(it.key())) {
                look(it.key());
            }
        }
    };
    const auto byId = [](const QJsonValue& list) {
        QHash<QString, QJsonObject> things;
        const QJsonArray array = list.toArray();
        for (const auto& value : array) {
            const QJsonObject thing = value.toObject();
            things.insert(thing.value(QLatin1String("id")).toString(), thing);
        }
        return things;
    };

    if (colors != before.colors || ids != before.ids) {
        QHash<QString, QRgb> were;
        were.reserve(before.ids.size());
        for (qsizetype i = 0; i < before.ids.size(); ++i) {
            were.insert(before.ids.at(i), before.colors.value(i));
        }
        // Cut and recoloured in one save: the pieces are new, but not their colour
        QHash<QString, QRgb> ofPieces;
        for (auto it = before.partOf.cbegin(); it != before.partOf.cend(); ++it) {
            ofPieces.insert(it.value(), were.value(it.key()));
        }
        for (qsizetype i = 0; i < colors.size(); ++i) {
            const QString& id = ids.at(i);
            const QString whole = were.contains(id) ? QString() : partOf.value(id);
            const QRgb was = whole.isEmpty() ? were.value(id, colors.at(i))
                                             : were.value(whole, ofPieces.value(whole, colors.at(i)));
            if (was != colors.at(i)) {
                note(id);
            }
        }
    }

    if (says != before.says) {
        const QSet<QString> were(before.ids.cbegin(), before.ids.cend());
        for (qsizetype i = 0; i < colors.size(); ++i) {
            const QString& id = ids.at(i);
            if (were.contains(id) && says.value(id) != before.says.value(id)) {
                note(id + QLatin1Char('/') + Says::field());
            }
        }
    }

    const QJsonValue objects = fields.value(QLatin1String("objects"));
    const QJsonValue earlier = before.fields.value(QLatin1String("objects"));
    if (objects != earlier && !earlier.isUndefined()) {
        const QHash<QString, QJsonObject> were = byId(earlier);
        const QJsonArray array = objects.toArray();
        for (const auto& value : array) {
            const QJsonObject object = value.toObject();
            const QString id = object.value(QLatin1String("id")).toString();
            if (const auto was = were.constFind(id); was != were.cend()) {
                differing(*was, object, [&](const QString& field) {
                    if (field != QLatin1String("layerAffinity")) {  // for 1.x only
                        note(id + objectPart(field));
                    }
                });
            }
        }
    }

    const QJsonArray layers = fields.value(QLatin1String("layers")).toArray();
    const QJsonArray layersBefore = before.fields.value(QLatin1String("layers")).toArray();
    if (layers != layersBefore) {
        const QHash<QString, QJsonObject> were = byId(layersBefore);
        QStringList order, orderBefore;
        for (const auto& value : layers) {
            const QJsonObject layer = value.toObject();
            const QString id = layer.value(QLatin1String("id")).toString();
            if (const auto was = were.constFind(id); was != were.cend()) {
                order.append(id);
                differing(*was, layer, [&](const QString& field) { note(id + QLatin1Char('/') + field); });
            }
        }
        for (const auto& value : layersBefore) {
            const QString id = value.toObject().value(QLatin1String("id")).toString();
            if (order.contains(id)) {
                orderBefore.append(id);
            }
        }
        if (order != orderBefore) {
            note(QStringLiteral("layers"));
        }
    }

    differing(before.fields, fields, [&](const QString& field) {
        if (const QLatin1String part = pagePart(field); !part.isEmpty()) {
            note(part);
        }
    });
    return changed;
}

/// Changes of what wasn't in the file the last time, but isn't new either: pieces of
/// strokes, objects from other pages, and what undo brought back.
QStringList Page::FileState::broughtChanges(const FileContent& now) const
{
    QStringList found;
    const QSet<QString> were(content.ids.cbegin(), content.ids.cend());
    if (!now.partOf.isEmpty() && !changed.isEmpty()) {
        // Pieces of a stroke that had got another colour before
        const QHash<QString, ChangeStamp> earlier = ChangeList::read(changed);
        QSet<QString> recoloured;
        for (const QString& id : content.ids) {
            if (earlier.contains(id)) {
                recoloured.insert(content.partOf.value(id, id));
            }
        }
        for (auto it = now.partOf.cbegin(); it != now.partOf.cend(); ++it) {
            if (!were.contains(it.key()) && recoloured.contains(it.value())) {
                found.append(it.key());
            }
        }
    }
    const QHash<QString, ChangeStamp> gone = ChangeList::read(deleted);
    if (!gone.isEmpty()) {
        QSet<QString> inPieces;
        for (const QString& whole : content.partOf) {
            inPieces.insert(whole);
        }
        for (qsizetype i = 0; i < now.colors.size(); ++i) {
            const QString& id = now.ids.at(i);
            const QString whole = now.partOf.value(id);
            if (gone.contains(id) && !were.contains(id) && (now.says.contains(id) || content.goneSays.contains(id))) {
                found.append(id + QLatin1Char('/') + Says::field());  // what was noted for it went with it
            }
            if (now.colors.at(i) == 0 || were.contains(id) || (!gone.contains(id) && !gone.contains(whole))) {
                continue;
            }
            const auto was = content.goneStrokes.constFind(content.goneStrokes.contains(id) ? id : whole);
            // Unless other pieces show it, nobody can tell after the page was read again
            if (was != content.goneStrokes.cend() ? *was != now.colors.at(i)
                                                  : !were.contains(whole) && !inPieces.contains(whole)) {
                found.append(id);
            }
        }
    }
    const QJsonArray objects = now.fields.value(QLatin1String("objects")).toArray();
    if (!objects.isEmpty() && (!deleted.isEmpty() || !now.cameAs.isEmpty())) {
        const auto saying = [](const QJsonObject& object) {
            QJsonObject says;
            for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
                if (objectPart(it.key()).isEmpty() && it.key() != QLatin1String("layerAffinity")) {
                    says.insert(it.key(), it.value());
                }
            }
            // Through text and back, as numbers are kept in different ways
            return QJsonDocument(says).toJson(QJsonDocument::Compact);
        };
        for (const auto& value : objects) {
            const QJsonObject object = value.toObject();
            const QString id = object.value(QLatin1String("id")).toString();
            const bool isBack = gone.contains(id);
            if (were.contains(id) || (!isBack && !now.cameAs.contains(id))) {
                continue;
            }
            // Since it left the other page, and since it was here before
            const QList<QJsonObject> earlier{now.cameAs.value(id), content.goneObjects.value(id)};
            const bool canTell = !earlier.at(0).isEmpty() || !earlier.at(1).isEmpty();
            if (!canTell || std::any_of(earlier.cbegin(), earlier.cend(), [&](const QJsonObject& was) {
                    return !was.isEmpty() && saying(was) != saying(object);
                })) {
                found.append(id);
            }
            found.append(id + QStringLiteral("/place"));
        }
    }
    return found;
}

void Page::FileState::next(const FileContent& now)
{
    revision.next();
    QHash<QString, QRgb> goneStrokes = content.goneStrokes;
    QHash<QString, QJsonObject> goneObjects = content.goneObjects;
    QSet<QString> goneSays = content.goneSays;
    if (!content.ids.isEmpty() || !deleted.isEmpty() || !changed.isEmpty() || !now.cameAs.isEmpty()) {
        const QSet<QString> here(now.ids.cbegin(), now.ids.cend());
        const QHash<QString, ChangeStamp> changedBefore = ChangeList::read(changed);
        QStringList gone;
        for (qsizetype i = 0; i < content.ids.size(); ++i) {
            const QString& id = content.ids.at(i);
            if (here.contains(id)) {
                continue;
            }
            gone.append(id);
            // Whoever has other pieces of the same stroke has to know as well
            const QString whole = content.partOf.value(id);
            if (!whole.isEmpty() && !here.contains(whole) && !gone.contains(whole)) {
                gone.append(whole);
            }
            if (content.says.contains(id)) {
                goneSays.insert(id);
            }
            if (content.colors.value(i) != 0) {
                // If its colour was noted, that goes now, and it needs a new note later
                goneStrokes.insert(id, changedBefore.contains(id) ? 0 : content.colors.at(i));
            } else if (const QJsonObject object = content.object(id); !object.isEmpty()) {
                goneObjects.insert(id, object);
            }
        }
        QStringList different = now.changedSince(content);
        const QStringList brought = broughtChanges(now);
        for (const QString& name : brought) {
            if (!different.contains(name)) {
                different.append(name);
            }
        }
        // Undo may have brought some back. Whoever knows of the deletion sees that this
        // version was made after it.
        deleted = ChangeList::next(deleted, gone, revision.stamp(),
                                   [&](const QString& id) { return here.contains(id); });
        const QSet<QString> left(gone.cbegin(), gone.cend());
        changed = ChangeList::next(changed, different, revision.stamp(), [&](const QString& name) {
            // An object may only have moved to another page: what it says was changed here
            return !left.isEmpty() && left.contains(name.section(QLatin1Char('/'), 0, 0)) && !goneObjects.contains(name);
        });
    }
    content = now;
    content.cameAs.clear();
    content.goneStrokes = std::move(goneStrokes);
    content.goneObjects = std::move(goneObjects);
    content.goneSays = std::move(goneSays);
}

std::unique_ptr<Page> Page::fromJson(const QJsonObject& obj)
{
    std::vector<std::unique_ptr<VectorLayer>> layers;
    const QJsonArray layersArray = obj["layers"].toArray();
    for (const auto& val : layersArray) {
        layers.push_back(std::make_unique<VectorLayer>(VectorLayer::fromJson(val.toObject())));
    }
    return fromJson(obj, std::move(layers));
}

std::unique_ptr<Page> Page::fromJson(const QJsonObject& obj,
                                     std::vector<std::unique_ptr<VectorLayer>> layers)
{
    auto page = std::make_unique<Page>();
    
    // Replaces the default layer
    page->vectorLayers = std::move(layers);
    
    // Identity
    // Phase C.0.1: Load UUID, or keep the generated one for legacy documents
    QString loadedUuid = obj["uuid"].toString();
    if (!loadedUuid.isEmpty()) {
        page->uuid = loadedUuid;
    }
    // else: page->uuid already has a freshly generated UUID from constructor
    
    page->pageIndex = obj["pageIndex"].toInt(0);
    // Default to US Letter at 96 DPI (consistent with Document::defaultPageSize)
    page->size = QSizeF(obj["width"].toDouble(816), obj["height"].toDouble(1056));
    
    // Background
    page->backgroundType = static_cast<BackgroundType>(obj["backgroundType"].toInt(0));
    page->pdfPageNumber = obj["pdfPageNumber"].toInt(-1);
    page->pdfSourceId = obj["pdfSourceId"].toString();  // empty = primary source
    page->backgroundColor = QColor(obj["backgroundColor"].toString("#ffffffff"));
    page->gridColor = QColor(obj["gridColor"].toString("#c8c8c8"));  // Gray (200,200,200) in 6-char hex
    page->gridSpacing = obj["gridSpacing"].toInt(32);
    page->lineSpacing = obj["lineSpacing"].toInt(32);
    
    // Bookmarks (Task 1.2.6)
    page->isBookmarked = obj["isBookmarked"].toBool(false);
    page->bookmarkLabel = obj["bookmarkLabel"].toString();
    
    // Active layer
    page->activeLayerIndex = obj["activeLayerIndex"].toInt(0);
    
    // Ensure at least one layer exists
    if (page->vectorLayers.empty()) {
        page->vectorLayers.push_back(std::make_unique<VectorLayer>("Layer 1"));
    }
    
    // Clamp active layer index
    if (page->activeLayerIndex >= static_cast<int>(page->vectorLayers.size())) {
        page->activeLayerIndex = static_cast<int>(page->vectorLayers.size()) - 1;
    }
    
    // Objects
    QJsonArray objectsArray = obj["objects"].toArray();
    QVector<QJsonObject> oldBoxes;
    for (const auto& val : objectsArray) {
        const QJsonObject json = val.toObject();
        if (OldRecognizedText::isBox(json)) {
            oldBoxes.append(json);
            continue;
        }
        auto object = InsertedObject::fromJson(json);
        if (object && !TextBoxObject::isNothing(*object)) {
            // Older versions have only the number, which the object reads itself
            if (json.contains(QStringLiteral("layer"))) {
                page->tieToLayer(*object, json.value(QStringLiteral("layer")).toString());
            }
            page->objects.push_back(std::move(object));
        }
    }
    
    if (!oldBoxes.isEmpty()) {
        OldRecognizedText::adoptBoxes(*page, oldBoxes, false);
    }
    
    if (page->backgroundType == BackgroundType::PDF) {
        page->inkForDark = obj.contains("inkForDark") ? obj["inkForDark"].toBool() : page->chosenForDark();
    }
    page->unknown = unknownOf(obj);
    page->revision = Revision::read(obj);
    page->deleted = obj["deleted"].toArray();
    page->changed = obj["changed"].toArray();
    page->noteFileContent();
    
    // Build affinity map after loading all objects
    page->rebuildAffinityMap();
    
    page->modified = false;
    return page;
}

int Page::loadImages(const QString& basePath, const QHash<QString, QImage>& decoded)
{
    if (basePath.isEmpty()) {
        #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "Page::loadImages: basePath is empty, skipping";
        #endif
        return 0;
    }
    
    // CR-O2: Use virtual loadAssets() instead of type-specific code
    // This allows future object types with assets to work automatically.
    int loaded = 0;
    for (auto& obj : objects) {
        // loadAssets() returns true for objects without external assets (base class)
        // For ImageObject, it loads the pixmap from the assets folder
        if (!obj->isAssetLoaded()) {  // Only load if not already loaded
            auto* image = decoded.isEmpty() ? nullptr : dynamic_cast<ImageObject*>(obj.get());
            auto* other = decoded.isEmpty() ? nullptr : dynamic_cast<UnknownObject*>(obj.get());
            if (other) {
                other->setPreview(decoded.value(other->previewPath(basePath)));
            }
            if ((image && image->adoptFileImage(decoded.value(image->fullPath(basePath))))
                || (other && other->hasPreview())
                || obj->loadAssets(basePath)) {
                loaded++;
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "Page::loadImages: Loaded asset for" << obj->type() 
                         << "object" << obj->id;
#endif
            } else {
                qWarning() << "Page::loadImages: Failed to load asset for" 
                           << obj->type() << "object" << obj->id;
            }
        }
    }
    return loaded;
}

// ===== Factory Methods =====

std::unique_ptr<Page> Page::createDefault(const QSizeF& pageSize)
{
    auto page = std::make_unique<Page>(pageSize);
    page->backgroundType = BackgroundType::None;
    return page;
}

std::unique_ptr<Page> Page::createForPdf(const QSizeF& pageSize, int pdfPage, const QString& sourceId)
{
    auto page = std::make_unique<Page>(pageSize);
    page->backgroundType = BackgroundType::PDF;
    page->pdfPageNumber = pdfPage;
    page->pdfSourceId = sourceId;
    return page;
}

// ===== Utility =====

QRectF Page::contentBounds() const
{
    QRectF bounds;
    for (const auto& layer : vectorLayers) {
        bounds |= layer->boundingBox();
    }
    for (const auto& object : objects) {
        bounds |= object->boundingRect();
    }
    return bounds;
}

bool Page::hasContent() const
{
    // Check layers for strokes
    for (const auto& layer : vectorLayers) {
        if (!layer->isEmpty()) {
            return true;
        }
    }
    
    // Check for objects
    return !objects.empty();
}

QJsonObject Page::unknownOf(const QJsonObject& obj)
{
    return UnknownFields::of(obj, kPageFields);
}

bool Page::hasUnknown() const
{
    return !unknown.isEmpty() || !unlistedLayers.empty()
        || std::any_of(vectorLayers.cbegin(), vectorLayers.cend(),
                       [](const auto& layer) { return !layer->unknown.isEmpty(); });
}

bool Page::isPlainPdfPage() const
{
    if (backgroundType != BackgroundType::PDF || isBookmarked || hasContent() || hasUnknown()
        || vectorLayers.size() != 1 || revision.number > 0) {
        return false;  // a file says what was deleted there
    }
    const VectorLayer& layer = *vectorLayers.front();
    return layer.visible && !layer.locked && layer.opacity == 1.0
        && layer.name == Page().vectorLayers.front()->name;
}

QStringList Page::assets() const
{
    QStringList files = BundleAssets::listed(unknown);
    for (const auto& object : objects) {
        files += object->assets();
    }
    files.removeDuplicates();
    return files;
}

void Page::clearContent()
{
    // Clear all layers
    for (auto& layer : vectorLayers) {
        layer->clear();
    }
    
    // Clear objects and affinity map
    objects.clear();
    objectsByAffinity.clear();
    
    modified = true;
}

QRectF Page::contentBoundingRect() const
{
    QRectF bounds;
    
    // Get bounds from all layers
    for (const auto& layer : vectorLayers) {
        QRectF layerBounds = layer->boundingBox();
        if (!layerBounds.isEmpty()) {
            if (bounds.isEmpty()) {
                bounds = layerBounds;
            } else {
                bounds = bounds.united(layerBounds);
            }
        }
    }
    
    // Get bounds from objects
    for (const auto& obj : objects) {
        QRectF objBounds = obj->boundingRect();
        if (!objBounds.isEmpty()) {
            if (bounds.isEmpty()) {
                bounds = objBounds;
            } else {
                bounds = bounds.united(objBounds);
            }
        }
    }
    
    return bounds;
}
