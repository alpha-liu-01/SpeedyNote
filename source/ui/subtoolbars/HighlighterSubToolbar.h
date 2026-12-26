#ifndef HIGHLIGHTERSUBTOOLBAR_H
#define HIGHLIGHTERSUBTOOLBAR_H

#include "SubToolbar.h"

class ModeToggleButton;
class QAction;
class QMenu;
class QToolButton;

/// The highlighter's colors, which the marker shares; whether it highlights or
/// only selects; what a highlight looks like; and where it finds text.
class HighlighterSubToolbar : public SubToolbar {
    Q_OBJECT

public:
    explicit HighlighterSubToolbar(QWidget* parent = nullptr);

    void setDarkMode(bool darkMode) override;

protected:
    void refresh() override;

private:
    static constexpr int STYLES = 4;  ///< HighlightStyle's values

    void applyStyling();  ///< Icons and colors for dark or light; slow, so not in refresh()

    ModeToggleButton* m_highlightToggle = nullptr;
    QToolButton* m_styleButton = nullptr;
    QMenu* m_styleMenu = nullptr;
    QAction* m_styleActions[STYLES] = {};  ///< By HighlightStyle; None has no entry
    ModeToggleButton* m_sourceToggle = nullptr;
};

#endif // HIGHLIGHTERSUBTOOLBAR_H
