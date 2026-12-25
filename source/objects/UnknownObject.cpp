// ============================================================================
// UnknownObject - Implementation
// ============================================================================

#include "UnknownObject.h"

#include "../core/BundleAssets.h"

#include <QCoreApplication>

void UnknownObject::render(QPainter& painter, qreal zoom) const
{
    const QRectF rect(position * zoom, size * zoom);
    if (!visible || rect.isEmpty()) {
        return;
    }
    painter.save();
    if (rotation != 0.0) {
        painter.translate(rect.center());
        painter.rotate(rotation);
        painter.translate(-rect.center());
    }
    if (hasPreview()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage(rect, m_preview);
    } else {
        const qreal line = qMin(qMax(1.0, zoom), qMin(rect.width(), rect.height()) / 2.0);
        painter.setPen(QPen(QColor(140, 140, 140), line, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
        painter.setBrush(QColor(235, 235, 235));
        painter.drawRect(rect.adjusted(line / 2.0, line / 2.0, -line / 2.0, -line / 2.0));

        QFont font = painter.font();
        font.setPixelSize(qMax(1, qRound(12.0 * zoom)));
        painter.setFont(font);
        painter.setPen(QColor(90, 90, 90));
        const QString text = QCoreApplication::translate("UnknownObject", "Needs a newer SpeedyNote");
        const QRectF inside = rect.adjusted(4.0 * zoom, 4.0 * zoom, -4.0 * zoom, -4.0 * zoom);
        const int flags = Qt::AlignCenter | Qt::TextWordWrap;
        // Better no text than half of it
        if (inside.isValid() && inside.contains(painter.boundingRect(inside, flags, text))) {
            painter.drawText(inside, flags, text);
        }
    }
    painter.restore();
}

QString UnknownObject::previewFile(const QJsonObject& obj)
{
    const QString file = obj.value(QLatin1String("preview")).toString();
    return BundleAssets::isInside(file) ? file : QString();
}

void UnknownObject::loadFromJson(const QJsonObject& obj)
{
    InsertedObject::loadFromJson(obj);
    m_previewFile = previewFile(obj);
}

bool UnknownObject::loadAssets(const QString& bundlePath)
{
    if (!m_previewFile.isEmpty() && !bundlePath.isEmpty()) {
        m_preview = QImage(previewPath(bundlePath));
    }
    return isAssetLoaded();
}

QStringList UnknownObject::ownAssets() const
{
    return m_previewFile.isEmpty() ? QStringList() : QStringList{m_previewFile};
}

size_t UnknownObject::pictureKey() const
{
    return qHashMulti(0, size.width(), size.height(), m_preview.cacheKey());
}

std::unique_ptr<InsertedObject> UnknownObject::pictureCopy() const
{
    auto copy = std::make_unique<UnknownObject>(m_type);
    copyPictureTo(*copy);
    copy->m_preview = m_preview;
    return copy;
}

std::unique_ptr<InsertedObject> UnknownObject::exportCopy(bool) const
{
    return hasPreview() ? pictureCopy() : nullptr;
}
