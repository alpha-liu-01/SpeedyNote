#include "EraserSubToolbar.h"
#include "../widgets/IconPresetButton.h"

#include <QFrame>

EraserSubToolbar::EraserSubToolbar(QWidget* parent)
    : SubToolbar(parent)
{
    static const char* const kModeIcons[MODES] = {
        "eraser", "eraser_partial", "rope", "rope_partial"
    };
    const QString modeTips[MODES] = {
        tr("Whole-stroke eraser - touching a stroke removes all of it"),
        tr("Partial eraser - removes only the part you touch"),
        tr("Lasso eraser - draw a region to remove every stroke inside it"),
        tr("Partial lasso eraser - draw a region to cut strokes at its edge")
    };
    for (int i = 0; i < MODES; ++i) {
        m_modeButtons[i] = new IconPresetButton(this);
        m_modeButtons[i]->setDarkMode(isDarkMode());
        m_modeButtons[i]->setIconName(QString::fromLatin1(kModeIcons[i]));
        m_modeButtons[i]->setToolTip(modeTips[i]);
        addWidget(m_modeButtons[i]);
        connect(m_modeButtons[i], &IconPresetButton::clicked, this,
                [i] { ToolState::instance().setEraserMode(EraserMode(i)); });
    }

    m_sizeSeparator = addSeparator();
    addWidthButtons(Kit::WholeEraser, tr("Eraser size preset %1 (click to select, click again to edit)"),
                    tr("Edit Eraser Size"));
    refresh();
}

void EraserSubToolbar::setDarkMode(bool darkMode)
{
    SubToolbar::setDarkMode(darkMode);
    for (IconPresetButton* button : m_modeButtons) {
        button->setDarkMode(darkMode);
    }
}

void EraserSubToolbar::refresh()
{
    const EraserMode mode = ToolState::instance().eraserMode();
    for (int i = 0; i < MODES; ++i) {
        if (m_modeButtons[i]) {
            m_modeButtons[i]->setSelected(i == int(mode));
        }
    }
    const std::optional<Kit> kit = ToolState::kitFor(ToolType::Eraser, mode);
    if (kit) {
        setWidthKit(*kit);
    }
    setWidthsVisible(kit.has_value());
    if (m_sizeSeparator) {
        m_sizeSeparator->setVisible(kit.has_value());
    }
    SubToolbar::refresh();
}
