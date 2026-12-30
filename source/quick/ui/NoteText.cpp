// ============================================================================
// NoteText - Implementation
// ============================================================================

#include "NoteText.h"

#include <QElapsedTimer>
#include <QPainter>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QTimer>

#include <cmath>

namespace {
/// A frame has 16 ms, and this isn't all there is to do in it.
constexpr int kWorkMs = 4;
constexpr int kRestMs = 160;
constexpr int kMostPixels = 4096;
constexpr qreal kPad = TextBoxObject::CONTENT_PADDING;
}

/// Those whose picture doesn't fit any more, one after the other
class NoteText::Painters final : public QObject {
public:
    static Painters& instance()
    {
        static Painters all;
        return all;
    }

    void add(NoteText* one)
    {
        if (!m_waiting.contains(one)) {
            m_waiting.append(one);
        }
        if (!m_next.isActive() && !m_rest.isActive()) {
            m_next.start();
        }
    }
    void addAllSoon() { m_rest.start(); }
    void come(NoteText* one) { m_all.append(one); }
    void go(NoteText* one)
    {
        m_all.removeOne(one);
        m_waiting.removeOne(one);
    }

private:
    Painters()
    {
        m_next.setInterval(0);
        m_next.setSingleShot(true);
        connect(&m_next, &QTimer::timeout, this, [this] {
            QElapsedTimer time;
            time.start();
            while (!m_waiting.isEmpty() && time.elapsed() < kWorkMs) {
                m_waiting.takeFirst()->draw();
            }
            if (!m_waiting.isEmpty()) {
                m_next.start(kWorkMs);
            } else {
                m_next.setInterval(0);
            }
        });
        m_rest.setInterval(kRestMs);
        m_rest.setSingleShot(true);
        connect(&m_rest, &QTimer::timeout, this, [this] {
            m_waiting = m_all;
            m_next.start(0);
        });
    }

    QList<NoteText*> m_all, m_waiting;
    QTimer m_next, m_rest;
};

NoteText::NoteText(QQuickItem* parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents);
    m_box.textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
    m_box.showBorder = false;
    m_box.backgroundColor = Qt::transparent;
    Painters::instance().come(this);
}

NoteText::~NoteText() { Painters::instance().go(this); }

void NoteText::redrawSoon() { Painters::instance().addAllSoon(); }

void NoteText::setText(const QString& text)
{
    if (m_text != text) {
        m_text = text;
        layOut();
        emit textChanged();
    }
}

void NoteText::setSize(qreal size)
{
    if (m_size != size) {
        m_size = size;
        layOut();
        emit lookChanged();
    }
}

void NoteText::setColor(const QColor& color)
{
    if (m_color != color) {
        m_color = color;
        layOut();
        emit lookChanged();
    }
}

TextBase NoteText::base() const { return m_box.textBase(); }

int NoteText::boxAt(const QPointF& at) const { return m_box.boxToTickAt(at + QPointF(kPad, kPad)); }
QString NoteText::linkAt(const QPointF& at) const { return m_box.anchorAtLocalPoint(at + QPointF(kPad, kPad)); }

void NoteText::setWriting(qreal height)
{
    const bool writing = height > 0.0;
    if (writing) {
        setImplicitHeight(height);
    }
    if (m_writing != writing) {
        m_writing = writing;
        if (!writing) {
            layOut();
        }
        update();
        emit writingChanged();
    }
}

void NoteText::layOut()
{
    if (width() <= 0.0) {
        return;
    }
    // Laid out like the editor does it, and with boxes to tick
    QStringList formulas;
    m_box.setText(StyledText::withoutFormulas(m_text, formulas));
    if (const StyledText text = m_box.asStyled().withFormulas(formulas); !text.isNull()) {
        m_box.setStyled(text);
    } else {
        m_box.setText(m_text);
    }
    m_box.fontSize = m_size;
    m_box.fontColor = m_color;
    m_box.invalidateLayoutCache();
    m_box.reflowToWidth(width() + 2 * kPad);
    if (!m_writing) {
        setImplicitHeight(m_box.size.height() - 2 * kPad);
    }
    m_stale = true;
    later();
}

void NoteText::later()
{
    if (window()) {
        Painters::instance().add(this);
    }
}

qreal NoteText::scaleNow() const
{
    const QPointF from = mapToScene(QPointF()), to = mapToScene(QPointF(1.0, 0.0));
    return QLineF(from, to).length() * (window() ? window()->effectiveDevicePixelRatio() : 1.0);
}

bool NoteText::draw()
{
    const qreal scale = scaleNow();
    if (!window() || !isVisible() || m_writing || scale <= 0.0 || width() <= 0.0
        || (!m_stale && qFuzzyCompare(scale, m_drawnAt))) {
        return false;
    }
    // Only as much of a long note as its card shows
    const qreal high = qMin(height(), implicitHeight());
    const QSizeF px = QSizeF(width() + 2, high + 2) * scale;
    const qreal less = qMin(1.0, kMostPixels / qMax(px.width(), px.height()));
    QImage image((px * less).toSize().expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter p(&image);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
        p.translate(QPointF(1 - kPad, 1 - kPad) * scale * less);
        m_box.position = QPointF();
        m_box.render(p, scale * less);
    }
    m_image = image;
    m_part = QRectF(QPointF(-1, -1), QSizeF(image.size()) / (scale * less));
    m_drawnAt = scale;
    m_stale = false;
    m_upload = true;
    update();
    return true;
}

QSGNode* NoteText::updatePaintNode(QSGNode* old, UpdatePaintNodeData*)
{
    auto* node = static_cast<QSGImageNode*>(old);
    if (m_writing || (m_part.isEmpty() && !m_upload)) {
        delete node;
        m_upload = !m_image.isNull();
        return nullptr;
    }
    if (!node) {
        node = window()->createImageNode();
        node->setOwnsTexture(true);
        m_upload = !m_image.isNull();
    }
    if (m_upload) {
        node->setTexture(window()->createTextureFromImage(m_image));
        node->setFiltering(QSGTexture::Linear);
        m_upload = false;
    }
    // On whole pixels, as far as it doesn't move now
    const qreal scale = m_drawnAt;
    const QPointF at = mapToScene(m_part.topLeft()) * window()->effectiveDevicePixelRatio();
    const QPointF off = (QPointF(std::round(at.x()), std::round(at.y())) - at) / scale;
    node->setRect(m_part.translated(off));
    return node;
}

void NoteText::geometryChange(const QRectF& now, const QRectF& before)
{
    QQuickItem::geometryChange(now, before);
    if (now.width() != before.width()) {
        layOut();
    } else if (now.height() > before.height()) {
        m_stale = true;
        later();
    }
}

void NoteText::itemChange(ItemChange change, const ItemChangeData& value)
{
    QQuickItem::itemChange(change, value);
    if ((change == ItemSceneChange && value.window) || (change == ItemVisibleHasChanged && value.boolValue)
        || change == ItemDevicePixelRatioHasChanged) {
        later();
    }
}
