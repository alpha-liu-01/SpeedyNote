#ifndef NAVIGATIONBAR_H
#define NAVIGATIONBAR_H

#include <QWidget>
#include <QColor>
#include <QPushButton>
#ifdef Q_OS_WIN
#include <QPointer>
class QTouchEvent;
#endif
#include "ToolbarButtons.h"

class QGridLayout;
class Toolbar;

/// The in-app title band: window actions surrounding the drawing toolbar.
class NavigationBar : public QWidget {
    Q_OBJECT

public:
    explicit NavigationBar(QWidget *parent = nullptr);
    
    void setToolbar(Toolbar* toolbar);
    void setSystemCaptionInsets(int left, int right, int top);
    QSize minimumSizeHint() const override;
#ifdef Q_OS_WIN
    bool isWindowTouchDragArea(const QPoint& global) const;
#endif

    /**
     * Update theme colors.
     * @param darkMode True for dark theme icons
     * @param accentColor Background color for the navigation bar
     */
    void updateTheme(bool darkMode, const QColor &accentColor);
    
    /**
     * Set left sidebar toggle state (for external sync).
     */
    void setLeftSidebarChecked(bool checked);
    
    /**
     * Set right sidebar toggle state (for external sync).
     */
    void setRightSidebarChecked(bool checked);
    
    /**
     * Set fullscreen toggle state (for external sync).
     */
    void setFullscreenChecked(bool checked);
    
    /**
     * Get the add button widget for positioning menus.
     * Phase P.4.3: Used to position the "New" dropdown menu.
     */
    QWidget* addButton() const { return m_addButton; }

signals:
    // Left side
    void launcherClicked();
    void leftSidebarToggled(bool checked);
    void saveClicked();
    void addClicked();  // Stubbed - will show menu in future
    
    // Center
    void tabsClicked();
    
    // Right side
    void fullscreenToggled(bool checked);
    void shareClicked();  // Opens the combined PDF/package export dialog
    void rightSidebarToggled(bool checked);  // Markdown notes
    void menuRequested();

protected:
    bool event(QEvent* event) override;

private:
    void setupUi();
    void connectSignals();
    void reflowToolbar();

#ifdef Q_OS_WIN
    bool handleWindowTouch(QTouchEvent* event);
    void clearWindowTouch();
    QPointer<QWidget> m_touchTarget;
    QPointF m_touchStart;
    QPointF m_touchWindowOffset;
    int m_windowTouchId = -1;
    bool m_windowTouchDragging = false;
    bool m_windowTouchCancelled = false;
#endif

    QGridLayout* m_layout = nullptr;
    QWidget* m_leftControls = nullptr;
    QWidget* m_rightControls = nullptr;
    Toolbar* m_toolbar = nullptr;
    bool m_stacked = false;
    int m_captionTop = 0;
    
    // Left buttons
    ActionButton *m_launcherButton;
    ToggleButton *m_leftSidebarButton;
    ActionButton *m_saveButton;
    ActionButton *m_addButton;
    
    ActionButton *m_tabsButton;
    
    // Right buttons
    ToggleButton *m_fullscreenButton;
    ActionButton *m_shareButton;
    ToggleButton *m_rightSidebarButton;
    ActionButton *m_menuButton;
    
    // State
    bool m_darkMode = false;
    QColor m_accentColor = QColor(0x31, 0x68, 0x82);  // #316882 default
};

#endif // NAVIGATIONBAR_H

