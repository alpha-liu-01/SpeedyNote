// ============================================================================
// CanvasWidgets - Implementation
// ============================================================================

#include "CanvasWidgets.h"

#include <QApplication>
#include <QEvent>
#include <QGraphicsEffect>
#include <QImage>
#include <QWidget>

#include <memory>
#include <utility>

namespace {

/// Where @p widget shows something, in its own coordinates. Shadows go beyond it.
QRect outlineOf(const QWidget* widget)
{
    const QGraphicsEffect* effect = widget->graphicsEffect();
    return effect && effect->isEnabled()
        ? effect->boundingRectFor(widget->rect()).toAlignedRect() : widget->rect();
}

} // namespace

/// One event filter for all canvases. It sees every event of the program, so it
/// has to be quick about the ones it does not want.
class CanvasWidgets::Watcher final : public QObject {
public:
    static Watcher& instance()
    {
        static QPointer<Watcher> watcher;
        if (!watcher) {
            watcher = new Watcher;
            watcher->setParent(qApp);
        }
        return *watcher;
    }

    void add(CanvasWidgets* canvas)
    {
        if (m_canvases.isEmpty()) {
            qApp->installEventFilter(this);
        }
        m_canvases.append(canvas);
    }
    void remove(CanvasWidgets* canvas)
    {
        m_canvases.removeAll(canvas);
        if (m_canvases.isEmpty() && qApp) {
            qApp->removeEventFilter(this);
        }
    }
    const QVector<CanvasWidgets*>& canvases() const { return m_canvases; }

    /// A picture is being taken, which paints the widget. A widget can lie on two
    /// canvases (the splitter's handle), and each would wake the other for ever.
    bool taking = false;

protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::Paint:
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::ZOrderChange:
        case QEvent::ChildRemoved:
            break;
        default:
            return false;
        }
        if (!taking && object->isWidgetType()) {
            auto* widget = static_cast<QWidget*>(object);
            const QVector<CanvasWidgets*> canvases = m_canvases;
            for (CanvasWidgets* canvas : canvases) {
                if (event->type() == QEvent::ChildRemoved) {
                    canvas->childRemoved(widget, static_cast<QChildEvent*>(event)->child());
                } else {
                    canvas->event(widget, event->type());
                }
            }
        }
        return false;
    }

private:
    QVector<CanvasWidgets*> m_canvases;
};

CanvasWidgets::CanvasWidgets(QWidget* host, QWidget* canvas, std::function<void()> wake)
    : m_host(host)
    , m_canvas(canvas)
    , m_wake(std::move(wake))
{
    Watcher::instance().add(this);
}

CanvasWidgets::~CanvasWidgets()
{
    canvasHidden();
    Watcher::instance().remove(this);
}

/// Children of the host, and of its ancestors the ones above the branch with the
/// host, that reach into the canvas. Lowest first.
QVector<QWidget*> CanvasWidgets::widgetsOnTop() const
{
    QVector<QWidget*> found;
    const auto look = [&](QWidget* parent, const QWidget* above) {
        bool isAbove = !above;
        for (QObject* child : parent->children()) {
            if (!child->isWidgetType()) {
                continue;
            }
            auto* widget = static_cast<QWidget*>(child);
            if (widget == above) {
                isAbove = true;
            } else if (isAbove && widget != m_canvas && !widget->isWindow() && widget->isVisible()
                       && !visiblePart(widget).isEmpty()) {
                found.append(widget);
            }
        }
    };
    look(m_host, nullptr);
    for (QWidget* w = m_host; !w->isWindow() && w->parentWidget(); w = w->parentWidget()) {
        look(w->parentWidget(), w);
    }
    return found;
}

/// What of @p widget is within the canvas and not cut off by its parents, in its
/// own coordinates.
QRect CanvasWidgets::visiblePart(const QWidget* widget) const
{
    const QWidget* window = m_host->window();
    QRect part = outlineOf(widget).translated(widget->mapTo(window, QPoint()));
    part &= QRect(m_host->mapTo(window, QPoint()), m_host->size());
    for (const QWidget* p = widget->parentWidget(); p && p != window; p = p->parentWidget()) {
        part &= QRect(p->mapTo(window, QPoint()), p->size());
    }
    return part.isEmpty() ? QRect() : part.translated(-widget->mapTo(window, QPoint()));
}

bool CanvasWidgets::showsAllOf(const QWidget* widget) const
{
    return m_canvas->isVisible() && widget->window() == m_host->window()
        && visiblePart(widget) == outlineOf(widget);
}

const QVector<CanvasWidgetLayer>& CanvasWidgets::layers(qreal dpr)
{
    m_layers.clear();
    const QVector<QWidget*> onTop = widgetsOnTop();
    const QWidget* window = m_host->window();
    const QPoint origin = m_host->mapTo(window, QPoint());
    m_kept.removeIf([&](const auto& entry) { return !onTop.contains(entry.key()); });
    for (QWidget* widget : onTop) {
        Kept& kept = m_kept[widget];
        const QRect part = visiblePart(widget);
        if (kept.dirty || kept.part != part || kept.dpr != dpr) {
            take(widget, kept, part, dpr);
        }
        const QPoint at = widget->mapTo(window, QPoint()) - origin;
        m_layers.append({kept.items.isEmpty() ? QPointF(at + part.topLeft()) : QPointF(at),
                         kept.items, kept.picture});
    }
    return m_layers;
}

void CanvasWidgets::take(QWidget* widget, Kept& kept, const QRect& part, qreal dpr)
{
    kept.dirty = false;
    kept.part = part;
    kept.dpr = dpr;
    kept.items.clear();
    kept.picture = QPixmap();
    const auto* describes = dynamic_cast<const CanvasItems*>(widget);
    if (describes && part == outlineOf(widget)) {  // items can't be cut off
        kept.items = describes->canvasItems();
        return;
    }
    const QSize size = (QSizeF(part.size()) * dpr).toSize();
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        return;
    }
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);
    Watcher& watcher = Watcher::instance();
    const bool before = std::exchange(watcher.taking, true);
    if (widget->graphicsEffect() && widget->graphicsEffect()->isEnabled()) {
        // Qt leaves such a widget out when it is rendered itself. This way it has
        // its parent behind it, which only shows where it is not opaque.
        widget->parentWidget()->render(&image, QPoint(), part.translated(widget->pos()),
                                       QWidget::DrawChildren);
    } else {
        widget->render(&image, QPoint(), part, QWidget::DrawChildren);
    }
    watcher.taking = before;
    image.setDevicePixelRatio(1.0);
    kept.picture = QPixmap::fromImage(std::move(image), Qt::NoOpaqueDetection);
    ++m_taken;
}

/// Something happened to @p widget, which can be any in the program.
void CanvasWidgets::event(QWidget* widget, QEvent::Type type)
{
    if (widget == m_host || widget == m_canvas || !m_canvas->isVisible()
        || widget->window() != m_host->window()) {
        return;
    }
    if (type == QEvent::Hide) {
        // Below a kept one, Qt paints what is behind it
        if (m_kept.contains(widget)) {
            m_wake();
        }
        return;
    }
    if (type == QEvent::Paint) {
        m_unpainted.remove(widget);
    } else if ((type == QEvent::Move || type == QEvent::Resize) && m_unpainted.remove(widget)) {
        widget->update();  // it may come out from behind the canvas
    }
    for (QWidget* w = widget; w && !w->isWindow() && !w->isAncestorOf(m_host);
         w = w->parentWidget()) {
        if (auto it = m_kept.find(w); it != m_kept.end()) {
            // In another place it looks the same
            it->dirty |= w != widget || (type != QEvent::Move && type != QEvent::ZOrderChange);
            m_wake();
            return;
        }
    }
    // A new one, or one that was not over the canvas so far
    if (type != QEvent::Paint && type != QEvent::ChildRemoved) {
        const QPoint at = widget->mapTo(widget->window(), QPoint());
        const QRect canvas(m_host->mapTo(m_host->window(), QPoint()), m_host->size());
        if (canvas.intersects(outlineOf(widget).translated(at))) {
            m_wake();
        }
    }
}

/// @p child, of which little is left, was deleted or moved elsewhere. Another may
/// be made at the same address.
void CanvasWidgets::childRemoved(QWidget* parent, QObject* child)
{
    // For its address only: it isn't a widget any more
    auto* widget = reinterpret_cast<QWidget*>(child);
    m_unpainted.remove(widget);
    if (m_kept.remove(widget)) {
        m_wake();
    } else if (parent != m_host && !parent->isAncestorOf(m_host)) {
        event(parent, QEvent::ChildRemoved);
    }
}

void CanvasWidgets::canvasHidden()
{
    const QHash<QWidget*, QPointer<QWidget>> unpainted = std::exchange(m_unpainted, {});
    for (const QPointer<QWidget>& widget : unpainted) {
        if (widget) {
            widget->update();
        }
    }
    m_kept.clear();
    m_layers.clear();
}

void CanvasWidgets::changed(QWidget* widget)
{
    for (CanvasWidgets* canvas : Watcher::instance().canvases()) {
        const auto it = canvas->m_kept.find(widget);
        if (it != canvas->m_kept.end() && canvas->showsAllOf(widget)) {
            it->dirty = true;
            canvas->m_unpainted.insert(widget, widget);
            canvas->m_wake();
            return;
        }
    }
    widget->update();
}
