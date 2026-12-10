#ifndef ACTIONBARBUTTON_H
#define ACTIONBARBUTTON_H

#include <QWidget>
#include <QIcon>

/**
 * @brief A round button widget for action bars.
 * 
 * Similar to SubToolbarToggle but simpler - a click button (not toggle)
 * with enabled/disabled state support.
 * 
 * Visual states:
 * - Normal: Neutral gray background
 * - Hovered: Slightly lighter
 * - Pressed: Darker
 * - Disabled: Grayed out, no hover effects
 * 
 * Size: 36×36 logical pixels, fully round
 * 
 * Supports dark/light mode icon switching via setDarkMode().
 *
 * Consumes the pointer events it handles - mouse and stylus alike, and even
 * while disabled - instead of letting them propagate. That makes it safe to
 * parent directly to DocumentViewport, which would otherwise run a leaked
 * press as a canvas gesture.
 */
class ActionBarButton : public QWidget {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ isEnabled WRITE setEnabled)

public:
    /// Fixed side length in logical pixels. Public so callers that must
    /// reserve space for a button before creating it agree with sizeHint().
    static constexpr int BUTTON_SIZE = 36;

    explicit ActionBarButton(QWidget* parent = nullptr);
    
    /**
     * @brief Set the button icon directly (no dark mode switching).
     * @param icon The icon to display.
     */
    void setIcon(const QIcon& icon);
    
    /**
     * @brief Get the button icon.
     */
    QIcon icon() const;
    
    /**
     * @brief Set the icon by base name (enables dark mode switching).
     * @param baseName The icon base name (e.g., "copy" loads copy.png or copy_reversed.png)
     */
    void setIconName(const QString& baseName);

    /// Use a different themed icon for each checked state.
    void setToggleIconNames(const QString& uncheckedBaseName, const QString& checkedBaseName);
    
    /**
     * @brief Set text to display instead of an icon.
     * @param text The text to display (e.g., "1", "A"). 
     *             Clears the icon if set. Use an empty string to clear.
     */
    void setText(const QString& text);
    
    /**
     * @brief Get the current text.
     */
    QString text() const;
    
    /**
     * @brief Set dark mode and update icon accordingly.
     * @param darkMode True for dark mode, false for light mode.
     */
    void setDarkMode(bool darkMode);
    
    /**
     * @brief Make the button toggleable (checked/unchecked visual state).
     * @param checkable True to enable toggle behavior.
     */
    void setCheckable(bool checkable);
    
    /**
     * @brief Set the checked state (only meaningful if checkable).
     * @param checked True for checked, false for unchecked.
     */
    void setChecked(bool checked);
    
    /**
     * @brief Get the checked state.
     */
    bool isChecked() const;
    
    /**
     * @brief Check if the button is currently enabled.
     */
    bool isEnabled() const;
    
    /**
     * @brief Set the enabled state.
     * @param enabled True for enabled, false for disabled.
     */
    void setEnabled(bool enabled);
    
    /**
     * @brief Get the recommended size for this widget.
     */
    QSize sizeHint() const override;
    
    /**
     * @brief Get the minimum size for this widget.
     */
    QSize minimumSizeHint() const override;

signals:
    /**
     * @brief Emitted when the button is clicked (only when enabled).
     */
    void clicked();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    void enterEvent(QEnterEvent* event) override;
#else
    void enterEvent(QEvent* event) override;
#endif
    void leaveEvent(QEvent* event) override;

private:
    /**
     * @brief Get the background color based on state.
     */
    QColor backgroundColor() const;
    
    /**
     * @brief Update the icon based on current dark mode setting.
     */
    void updateIcon();

    QIcon m_icon;
    QString m_iconBaseName;
    QString m_checkedIconBaseName;
    QString m_text;         ///< Text to display instead of icon
    bool m_darkMode = false;
    bool m_enabled = true;
    bool m_checkable = false;
    bool m_checked = false;
    bool m_pressed = false;
    bool m_hovered = false;
    
    static constexpr int ICON_SIZE = 20;
};

#endif // ACTIONBARBUTTON_H

