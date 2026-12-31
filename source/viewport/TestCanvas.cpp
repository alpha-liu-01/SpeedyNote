// ============================================================================
// TestCanvas - Implementation
// ============================================================================

#include "TestCanvas.h"

#include "../core/DocumentViewport.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QHideEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTabletEvent>
#include <QTextDocument>
#include <QWheelEvent>

// ============================================================================
// TestWords
// ============================================================================

void TestWords::open(const StyledText& text, const TextBase& base, const Place& place, bool plain)
{
    m_text = m_before = text;
    m_base = base;
    m_place = place;
    m_plain = plain;
    m_open = true;
}

qreal TestWords::height() const
{
    QTextDocument document;
    m_text.fill(document, m_base);
    document.setTextWidth(m_place.size.width() - 2.0 * m_place.padding);
    if (m_base.lines > 0.0) {
        return StyledText::putOnLines(document, m_base).height;
    }
    return qCeil(document.size().height() + 2.0 * m_place.padding);
}

void TestWords::type(const StyledText& text)
{
    m_before = m_text;
    m_text = text;
    onChanged();
}

void TestWords::type(const QString& text) { type(StyledText::fromPlain(text)); }

// ============================================================================
// TestCanvas
// ============================================================================

TestCanvas::TestCanvas(QWidget* parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setAttribute(Qt::WA_TabletTracking);
    setAttribute(Qt::WA_AcceptTouchEvents);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_NoSystemBackground);
    m_viewport = std::make_unique<DocumentViewport>(*this, this);
}

TestCanvas::~TestCanvas() = default;

TestCanvas* TestCanvas::of(const DocumentViewport* viewport)
{
    return viewport ? dynamic_cast<TestCanvas*>(&viewport->host()) : nullptr;
}

bool TestCanvas::canvasWindowActive() const
{
    return QApplication::activeWindow() == window() && !QApplication::activeModalWidget()
        && !QApplication::activePopupWidget();
}

void TestCanvas::paintInto(QPaintDevice* device)
{
    // Not paint() itself: a widget and a picture don't have quite the same number of
    // dots per inch, and text would move by a fraction of a pixel.
    render(device, QPoint(), QRegion(), QWidget::DrawWindowBackground);
}

void TestCanvas::setCanvasColor(const QColor& color)
{
    QPalette colors = palette();
    colors.setColor(QPalette::Window, color);
    setPalette(colors);
}

void TestCanvas::paintEvent(QPaintEvent* event) { m_viewport->paint(this, event->rect()); }

// ----- What happens to it -----
// QWidget comes second, except where it gets what the canvas doesn't want.

bool TestCanvas::event(QEvent* event)
{
    switch (event->type()) {
    case QEvent::FocusIn:
    case QEvent::ScreenChangeInternal:
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    case QEvent::DevicePixelRatioChange:
#endif
    case QEvent::TabletEnterProximity:
    case QEvent::TabletLeaveProximity:
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel:
    case QEvent::NativeGesture:
        if (m_viewport && m_viewport->hostEvent(event)) {
            return true;
        }
        break;
    default:
        break;
    }
    return QWidget::event(event);
}

void TestCanvas::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    m_viewport->hostEvent(event);
}

void TestCanvas::showEvent(QShowEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::showEvent(event);
}

void TestCanvas::hideEvent(QHideEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::hideEvent(event);
}

void TestCanvas::focusOutEvent(QFocusEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::focusOutEvent(event);
}

void TestCanvas::enterEvent(QEnterEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::enterEvent(event);
}

void TestCanvas::leaveEvent(QEvent* event)
{
    m_viewport->hostEvent(event);
    QWidget::leaveEvent(event);
}

void TestCanvas::contextMenuEvent(QContextMenuEvent* event)
{
    if (!m_viewport->hostEvent(event)) {
        QWidget::contextMenuEvent(event);
    }
}

void TestCanvas::keyPressEvent(QKeyEvent* event)
{
    if (!m_viewport->hostEvent(event)) {
        QWidget::keyPressEvent(event);
    }
}

void TestCanvas::keyReleaseEvent(QKeyEvent* event)
{
    if (!m_viewport->hostEvent(event)) {
        QWidget::keyReleaseEvent(event);
    }
}

void TestCanvas::mousePressEvent(QMouseEvent* event) { m_viewport->hostEvent(event); }
void TestCanvas::mouseMoveEvent(QMouseEvent* event) { m_viewport->hostEvent(event); }
void TestCanvas::mouseReleaseEvent(QMouseEvent* event) { m_viewport->hostEvent(event); }
void TestCanvas::tabletEvent(QTabletEvent* event) { m_viewport->hostEvent(event); }
void TestCanvas::wheelEvent(QWheelEvent* event) { m_viewport->hostEvent(event); }
void TestCanvas::dragEnterEvent(QDragEnterEvent* event) { m_viewport->hostEvent(event); }
void TestCanvas::dragMoveEvent(QDragMoveEvent* event) { m_viewport->hostEvent(event); }
void TestCanvas::dragLeaveEvent(QDragLeaveEvent* event) { m_viewport->hostEvent(event); }
void TestCanvas::dropEvent(QDropEvent* event) { m_viewport->hostEvent(event); }
