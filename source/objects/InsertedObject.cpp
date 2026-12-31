// ============================================================================
// InsertedObject - Implementation
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.1.2)
// ============================================================================

#include "InsertedObject.h"
#include "../core/NewId.h"
#include "ImageObject.h"
#include "LinkObject.h"
#include "TextBoxObject.h"
#include "OcrTextObject.h"
#include "UnknownObject.h"

#include "../core/BundleAssets.h"
#include "../core/UnknownFields.h"

#include <QTransform>
#include <QJsonArray>

#include <atomic>

QJsonObject InsertedObject::toJson() const
{
    QJsonObject obj = m_unknown;
    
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
    
    if (const QStringList files = assets(); !files.isEmpty()) {
        obj["assets"] = QJsonArray::fromStringList(files);
    }
    
    return obj;
}

bool InsertedObject::knowsField(const QString& name) const
{
    static constexpr const char* kFields[] = {
        "type", "id", "x", "y", "width", "height", "zOrder", "locked", "visible", "rotation",
        "layerAffinity", "layer", "assets"};
    return UnknownFields::contains(kFields, name);
}

QStringList InsertedObject::assets() const
{
    QStringList files = ownAssets();
    for (const QString& file : m_otherAssets) {
        if (!files.contains(file)) {
            files.append(file);
        }
    }
    return files;
}

void InsertedObject::keepUnknown(const QJsonObject& obj)
{
    // What loadFromJson() kept, stays
    const QJsonObject unknown =
        UnknownFields::without(obj, [this](const QString& name) { return knowsField(name); });
    for (auto it = unknown.constBegin(); it != unknown.constEnd(); ++it) {
        m_unknown.insert(it.key(), it.value());
    }
    m_otherAssets = BundleAssets::listed(obj);
    const QStringList own = ownAssets();
    for (const QString& file : own) {
        m_otherAssets.removeAll(file);
    }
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
        id = NewId::make();
    }
}

QRectF InsertedObject::turned(const QRectF& rect, qreal degrees)
{
    if (degrees == 0.0) {
        return rect;
    }
    const QPointF centre = rect.center();
    QTransform transform;
    transform.translate(centre.x(), centre.y());
    transform.rotate(degrees);
    transform.translate(-centre.x(), -centre.y());
    return transform.mapRect(rect);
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

const InsertedObject& InsertedObject::shown(bool turned) const
{
    if (!turned || !hasInk()) {
        m_turned.reset();
        return *this;
    }
    prepareLayout();  // the size is this one's, not the copy's
    if (const size_t key = pictureKey(); !m_turned || m_turnedOf != key) {
        m_turned = pictureCopy();
        m_turned->turnInk(true);
        m_turnedOf = key;
    }
    copyPictureTo(*m_turned);
    return *m_turned;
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
        if (objectType.isEmpty()) {
            return nullptr;  // not an object
        }
        result = std::make_unique<UnknownObject>(objectType);
    }
    
    // Load common and type-specific data
    result->loadFromJson(obj);
    result->keepUnknown(obj);
    
    return result;
}
