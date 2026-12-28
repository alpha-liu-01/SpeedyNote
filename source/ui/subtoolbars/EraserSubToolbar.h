#ifndef ERASERSUBTOOLBAR_H
#define ERASERSUBTOOLBAR_H

#include "SubToolbar.h"

class IconPresetButton;

/// What the eraser does, as four buttons side by side, and its sizes. The whole-
/// stroke and the partial eraser have sizes of their own; the lassos have none.
class EraserSubToolbar : public SubToolbar {
    Q_OBJECT

public:
    explicit EraserSubToolbar(QWidget* parent = nullptr);
    void setDarkMode(bool darkMode) override;

protected:
    void refresh() override;

private:
    static constexpr int MODES = 4;

    IconPresetButton* m_modeButtons[MODES] = {};
    QFrame* m_sizeSeparator = nullptr;
};

#endif // ERASERSUBTOOLBAR_H
