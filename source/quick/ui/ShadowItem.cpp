// ============================================================================
// ShadowItem - Implementation
// ============================================================================

#include "ShadowItem.h"

#include "../../theme/ThemeIcons.h"
#include "../../theme/ThemeManager.h"

#include <QCache>
#include <QQuickWindow>
#include <QSGNinePatchNode>

namespace {
/// Many things have the same one, and each takes some milliseconds on a slow device. Used only while a window is
/// brought in step, when the main thread waits.
QImage pictureOf(int corner, bool high)
{
    static QCache<QString, QImage> made(40);
    const ThemeManager& theme = ThemeManager::instance();
    const QVector<Style::Shadow> layers = theme.style().shadow(high, theme.isDark());
    QString key = QString::number(corner);
    for (const Style::Shadow& layer : layers) {
        key += QStringLiteral(" %1/%2/%3/%4").arg(layer.down).arg(layer.blur).arg(layer.grow).arg(layer.black);
    }
    if (const QImage* ready = made.object(key)) {
        return *ready;
    }
    const QImage picture = ThemeIcons::shadow(layers, corner, 1.0);
    made.insert(key, new QImage(picture));
    return picture;
}
} // namespace

ShadowItem::ShadowItem(QQuickItem* parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents);
    const auto again = [this] {
        m_other = true;
        update();
    };
    connect(this, &ShadowItem::changed, this, again);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, again);
}

QSGNode* ShadowItem::updatePaintNode(QSGNode* old, UpdatePaintNodeData*)
{
    if (width() <= 0 || height() <= 0) {
        delete old;
        return nullptr;
    }
    if (!isVisible()) {
        return old;  // when it is shown
    }
    auto* node = static_cast<QSGNinePatchNode*>(old);
    if (!node) {
        node = window()->createNinePatchNode();
        m_other = true;
    }
    if (m_other) {
        m_other = false;
        QSGTexture* texture = window()->createTextureFromImage(pictureOf(m_corner, m_high));
        texture->setFiltering(QSGTexture::Linear);
        node->setTexture(texture);  // which belongs to the node then
        const qreal edge = ThemeIcons::kShadowRoom + m_corner;
        node->setPadding(edge, edge, edge, edge);
        node->setDevicePixelRatio(1.0);  // of the picture, which is soft anyway
    }
    const qreal room = ThemeIcons::kShadowRoom;
    node->setBounds(boundingRect().adjusted(-room, -room, room, room));
    node->update();
    return node;
}

void ShadowItem::itemChange(ItemChange change, const ItemChangeData& data)
{
    if (change == ItemVisibleHasChanged && data.boolValue) {
        update();
    }
    QQuickItem::itemChange(change, data);
}
