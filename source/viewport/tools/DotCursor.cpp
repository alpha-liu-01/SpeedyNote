// ============================================================================
// DotCursor - Implementation
// ============================================================================

#include "DotCursor.h"

#include <QPainter>
#include <QPixmap>

#include <cmath>

const QCursor& DotCursor::get(const QColor& color, qreal diameter, qreal dpr)
{
    // To half pixels: a pinch would make hundreds of cursors
    diameter = std::round(qBound(kSmallest, diameter, kLargest) * 2.0) / 2.0;
    if (color == m_color && diameter == m_diameter && dpr == m_dpr) {
        return m_cursor;
    }
    m_color = color;
    m_diameter = diameter;
    m_dpr = dpr;

    // Even, so that the middle is where the hot spot can be
    constexpr qreal kOutline = 1.0;
    const int half = int(std::ceil(diameter / 2.0 + kOutline)) + 1;
    QPixmap picture(QSize(2 * half, 2 * half) * dpr);
    picture.setDevicePixelRatio(dpr);
    picture.fill(Qt::transparent);
    {
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::Antialiasing);
        const QPointF middle(half, half);
        const bool dark = qGray(color.rgb()) < 128;
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(dark ? QColor(255, 255, 255, 220) : QColor(0, 0, 0, 160), kOutline));
        painter.drawEllipse(middle, (diameter + kOutline) / 2.0, (diameter + kOutline) / 2.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(middle, diameter / 2.0, diameter / 2.0);
    }
    m_cursor = QCursor(picture, half, half);
    return m_cursor;
}
