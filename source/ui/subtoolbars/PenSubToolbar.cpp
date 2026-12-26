#include "PenSubToolbar.h"

PenSubToolbar::PenSubToolbar(QWidget* parent)
    : SubToolbar(parent)
{
    addColorButtons(Kit::Pen, tr("Color preset %1 (click to select, click again to edit)"), tr("Select Pen Color"));
    addSeparator();
    addWidthButtons(Kit::Pen, tr("Thickness preset %1 (click to select, click again to edit)"),
                    tr("Edit Pen Thickness"));
    refresh();
}
