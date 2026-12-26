#ifndef SUBTOOLBAR_H
#define SUBTOOLBAR_H

#include "../../app/ToolState.h"

#include <QHBoxLayout>
#include <QPointer>
#include <QWidget>

class ColorPresetButton;
class QFrame;
class ThicknessPresetButton;

/**
 * @brief Base class for the subtoolbars.
 *
 * Subtoolbars provide tool-specific option buttons (color presets,
 * thickness presets, toggles, etc.) arranged horizontally and embedded
 * inline within an ExpandableToolButton on the main Toolbar.
 *
 * They keep nothing themselves. The presets are ToolState's, and which of them
 * is picked is up to the ToolChoice of the view in use: a click changes those,
 * and refresh() shows what they have become, whoever changed them.
 */
class SubToolbar : public QWidget {
    Q_OBJECT

public:
    explicit SubToolbar(QWidget* parent = nullptr);
    virtual ~SubToolbar() = default;

    /// The view in use. Without one, picks are kept for the next view.
    void setChoice(ToolChoice* choice);

    /**
     * @brief Set dark mode and update all button icons accordingly.
     *
     * Subclasses should override this to propagate dark mode to their buttons.
     */
    virtual void setDarkMode(bool darkMode);

signals:
    /**
     * @brief Emitted when the subtoolbar's content size changes.
     *
     * The ExpandableToolButton connects to this signal to update its
     * geometry when widgets are shown/hidden (e.g., ObjectSelect LinkObject controls).
     */
    void contentSizeChanged();

protected:
    static constexpr int PRESETS = 3;  ///< Buttons of a kind, however long the lists are

    ToolChoice& choice() const { return *m_choice; }

    /// Shows what the tools are like now.
    virtual void refresh();

    /// Buttons for a kit's colors. Clicking the picked one again edits it.
    /// @param tip has %1 for the number of the button
    void addColorButtons(Kit kit, const QString& tip, const QString& dialogTitle);
    void addWidthButtons(Kit kit, const QString& tip, const QString& dialogTitle);
    /// The width buttons show another kit's from now on.
    void setWidthKit(Kit kit) { m_widthKit = kit; }
    void setWidthsVisible(bool visible);

    /**
     * @brief Add a vertical separator line between button groups.
     * @return Pointer to the created separator (so callers can show/hide it).
     */
    QFrame* addSeparator();

    /**
     * @brief Add a widget to the subtoolbar layout.
     */
    void addWidget(QWidget* widget);

    /**
     * @brief Add a stretch to the layout.
     */
    void addStretch();

    /**
     * @brief Check if the application is in dark mode.
     */
    bool isDarkMode() const;

    /**
     * @brief The main horizontal layout for button arrangement.
     */
    QHBoxLayout* m_layout = nullptr;

    static constexpr int PADDING_LEFT = 2;
    static constexpr int PADDING_RIGHT = 6;
    static constexpr int SEPARATOR_HEIGHT = 20;

private:
    void editColor(int index, const QString& dialogTitle);
    void editWidth(int index, const QString& dialogTitle);

    ToolChoice* m_own = nullptr;  ///< While there is no view
    QPointer<ToolChoice> m_choice;
    QMetaObject::Connection m_choiceChanged;

    ColorPresetButton* m_colorButtons[PRESETS] = {};
    ThicknessPresetButton* m_widthButtons[PRESETS] = {};
    bool m_widthsVisible = true;
    Kit m_colorKit = Kit::Pen;
    Kit m_widthKit = Kit::Pen;
};

#endif // SUBTOOLBAR_H
