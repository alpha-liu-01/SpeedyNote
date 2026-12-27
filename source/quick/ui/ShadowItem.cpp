// ============================================================================
// ShadowItem - Implementation
// ============================================================================

#include "ShadowItem.h"

#include "../../theme/ThemeIcons.h"
#include "../../theme/ThemeManager.h"

#include <QQuickWindow>
#include <QSGNinePatchNode>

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
    auto* node = static_cast<QSGNinePatchNode*>(old);
    if (!node) {
        node = window()->createNinePatchNode();
        m_other = true;
    }
    if (m_other) {
        m_other = false;
        const ThemeManager& theme = ThemeManager::instance();
        const QImage picture = ThemeIcons::shadow(theme.style().shadow(m_high, theme.isDark()), m_corner, 1.0);
        QSGTexture* texture = window()->createTextureFromImage(picture);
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
