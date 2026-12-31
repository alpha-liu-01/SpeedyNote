#include "LinkObject.h"
#include "../core/BundleAssets.h"
#include "../core/DarkPaper.h"
#include "../core/UnknownFields.h"
#include <QCache>
#include <QMutex>
#include <QPainter>
#include <QJsonArray>

#include <algorithm>
#include <array>

// Note: Static icon cache moved to function-local statics in ensureIconLoaded()
// to avoid "Must construct QGuiApplication before QPixmap" crash at startup.

// ============================================================================
// LinkSlot Serialization
// ============================================================================

QJsonObject LinkSlot::toJson() const
{
    QJsonObject obj = unknown;
    
    switch (type) {
        case Type::Unknown:
            break;
        case Type::Empty:
            obj["type"] = "empty";
            break;
        case Type::Position:
            obj["type"] = "position";
            obj["x"] = targetPosition.x();
            obj["y"] = targetPosition.y();
            if (isEdgelessTarget) {
                // Edgeless mode: store tile coordinates
                obj["edgeless"] = true;
                obj["tileX"] = edgelessTileX;
                obj["tileY"] = edgelessTileY;
            } else {
                // Paged mode: store page UUID
                obj["pageUuid"] = targetPageUuid;
            }
            // Omitted when absent so a coordinate-only link round-trips byte for
            // byte, and so an older build reading this file sees exactly what it
            // wrote before.
            if (!targetObjectId.isEmpty()) {
                obj["targetObjectId"] = targetObjectId;
            }
            if (targetSlotIndex >= 0) {
                obj["targetSlotIndex"] = targetSlotIndex;
            }
            break;
        case Type::Url:
            obj["type"] = "url";
            obj["url"] = url;
            break;
        case Type::Markdown:
            obj["type"] = "markdown";
            obj["noteId"] = markdownNoteId;
            break;
    }
    
    return obj;
}

LinkSlot LinkSlot::fromJson(const QJsonObject& obj)
{
    LinkSlot slot;
    QString typeStr = obj["type"].toString();
    
    if (typeStr == "position") {
        slot.type = Type::Position;
        slot.targetPosition = QPointF(obj["x"].toDouble(), obj["y"].toDouble());
        if (obj["edgeless"].toBool()) {
            // Edgeless mode: load tile coordinates
            slot.isEdgelessTarget = true;
            slot.edgelessTileX = obj["tileX"].toInt();
            slot.edgelessTileY = obj["tileY"].toInt();
        } else {
            // Paged mode: load page UUID
            slot.isEdgelessTarget = false;
            slot.targetPageUuid = obj["pageUuid"].toString();
        }
        // Absent in every file written before pairing existed; those links stay
        // coordinate-only, which is what they always were. The slot index must
        // default to -1 rather than toInt()'s 0, which would read as "slot 1".
        slot.targetObjectId = obj["targetObjectId"].toString();
        slot.targetSlotIndex = obj["targetSlotIndex"].toInt(-1);
    } else if (typeStr == "url") {
        slot.type = Type::Url;
        slot.url = obj["url"].toString();
    } else if (typeStr == "markdown") {
        slot.type = Type::Markdown;
        slot.markdownNoteId = obj["noteId"].toString();
    } else if (typeStr.isEmpty() || typeStr == "empty") {
        slot.type = Type::Empty;
    } else {
        slot.type = Type::Unknown;
        slot.unknown = obj;
        return slot;
    }
    static constexpr const char* kFields[] = {
        "type", "x", "y", "edgeless", "tileX", "tileY", "pageUuid", "targetObjectId",
        "targetSlotIndex", "url", "noteId"};
    slot.unknown = UnknownFields::of(obj, kFields);
    
    return slot;
}

// ============================================================================
// LinkObject Implementation
// ============================================================================

LinkObject::LinkObject()
{
    // Default size is icon size
    size = QSizeF(ICON_SIZE, ICON_SIZE);
}

void LinkObject::render(QPainter& painter, qreal zoom) const
{
    if (!visible) return;
    
    if (!region.isEmpty()) {
        renderRegion(painter, zoom);
    }
    
    if (!shouldShowIcon()) {
        return;
    }
    
    ensureIconLoaded();
    
    // Get device pixel ratio for high DPI support
    qreal dpr = 1.0;
    if (painter.device()) {
        dpr = painter.device()->devicePixelRatioF();
    }
    
    // scaledSize is in logical pixels, multiply by DPR for physical pixels
    qreal logicalSize = ICON_SIZE * zoom;
    qreal physicalSize = logicalSize * dpr;
    
    QPixmap icon = tintedIcon(iconColor, physicalSize);
    icon.setDevicePixelRatio(dpr);  // Tell Qt this pixmap is at high DPI
    
    const QPointF iconTopLeft = iconRect().topLeft();
    QPointF drawPos(iconTopLeft.x() * zoom, iconTopLeft.y() * zoom);
    painter.drawPixmap(drawPos.toPoint(), icon);
}

size_t LinkObject::pictureKey() const
{
    size_t key = qHashMulti(0, int(region.style), quint64(region.color.rgba64()),
                            shouldShowIcon(), quint64(iconColor.rgba64()));
    for (const QRectF& r : region.rects) {
        key = qHashMulti(key, r.x(), r.y(), r.width(), r.height());
    }
    // The badge stands on whole units, the highlight does not
    const QPointF badge = iconRect().topLeft();
    const QPointF off = badge.toPoint() - badge;
    return shouldShowIcon() ? qHashMulti(key, off.x(), off.y()) : key;
}

QRectF LinkObject::pictureBounds() const
{
    return shouldShowIcon() ? boundingRect().united(drawnIconRect()) : boundingRect();
}

std::unique_ptr<InsertedObject> LinkObject::pictureCopy() const
{
    auto copy = std::make_unique<LinkObject>();
    copyPictureTo(*copy);
    copy->description = description;
    copy->descriptionUserEdited = descriptionUserEdited;
    copy->iconColor = iconColor;
    copy->region = region;
    copy->linkSlots = linkSlots;
    return copy;
}

void LinkObject::turnInk(bool shown)
{
    // From page to page it is the same marker, only shown thinner
    region.color = shown || region.color.alpha() == 255 ? DarkPaper::ink(region.color) : region.color;
}

void LinkObject::renderRegion(QPainter& painter, qreal zoom) const
{
    if (region.style == HighlightRegion::Style::None || !region.color.isValid()) {
        return;
    }
    
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(region.color);
    
    for (const QRectF& localRect : region.rects) {
        if (localRect.width() < 0.1 || localRect.height() < 0.1) continue;
        
        // Object-local -> page/tile space, then to the painter's scaled space.
        const QRectF pageRect = localRect.translated(position);
        const QRectF r(pageRect.x() * zoom, pageRect.y() * zoom,
                       pageRect.width() * zoom, pageRect.height() * zoom);
        
        switch (region.style) {
            case HighlightRegion::Style::Cover:
                // Marker covering the whole line height.
                painter.drawRect(r);
                break;
            
            case HighlightRegion::Style::Underline: {
                // Derived in unzoomed document units, then scaled once.
                const qreal t = HighlightRegion::underlineThickness(localRect) * zoom;
                painter.drawRect(QRectF(r.left(), r.bottom() - t, r.width(), t));
                break;
            }
            
            case HighlightRegion::Style::DottedUnderline: {
                const qreal t = HighlightRegion::underlineThickness(localRect) * zoom;
                const qreal step = t * HighlightRegion::DOT_SPACING_FACTOR;
                if (step <= 0.0) break;
                
                const qreal y = r.bottom() - t * qreal(0.5);
                const qreal firstX = r.left() + t * qreal(0.5);
                const qreal lastX = r.right() - t * qreal(0.5);
                if (lastX < firstX || (lastX - firstX) / step > HighlightRegion::MOST_DOTS) break;
                
                const bool wasAntialiased =
                    painter.renderHints().testFlag(QPainter::Antialiasing);
                painter.setRenderHint(QPainter::Antialiasing, true);
                for (qreal x = firstX; x <= lastX; x += step) {
                    painter.drawEllipse(QPointF(x, y), t * 0.5, t * 0.5);
                }
                painter.setRenderHint(QPainter::Antialiasing, wasAntialiased);
                break;
            }
            
            case HighlightRegion::Style::None:
                break;
        }
    }
    
    painter.restore();
}

void LinkObject::ensureIconLoaded() const
{
    // Function-local statics are initialized on first call (after QApplication exists)
    // This avoids the "Must construct QGuiApplication before QPixmap" crash
}

const QPixmap& LinkObject::iconPixmap()
{
    // Function-local static - initialized on first call, thread-safe in C++11+
    // Using 256x256 PNG for high DPI support (always downscaling = crisp)
    static QPixmap pixmap(":/resources/icons/link_quote.png");
    return pixmap;
}

QPixmap LinkObject::tintedIcon(const QColor& color, qreal size) const
{
    // Check render cache - avoid recreating tinted icon every frame
    // Allow small size variation (1px) to avoid thrashing during smooth zoom
    if (!m_cachedTintedIcon.isNull() && 
        m_cachedColor == color && 
        qAbs(m_cachedSize - size) < 1.0) {
        return m_cachedTintedIcon;
    }
    
    // Links on a page mostly have the same few colours. The threads that draw small pictures
    // of pages and covers come here at the same time as the canvas.
    static QMutex lock;
    const QMutexLocker locked(&lock);
    static QCache<QPair<quint64, qreal>, QPixmap> shared(16);
    const QPair<quint64, qreal> key(quint64(color.rgba64()), size);
    if (!shared.contains(key)) {
        QImage img = iconPixmap().toImage().scaled(
            int(size), int(size), Qt::KeepAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_ARGB32_Premultiplied);
        // The colour's RGB with the icon's alpha; the colour's own alpha
        // controls the overall opacity.
        std::array<QRgb, 256> tinted;
        for (int alpha = 0; alpha < 256; ++alpha) {
            tinted[size_t(alpha)] = qPremultiply(
                qRgba(color.red(), color.green(), color.blue(), alpha * color.alpha() / 255));
        }
        for (int y = 0; y < img.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                line[x] = tinted[size_t(qAlpha(line[x]))];
            }
        }
        shared.insert(key, new QPixmap(QPixmap::fromImage(img)));
    }
    
    // Update cache
    m_cachedTintedIcon = *shared.object(key);
    m_cachedColor = color;
    m_cachedSize = size;
    
    return m_cachedTintedIcon;
}

bool LinkObject::containsPoint(const QPointF& pt) const
{
    // The highlight body is the primary handle once a region exists; the badge
    // stays hit-testable so an annotation is never unreachable, and an empty
    // region reduces this to the historical 24x24 icon test.
    if (!region.isEmpty() && region.containsLocalPoint(pt - position)) {
        return true;
    }
    return shouldShowIcon() && iconRect().contains(pt);
}

void LinkObject::setRegionFromPageRects(const QVector<QRectF>& pageRects)
{
    region.rects.clear();

    if (pageRects.isEmpty()) {
        region.sourceRange = HighlightRegion::SourceRange();
        size = QSizeF(ICON_SIZE, ICON_SIZE);
        return;
    }

    QRectF bounds;
    for (const QRectF& r : pageRects) {
        bounds = bounds.isNull() ? r : bounds.united(r);
    }

    // Rects are stored object-local so a later move is a single position change.
    const QPointF origin = bounds.topLeft();
    region.rects.reserve(pageRects.size());
    for (const QRectF& r : pageRects) {
        region.rects.append(r.translated(-origin));
    }

    position = origin;
    size = bounds.size();
}

QVector<QRectF> LinkObject::regionRectsInPageSpace() const
{
    QVector<QRectF> out;
    out.reserve(region.rects.size());
    for (const QRectF& r : region.rects) {
        out.append(r.translated(position));
    }
    return out;
}

QRectF LinkObject::iconRect() const
{
    // Empty region: position is the icon anchor (pre-region behaviour).
    // Region present: position anchors the highlight, so the badge goes in the
    // margin beside it.
    const QPointF topLeft = region.isEmpty()
                                ? position
                                : position - QPointF(ICON_SIZE + ICON_GAP, 0.0);
    return QRectF(topLeft, QSizeF(ICON_SIZE, ICON_SIZE));
}

bool LinkObject::shouldShowIcon() const
{
    // An empty-region annotation has no other handle, so its badge is
    // unconditional -- which is also why no icon disappears from a document
    // saved before regions existed.
    if (region.isEmpty()) {
        return true;
    }
    return filledSlotCount() > 0 || descriptionUserEdited;
}

QJsonObject LinkObject::toJson() const
{
    QJsonObject obj = InsertedObject::toJson();
    
    obj["description"] = description;
    obj["iconColor"] = iconColor.name(QColor::HexArgb);
    if (descriptionUserEdited) {
        obj["descriptionUserEdited"] = true;
    }
    
    QJsonArray slotsArray;
    for (const LinkSlot& slot : linkSlots) {
        slotsArray.append(slot.toJson());
    }
    obj["slots"] = slotsArray;
    if (pinned) {
        obj["pinned"] = true;
    }
    if (!pinnedAt.isNull()) {
        obj["pinnedAt"] = QJsonObject{{"x", pinnedAt.x()}, {"y", pinnedAt.y()}};
    }
    
    // Omitted when empty so a standalone link icon serializes exactly as it did
    // before regions existed.
    if (!region.isEmpty() || !region.unknown.isEmpty()) {
        obj["region"] = region.toJson();
    }
    
    return obj;
}

QStringList LinkObject::ownAssets() const
{
    QStringList files;
    for (const LinkSlot& slot : linkSlots) {
        const QString file = slot.type == LinkSlot::Type::Markdown
            ? BundleAssets::note(slot.markdownNoteId) : QString();
        if (!file.isEmpty()) {
            files.append(file);
        }
    }
    return files;
}

bool LinkObject::knowsField(const QString& name) const
{
    static constexpr const char* kFields[] = {
        "description", "iconColor", "descriptionUserEdited", "slots", "region", "pinned", "pinnedAt"};
    return UnknownFields::contains(kFields, name) || InsertedObject::knowsField(name);
}

void LinkObject::loadFromJson(const QJsonObject& obj)
{
    InsertedObject::loadFromJson(obj);
    
    description = obj["description"].toString();
    iconColor = QColor(obj["iconColor"].toString());
    if (!iconColor.isValid()) {
        iconColor = QColor(100, 100, 100, 180);
    }
    descriptionUserEdited = obj["descriptionUserEdited"].toBool(false);
    
    QJsonArray slotsArray = obj["slots"].toArray();
    linkSlots = QVector<LinkSlot>(qMax<qsizetype>(SLOT_COUNT, slotsArray.size()));
    for (qsizetype i = 0; i < slotsArray.size(); i++) {
        linkSlots[i] = LinkSlot::fromJson(slotsArray[i].toObject());
    }
    pinned = obj["pinned"].toBool();
    const QJsonObject at = obj["pinnedAt"].toObject();
    pinnedAt = QPointF(at["x"].toDouble(), at["y"].toDouble());
    
    if (obj.contains("region")) {
        region = HighlightRegion::fromJson(obj["region"].toObject());
    } else {
        region = HighlightRegion();
    }
}

int LinkObject::filledSlotCount() const
{
    return int(std::count_if(linkSlots.cbegin(), linkSlots.cend(), [](const LinkSlot& slot) { return !slot.isEmpty(); }));
}

bool LinkObject::hasEmptySlot() const
{
    return firstEmptySlotIndex() >= 0;
}

int LinkObject::firstEmptySlotIndex() const
{
    for (int i = 0; i < SLOT_COUNT; i++) {
        if (linkSlots[i].isEmpty()) return i;
    }
    return -1;
}

int LinkObject::attach(const LinkSlot& thing)
{
    // After the last one: a list grows at its end
    int at = int(linkSlots.size());
    while (at > 0 && linkSlots.at(at - 1).isEmpty()) {
        --at;
    }
    if (at == linkSlots.size()) {
        linkSlots.append(thing);
    } else {
        linkSlots[at] = thing;
    }
    return at;
}

void LinkObject::detach(int index)
{
    if (index < 0 || index >= linkSlots.size()) {
        return;
    }
    linkSlots[index].clear();
    while (linkSlots.size() > SLOT_COUNT && linkSlots.constLast().isEmpty()) {
        linkSlots.removeLast();
    }
}

