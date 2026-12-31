// ============================================================================
// QuickWindow - Implementation
// ============================================================================

#include "QuickWindow.h"

#include "QuickFrames.h"
#include "../platform/PlatformServices.h"

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QPainter>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRasterWindow>

#include <QTimer>

#include <QtQuick/private/qquickdeliveryagent_p_p.h>
#include <QtQuick/private/qquickitem_p.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qwindowsysteminterface.h>

/// The plain window on Wayland.
class QuickWindow::Frame final : public QRasterWindow {
public:
    explicit Frame(QQuickWindow* content)
        : m_content(content)
    {
        QSurfaceFormat plain = format();
        plain.setAlphaBufferSize(0);
        setFormat(plain);
        content->setParent(this);
        connect(content, &QWindow::focusObjectChanged, this, &QWindow::focusObjectChanged);
    }

    QObject* focusObject() const override { return m_content->focusObject(); }

protected:
    bool event(QEvent* event) override
    {
        switch (event->type()) {
            case QEvent::KeyPress:
            case QEvent::KeyRelease:
            case QEvent::FocusOut:
                return QCoreApplication::sendEvent(m_content, event);
            case QEvent::Close:
                // The content may refuse
                QCoreApplication::sendEvent(m_content, event);
                return event->isAccepted() ? QRasterWindow::event(event) : true;
            case QEvent::FocusIn: {
                // Qt lets the content have it only if its own window is the focus window. Not with
                // setFocus(): before 6.12 that does nothing once the item is marked.
                QQuickItemPrivate* all = QQuickItemPrivate::get(m_content->contentItem());
                all->focus = true;
                if (!all->activeFocus) {
                    all->deliveryAgentPrivate()->setFocusInScope(nullptr, m_content->contentItem(),
                                                                 static_cast<QFocusEvent*>(event)->reason());
                }
                return true;
            }
            default:
                return QRasterWindow::event(event);
        }
    }
    void resizeEvent(QResizeEvent* event) override
    {
        m_content->setGeometry(QRect(QPoint(), size()));
        QRasterWindow::resizeEvent(event);
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter(this).fillRect(QRect(QPoint(), size()), m_content->color());
    }

private:
    QQuickWindow* m_content;
};

QuickWindow::QuickWindow(QObject* parent)
    : QObject(parent)
{
    QuickFrames::prepareApp();
    m_content = new QQuickWindow;
    m_content->setFlags(m_content->flags() | PlatformServices::instance().windowFlags());
    QuickFrames::prepareWindow(m_content);
    QuickFrames::of(m_content);
    if (QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        m_frame = new Frame(m_content);
    }
    connect(m_content->contentItem(), &QQuickItem::widthChanged, this, &QuickWindow::fit);
    connect(m_content->contentItem(), &QQuickItem::heightChanged, this, &QuickWindow::fit);
    if (QGuiApplication::platformName() == QLatin1String("android")) {
        m_content->installEventFilter(this);
    }
}

QuickWindow::~QuickWindow()
{
    if (m_frame) {
        disconnect(m_content, nullptr, m_frame, nullptr);
        m_content->setParent(static_cast<QWindow*>(nullptr));
    }
    delete m_content;
    delete m_frame;
}

QWindow* QuickWindow::frame() const
{
    return m_frame ? static_cast<QWindow*>(m_frame) : m_content;
}

void QuickWindow::setItem(QQuickItem* item, std::function<qreal(const QSizeF&)> below)
{
    m_item = item;
    m_below = std::move(below);
    item->setParentItem(m_content->contentItem());
    fit();
}

/// Another density and another size may come in any order (DeX, a window that goes to another display).
/// Qt works out the size with the density of that moment, and leaves it at that.
bool QuickWindow::eventFilter(QObject* watched, QEvent* event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if (event->type() == QEvent::DevicePixelRatioChange) {
        QTimer::singleShot(0, this, [this] {
            if (m_content && m_content->handle()) {
                QWindowSystemInterface::handleGeometryChange(m_content, m_content->handle()->geometry());
            }
        });
    }
#endif
    return QObject::eventFilter(watched, event);
}

void QuickWindow::fit()
{
    if (m_item) {
        const QSizeF size = m_content->contentItem()->size();
        m_item->setSize(size + QSizeF(0, m_below ? m_below(size) : 0));
    }
}

void QuickWindow::show()
{
    if (m_frame) {
        m_content->setGeometry(QRect(QPoint(), m_frame->size()));
        m_content->show();
    }
    frame()->show();
    frame()->requestActivate();
}

void QuickWindow::showFullScreen()
{
    if (m_frame) {
        m_content->setGeometry(QRect(QPoint(), m_frame->size()));
        m_content->show();
    }
    frame()->showFullScreen();
    frame()->requestActivate();
}

void QuickWindow::hide()
{
    frame()->hide();
    m_content->hide();
}
