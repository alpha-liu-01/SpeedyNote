#include "NavigationBar.h"
#include <QHBoxLayout>
#include <QEvent>
#include <QGridLayout>
#include <QPalette>
#include "Toolbar.h"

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
    setFixedHeight(44);
    m_layout = new QGridLayout(this);
    m_layout->setContentsMargins(4, 0, 4, 0);
    m_layout->setSpacing(0);
    m_layout->setColumnStretch(1, 1);

    m_leftControls = new QWidget(this);
    m_rightControls = new QWidget(this);
    auto* left = new QHBoxLayout(m_leftControls);
    auto* right = new QHBoxLayout(m_rightControls);
    for (auto* buttons : {left, right}) {
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(4);
    }
    m_layout->addWidget(m_leftControls, 0, 0, Qt::AlignVCenter);
    m_layout->addWidget(m_rightControls, 0, 2, Qt::AlignVCenter);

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
    m_layout->addWidget(m_toolbar, 0, 1);
    m_stacked = false;
    setFixedHeight(44);
    reflowToolbar();
}

QSize NavigationBar::minimumSizeHint() const
{
    const int buttons = m_leftControls && m_rightControls
        ? m_leftControls->minimumSizeHint().width() + m_rightControls->minimumSizeHint().width() : 0;
    const int tools = m_toolbar ? m_toolbar->minimumSizeHint().width() : 0;
    return QSize(qMax(buttons, tools) + 8, height());
}

bool NavigationBar::event(QEvent* event)
{
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)
        reflowToolbar();
    return handled;
}

void NavigationBar::reflowToolbar()
{
    if (!m_toolbar) return;
    const int buttons = m_leftControls->sizeHint().width() + m_rightControls->sizeHint().width();
    const bool stacked = width() - 8 < buttons + m_toolbar->minimumSizeHint().width();
    if (stacked == m_stacked) return;
    m_stacked = stacked;
    m_layout->removeWidget(m_toolbar);
    if (m_stacked) m_layout->addWidget(m_toolbar, 1, 0, 1, 3);
    else m_layout->addWidget(m_toolbar, 0, 1);
    setFixedHeight(m_stacked ? 88 : 44);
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

