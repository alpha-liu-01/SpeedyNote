#pragma once

// ============================================================================
// ShadowItem - the soft shadow behind what floats over the page
// ============================================================================
// Shaped for a rounded rectangle of its own size, and drawn around it. Not a
// BorderImage: that cuts its picture in the wrong places once the scale of the screen
// changes, as it does when a window appears on a screen with 125 %.
// ============================================================================

#include <QQuickItem>

class ShadowItem : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(int corner MEMBER m_corner NOTIFY changed)
    /// A sheet or menu lies higher than a tray.
    Q_PROPERTY(bool high MEMBER m_high NOTIFY changed)

public:
    explicit ShadowItem(QQuickItem* parent = nullptr);

signals:
    void changed();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData* data) override;
    void itemChange(ItemChange change, const ItemChangeData& data) override;

private:
    int m_corner = 0;
    bool m_high = false;
    bool m_other = true;  ///< Needs another picture
};
