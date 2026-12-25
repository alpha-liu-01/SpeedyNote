// ============================================================================
// InsertedObject - Implementation
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.1.2)
// ============================================================================

#include "InsertedObject.h"
#include "ImageObject.h"
#include "LinkObject.h"
#include "TextBoxObject.h"
#include "OcrTextObject.h"

#include <atomic>

QJsonObject InsertedObject::toJson() const
{
    QJsonObject obj;
    
    // Type identifier (subclasses provide this)
    obj["type"] = type();
    
    // Common properties
    obj["id"] = id;
    obj["x"] = position.x();
    obj["y"] = position.y();
    obj["width"] = size.width();
    obj["height"] = size.height();
    obj["zOrder"] = zOrder;
    obj["locked"] = locked;
    obj["visible"] = visible;
    obj["rotation"] = rotation;
    obj["layerAffinity"] = layerAffinity;
    
    return obj;
}

void InsertedObject::loadFromJson(const QJsonObject& obj)
{
    // Load common properties
    id = obj["id"].toString();
    position = QPointF(obj["x"].toDouble(), obj["y"].toDouble());
    size = QSizeF(obj["width"].toDouble(), obj["height"].toDouble());
    zOrder = obj["zOrder"].toInt(0);
    locked = obj["locked"].toBool(false);
    visible = obj["visible"].toBool(true);
    rotation = obj["rotation"].toDouble(0.0);
    layerAffinity = obj["layerAffinity"].toInt(-1);  // Default: below all strokes
    
    // Generate ID if missing (for backwards compatibility)
    if (id.isEmpty()) {
        id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
}

bool InsertedObject::containsPoint(const QPointF& pt) const
{
    // Default: simple bounding rect check
    // Subclasses can override for more precise hit testing
    // (e.g., checking transparent pixels in images)
    return boundingRect().contains(pt);
}

void InsertedObject::renderUpright(QPainter& painter, bool withoutText) const
{
    // Turning the painter back instead would leave it a rotated one, for which
    // text is drawn differently.
    qreal& turned = const_cast<InsertedObject*>(this)->rotation;
    const qreal was = turned;
    turned = 0.0;
    withoutText ? renderWithoutText(painter, 1.0) : render(painter, 1.0);
    turned = was;
}

void InsertedObject::copyPictureTo(InsertedObject& copy) const
{
    copy.position = position;
    copy.size = size;
    copy.visible = visible;
    copy.rotation = rotation;
}

quint64 InsertedObject::nextInstance()
{
    static std::atomic<quint64> last{0};
    return ++last;
}

std::unique_ptr<InsertedObject> InsertedObject::fromJson(const QJsonObject& obj)
{
    QString objectType = obj["type"].toString();
    
    std::unique_ptr<InsertedObject> result;
    
    // Factory: create appropriate subclass based on type
    // Add new object types here as they are implemented
    
    if (objectType == "image") {
        result = std::make_unique<ImageObject>();
    }
    else if (objectType == "link") {
        result = std::make_unique<LinkObject>();
    }
    else if (objectType == "textbox") {
        result = std::make_unique<TextBoxObject>();
    }
    else if (objectType == "ocr_text") {
        result = std::make_unique<OcrTextObject>();
    }
    else {
        // Unknown type - return nullptr
        // Caller should handle this gracefully (skip unknown objects)
        return nullptr;
    }
    
    // Load common and type-specific data
    if (result) {
        result->loadFromJson(obj);
    }
    
    return result;
}
