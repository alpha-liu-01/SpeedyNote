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
#include <QtGui/private/qhighdpiscaling_p.h>

namespace {
// The keyboard and the lower window come within this time, in ms, in any order
constexpr int kTogether = 1000;
// No keyboard is lower than this
constexpr int kLeastKeyboard = 100;
} // namespace

FormFactor::FormFactor(QObject* parent)
    : QObject(parent)
{
    Settings::instance().onChange(Option::layout, this, [this] { look(); });
    Settings::instance().onChange(Option::hand, this, [this] { emit changed(); });
    m_settle.setSingleShot(true);
    connect(&m_settle, &QTimer::timeout, this, [this] {
        // The window may be as low as it is for another reason
        m_whole = m_window ? QSizeF(m_window->size()) : QSizeF();
        m_below = 0;
        onBelow();
        lookAtCovered();
        look();
    });
    connect(qGuiApp, &QGuiApplication::focusObjectChanged, this, [this](QObject*) {
        if (QInputMethod::queryFocusObject(Qt::ImEnabled, {}).toBool()) {
            m_asked.start();
        }
    });
    const QInputMethod* keyboard = QGuiApplication::inputMethod();
    connect(keyboard, &QInputMethod::visibleChanged, this, &FormFactor::lookAtKeyboard);
    connect(keyboard, &QInputMethod::keyboardRectangleChanged, this, &FormFactor::lookAtKeyboard);
    connect(&PlatformServices::instance(), &PlatformServices::keyboardShown, this, [this](bool shown, const QRectF& where) {
        m_told = true;
        keyboardSays(shown, where);
    });
}

void FormFactor::follow(QQuickWindow* window)
{
    m_window = window;
    connect(window, &QWindow::widthChanged, this, &FormFactor::look);
    connect(window, &QWindow::heightChanged, this, &FormFactor::look);
    connect(window, &QWindow::heightChanged, this, &FormFactor::lookAtKeyboard);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    connect(window, &QWindow::safeAreaMarginsChanged, this, &FormFactor::look);
#endif
    window->installEventFilter(this);
    PlatformServices::instance().makesRoomForKeyboard();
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
    const QSizeF size = QSizeF(m_window->size()) + QSizeF(0, m_below);
    const QMargins insets = PlatformServices::instance().safeArea(m_window);
    const bool narrow = size.width() < kNarrow;
    // Some systems make the window lower for their keyboard. It is no phone because of that.
    const bool typing = m_shown && size.width() == m_size.width();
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
    if (m_told) {
        return;  // Qt doesn't know this keyboard
    }
    const QInputMethod* method = QGuiApplication::inputMethod();
    // Android and Wayland say it in their own pixels
    const QString system = QGuiApplication::platformName();
    const qreal scale = !m_window ? 1.0
                        : system == QLatin1String("android")          ? m_window->devicePixelRatio()
                        : system.startsWith(QLatin1String("wayland")) ? QHighDpiScaling::factor(m_window.data())
                                                                      : 1.0;
    const QRectF where = method->keyboardRectangle();
    keyboardSays(method->isVisible(), QRectF(where.topLeft() / scale, where.size() / scale));
}

void FormFactor::keyboardSays(bool shown, const QRectF& where)
{
    m_where = where;
    if (shown != m_shown) {
        m_shown = shown;
        if (shown) {
            m_came.start();
            m_settle.stop();
            if (m_window && m_lowered.isValid() && m_lowered.elapsed() < kTogether && m_before.width() == m_window->width()) {
                m_whole = m_before;  // the window was faster than the keyboard
            }
        } else {
            m_settle.start(300);  // the window gets its size back a little later
        }
        onBelow();
        look();
    }
    lookAtCovered();
}

int FormFactor::below(const QSizeF& window)
{
    const qreal less = m_whole.height() - window.height();
    if (window.width() != m_whole.width() || less <= 0) {
        m_whole = window;
        m_below = 0;
    } else if (m_below > 0 || (m_shown && less > kLeastKeyboard && m_came.elapsed() < kTogether)) {
        m_below = qRound(less);
    } else if (!m_shown && less > kLeastKeyboard && m_asked.isValid() && m_asked.elapsed() < kTogether) {
        m_below = qRound(less);  // it is on its way
        m_settle.start(kTogether);
    } else {
        m_before = m_whole;
        m_whole = window;
        m_lowered.start();
    }
    lookAtCovered();
    return m_below;
}

void FormFactor::lookAtCovered()
{
    int now = m_below;
    if (m_window && m_shown && !m_where.isEmpty()) {
        // Where the window has become lower for it, it is below, except for a rounded pixel
        const int covered = qRound(m_window->height() - m_where.top());
        now += covered > 2 ? covered : 0;
    }
    setKeyboard(qMax(0, now - m_insets.bottom()));
}

void FormFactor::setKeyboard(int height)
{
    if (m_keyboard != height) {
        m_keyboard = height;
        emit keyboardChanged();
    }
}
