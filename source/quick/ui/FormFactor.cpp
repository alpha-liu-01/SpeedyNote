// ============================================================================
// FormFactor - Implementation
// ============================================================================

#include "FormFactor.h"

#include "../../app/Settings.h"
#include "../../platform/PlatformServices.h"

#include <QGuiApplication>
#include <QInputMethod>
#include <QKeyEvent>
#include <QQuickWindow>
#include <QTimer>

FormFactor::FormFactor(QObject* parent)
    : QObject(parent)
{
    Settings::instance().onChange(Option::layout, this, [this] { look(); });
    Settings::instance().onChange(Option::hand, this, [this] { emit changed(); });
    const QInputMethod* keyboard = QGuiApplication::inputMethod();
    connect(keyboard, &QInputMethod::visibleChanged, this, &FormFactor::lookAtKeyboard);
    connect(keyboard, &QInputMethod::keyboardRectangleChanged, this, &FormFactor::lookAtKeyboard);
}

void FormFactor::follow(QQuickWindow* window)
{
    m_window = window;
    connect(window, &QWindow::widthChanged, this, &FormFactor::look);
    connect(window, &QWindow::heightChanged, this, &FormFactor::look);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    connect(window, &QWindow::safeAreaMarginsChanged, this, &FormFactor::look);
#endif
    window->installEventFilter(this);
    look();
}

void FormFactor::setKeys(bool on)
{
    if (m_keys != on) {
        m_keys = on;
        emit keysChanged();
    }
}

bool FormFactor::eventFilter(QObject*, QEvent* event)
{
    switch (event->type()) {
    case QEvent::KeyPress:
        if (const int key = static_cast<const QKeyEvent*>(event)->key(); key == Qt::Key_Tab || key == Qt::Key_Backtab) {
            setKeys(true);
        }
        break;
    case QEvent::MouseButtonPress:
    case QEvent::TabletPress:
    case QEvent::TouchBegin:
        setKeys(false);
        break;
    default:
        break;
    }
    return false;
}

QString FormFactor::side() const
{
    return Settings::get(Option::hand) == QLatin1String("left") ? QStringLiteral("right") : QStringLiteral("left");
}

void FormFactor::look()
{
    if (!m_window) {
        return;
    }
    const QSizeF size = m_window->size();
    const QMargins insets = PlatformServices::instance().safeArea(m_window);
    const bool narrow = size.width() < kNarrow;
    // Some systems make the window lower for their keyboard. It is no phone because of that.
    const bool typing = QGuiApplication::inputMethod()->isVisible() && size.width() == m_size.width();
    const bool low = size.height() < kLow && !(typing && !m_low);
    const QString layout = narrow ? QStringLiteral("phone")
                           : low  ? QStringLiteral("pens")
                           : Settings::get(Option::layout) == QLatin1String("pens") ? QStringLiteral("pens")
                                                                                   : QStringLiteral("tray");
    const bool roomy = isRoomy();
    const bool same = narrow == m_narrow && low == m_low && layout == m_layout && insets == m_insets;
    m_size = size;
    m_insets = insets;
    m_narrow = narrow;
    m_low = low;
    m_layout = layout;
    if (!same || roomy != isRoomy()) {
        emit changed();
    }
}

void FormFactor::lookAtKeyboard()
{
    const QInputMethod* method = QGuiApplication::inputMethod();
    int now = 0;
    if (m_window && method->isVisible()) {
        // Android says how high it is in pixels of the screen
        const qreal scale = QGuiApplication::platformName() == QLatin1String("android") ? m_window->devicePixelRatio() : 1.0;
        now = qMax(0, qRound(method->keyboardRectangle().height() / scale) - m_insets.bottom());
    }
    setKeyboard(now);
    if (!method->isVisible()) {
        // The window may be as low as it is for another reason. It gets its size back a little later.
        QTimer::singleShot(300, this, &FormFactor::look);
    }
}

void FormFactor::setKeyboard(int height)
{
    if (m_keyboard != height) {
        m_keyboard = height;
        emit keyboardChanged();
    }
}
