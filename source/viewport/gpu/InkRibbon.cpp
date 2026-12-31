// ============================================================================
// InkRibbon - Implementation
// ============================================================================

#include "InkRibbon.h"

QRectF InkRibbon::bounds(const VectorStroke& stroke)
{
    const qreal reach = stroke.maxHalfWidth();
    return stroke.boundingBox.adjusted(-reach, -reach, reach, reach);
}

size_t InkRibbon::exclusionKey(const QSet<QString>& ids)
{
    size_t key = 0;
    for (const QString& id : ids) {
        key += qHash(id, size_t(0x9e3779b9)) | 1u;  // order-independent
    }
    return key;
}
