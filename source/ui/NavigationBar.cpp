#include "NavigationBar.h"
#include <QHBoxLayout>
#include <QEvent>
#include <QGridLayout>
#include <QPalette>
#include "Toolbar.h"
#ifdef Q_OS_WIN
#include "../compat/qt_compat.h"
#include <QApplication>
#include <QMouseEvent>
#endif

NavigationBar::NavigationBar(QWidget *parent)
    : QWidget(parent)
{
    setupUi();
    connectSignals();
    // Note: Don't call updateTheme() here - MainWindow::loadThemeSettings() 
    // will call it after loading user preferences to avoid double initialization
}

void NavigationBar::setupUi()
{
#ifdef Q_OS_WIN
    // Accept the finger gesture before Qt turns it into a mouse press on a
    // tool button or a horizontal scroll. Short taps still go to the control.
    setAttribute(Qt::WA_AcceptTouchEvents);
#endif
    setFixedHeight(44);
    m_layout = new QGridLayout(this);
    m_layout->setContentsMargins(4, 0, 4, 0);
    m_layout->setSpacing(0);
    m_layout->setColumnStretch(2, 1);

    m_leftControls = new QWidget(this);
    m_rightControls = new QWidget(this);
    auto* left = new QHBoxLayout(m_leftControls);
    auto* right = new QHBoxLayout(m_rightControls);
    for (auto* buttons : {left, right}) {
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(4);
    }
    m_layout->addWidget(m_leftControls, 0, 1, Qt::AlignVCenter);
    m_layout->addWidget(m_rightControls, 0, 3, Qt::AlignVCenter);

    // === Left side buttons ===
    m_launcherButton = new ActionButton(this);
    m_launcherButton->setThemedIcon("left_arrow");  // Back to launcher/recent
    m_launcherButton->setToolTip(tr("Back to Launcher"));
    left->addWidget(m_launcherButton);
    
    m_leftSidebarButton = new ToggleButton(this);
    m_leftSidebarButton->setThemedIcon("leftsidebar");
    m_leftSidebarButton->setToolTip(tr("Toggle Left Sidebar"));
    left->addWidget(m_leftSidebarButton);
    
    m_saveButton = new ActionButton(this);
    m_saveButton->setThemedIcon("save");
    m_saveButton->setToolTip(tr("Save (Ctrl+S)"));
    left->addWidget(m_saveButton);
    
    m_addButton = new ActionButton(this);
    m_addButton->setThemedIcon("plus");
    m_addButton->setToolTip(tr("New Document"));
    left->addWidget(m_addButton);
    
    m_tabsButton = new ActionButton(this);
    m_tabsButton->setThemedIcon("tabs");
    m_tabsButton->setToolTip(tr("Click to toggle tab bar"));
    left->addWidget(m_tabsButton);

    // === Right side buttons ===
    m_fullscreenButton = new ToggleButton(this);
    m_fullscreenButton->setThemedIcon("fullscreen");
    m_fullscreenButton->setToolTip(tr("Toggle Fullscreen"));
    right->addWidget(m_fullscreenButton);
    
    m_shareButton = new ActionButton(this);
    m_shareButton->setThemedIcon("export");
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    m_shareButton->setToolTip(tr("Share Notebook"));
#else
    m_shareButton->setToolTip(tr("Export Notebook"));
#endif
    right->addWidget(m_shareButton);
    
    m_rightSidebarButton = new ToggleButton(this);
    m_rightSidebarButton->setThemedIcon("rightsidebar");
    m_rightSidebarButton->setToolTip(tr("Toggle Markdown Notes"));
    right->addWidget(m_rightSidebarButton);
    
    m_menuButton = new ActionButton(this);
    m_menuButton->setThemedIcon("menu");
    m_menuButton->setToolTip(tr("Menu"));
    right->addWidget(m_menuButton);
}

void NavigationBar::connectSignals()
{
    // Left side
    connect(m_launcherButton, &QPushButton::clicked, 
            this, &NavigationBar::launcherClicked);
    connect(m_leftSidebarButton, &QPushButton::toggled,
            this, &NavigationBar::leftSidebarToggled);
    connect(m_saveButton, &QPushButton::clicked,
            this, &NavigationBar::saveClicked);
    connect(m_addButton, &QPushButton::clicked,
            this, &NavigationBar::addClicked);
    
    // Center
    connect(m_tabsButton, &QPushButton::clicked,
            this, &NavigationBar::tabsClicked);
    
    // Right side
    connect(m_fullscreenButton, &QPushButton::toggled,
            this, &NavigationBar::fullscreenToggled);
    connect(m_shareButton, &QPushButton::clicked,
            this, &NavigationBar::shareClicked);
    connect(m_rightSidebarButton, &QPushButton::toggled,
            this, &NavigationBar::rightSidebarToggled);
    connect(m_menuButton, &QPushButton::clicked,
            this, &NavigationBar::menuRequested);
}

void NavigationBar::setToolbar(Toolbar* toolbar)
{
    if (m_toolbar == toolbar || !toolbar) return;
    if (m_toolbar) m_layout->removeWidget(m_toolbar);
    m_toolbar = toolbar;
    // The grid can use a second row on a narrow window. Don't let the
    // minimum width of its current arrangement prevent that resize.
    m_toolbar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_layout->addWidget(m_toolbar, 0, 2);
    m_stacked = false;
    setFixedHeight(44 + m_captionTop);
    reflowToolbar();
}

void NavigationBar::setSystemCaptionInsets(int left, int right, int top)
{
    m_captionTop = top;
    m_layout->setContentsMargins(4, top, 4, 0);
    m_layout->setColumnMinimumWidth(0, left);
    m_layout->setColumnMinimumWidth(4, right);
    reflowToolbar();
    setFixedHeight((m_stacked ? 88 : 44) + m_captionTop);
    updateGeometry();
}

QSize NavigationBar::minimumSizeHint() const
{
    const int buttons = m_leftControls && m_rightControls
        ? m_leftControls->minimumSizeHint().width() + m_rightControls->minimumSizeHint().width() : 0;
    const int tools = m_toolbar ? m_toolbar->minimumSizeHint().width() : 0;
    const int caption = m_layout ? m_layout->columnMinimumWidth(0) + m_layout->columnMinimumWidth(4) : 0;
    return QSize(qMax(buttons + caption, tools) + 8, height());
}

#ifdef Q_OS_WIN
bool NavigationBar::isWindowTouchDragArea(const QPoint& global) const
{
    const auto* top = window();
    if (!isVisible() || top == this || top->isFullScreen()) return false;
    const QPoint local = mapFromGlobal(global);
    // The native top border and the caption buttons keep their Windows behavior.
    return rect().contains(local) && local.y() >= m_captionTop
        && (local.y() >= m_captionTop + 44 || local.x() < width() - m_layout->columnMinimumWidth(4));
}

void NavigationBar::clearWindowTouch()
{
    m_windowTouchId = -1;
    m_touchTarget.clear();
    m_windowTouchDragging = false;
    m_windowTouchCancelled = false;
}

bool NavigationBar::handleWindowTouch(QTouchEvent* event)
{
    const auto points = SN_TOUCH_POINTS(event);
    const auto globalPos = [](const SN_TouchPoint& point) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        return point.globalPosition();
#else
        return point.screenPos();
#endif
    };
    QWidget* top = window();
    if (event->type() == QEvent::TouchBegin) {
        if (m_windowTouchId >= 0) return true;
        if (points.size() != 1) return false;
        const auto& point = points.first();
        const QPointF pos = globalPos(point);
        const QPoint global = pos.toPoint();
        if (!isWindowTouchDragArea(global)) return false;
        m_windowTouchId = point.id();
        m_touchStart = pos;
        m_touchWindowOffset = pos - top->frameGeometry().topLeft();
        m_touchTarget = childAt(mapFromGlobal(global));
        return true;
    }
    if (m_windowTouchId < 0) return false;
    if (event->type() == QEvent::TouchCancel || top->isFullScreen()) {
        clearWindowTouch();
        return true;
    }
    if (points.size() > 1) m_windowTouchCancelled = true;
    const bool finished = event->type() == QEvent::TouchEnd;
    for (const auto& point : points) {
        if (point.id() != m_windowTouchId) continue;
        const QPointF pos = globalPos(point);
        const bool released = finished || point.state() == SN_TP_RELEASED;
        if (!m_windowTouchCancelled && !m_windowTouchDragging && !released
            && (pos - m_touchStart).manhattanLength() >= QApplication::startDragDistance()) {
            m_windowTouchDragging = true;
            if (top->isMaximized()) {
                // Restore under the finger, keeping the same relative grab point
                // instead of jumping to the old restored position.
                const qreal fraction = qBound<qreal>(0, m_touchWindowOffset.x() / qMax(1, top->frameGeometry().width()), 1);
                top->showNormal();
                m_touchWindowOffset.setX(fraction * top->frameGeometry().width());
            }
        }
        if (!m_windowTouchCancelled && m_windowTouchDragging) {
            // Move from the captured global offset, not from a widget-local
            // delta (the latter changes again every time the window moves).
            top->move((pos - m_touchWindowOffset).toPoint());
        }
        if (released) {
            if (!finished) {
                // Consume the rest of the sequence without moving or clicking.
                m_windowTouchCancelled = true;
                m_touchTarget.clear();
                return true;
            }
            const QPoint local = mapFromGlobal(pos.toPoint());
            const QPointer<QWidget> tap = m_touchTarget;
            const bool click = !m_windowTouchCancelled && !m_windowTouchDragging && tap
                && tap == childAt(local)
                && (pos - m_touchStart).manhattanLength() < QApplication::startDragDistance();
            clearWindowTouch();
            if (click) {
                // Includes custom preset widgets which act on a mouse release,
                // not just QAbstractButtons. Keep their normal press/release path.
                const QPointF inTarget = pos - tap->mapToGlobal(QPoint());
                const QPointF inWindow = pos - top->mapToGlobal(QPoint());
                QMouseEvent press(QEvent::MouseButtonPress, inTarget, inWindow, pos,
                                  Qt::LeftButton, Qt::LeftButton, event->modifiers());
                QApplication::sendEvent(tap, &press);
                if (tap) {
                    QMouseEvent release(QEvent::MouseButtonRelease, inTarget, inWindow, pos,
                                        Qt::LeftButton, Qt::NoButton, event->modifiers());
                    QApplication::sendEvent(tap, &release);
                }
            }
        }
        return true;
    }
    if (finished) clearWindowTouch();
    return true;
}
#endif

bool NavigationBar::event(QEvent* event)
{
#ifdef Q_OS_WIN
    switch (event->type()) {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel:
        if (handleWindowTouch(static_cast<QTouchEvent*>(event))) {
            event->accept();
            return true;
        }
        break;
    case QEvent::Hide:
        clearWindowTouch();
        break;
    default:
        break;
    }
#endif
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)
        reflowToolbar();
    return handled;
}

void NavigationBar::reflowToolbar()
{
    if (!m_toolbar) return;
    const int buttons = m_leftControls->sizeHint().width() + m_rightControls->sizeHint().width();
    const int caption = m_layout->columnMinimumWidth(0) + m_layout->columnMinimumWidth(4);
    const bool stacked = width() - 8 - caption < buttons + m_toolbar->minimumSizeHint().width();
    if (stacked == m_stacked) return;
    m_stacked = stacked;
    m_layout->removeWidget(m_toolbar);
    if (m_stacked) m_layout->addWidget(m_toolbar, 1, 0, 1, 5);
    else m_layout->addWidget(m_toolbar, 0, 2);
    setFixedHeight((m_stacked ? 88 : 44) + m_captionTop);
}

void NavigationBar::updateTheme(bool darkMode, const QColor &accentColor)
{
    m_darkMode = darkMode;
    m_accentColor = accentColor;
    
    // Clear any existing stylesheet that might interfere with palette
    setStyleSheet(QString());
    
    // Apply background color using palette ONLY (most reliable for custom widgets)
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, accentColor);
    setPalette(pal);
    
    // Apply button stylesheets (hover effects, sizing, etc.)
    ButtonStyles::applyToWidget(this, darkMode);
    
    // Update all button icons for theme
    m_launcherButton->setDarkMode(darkMode);
    m_leftSidebarButton->setDarkMode(darkMode);
    m_saveButton->setDarkMode(darkMode);
    m_addButton->setDarkMode(darkMode);
    m_fullscreenButton->setDarkMode(darkMode);
    m_shareButton->setDarkMode(darkMode);
    m_rightSidebarButton->setDarkMode(darkMode);
    m_menuButton->setDarkMode(darkMode);
    
    m_tabsButton->setDarkMode(darkMode);
}

void NavigationBar::setLeftSidebarChecked(bool checked)
{
    const QSignalBlocker blocker(m_leftSidebarButton);
    m_leftSidebarButton->setChecked(checked);
}

void NavigationBar::setRightSidebarChecked(bool checked)
{
    const QSignalBlocker blocker(m_rightSidebarButton);
    m_rightSidebarButton->setChecked(checked);
}

void NavigationBar::setFullscreenChecked(bool checked)
{
    const QSignalBlocker blocker(m_fullscreenButton);
    m_fullscreenButton->setChecked(checked);
}

