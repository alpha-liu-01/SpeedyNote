#include "LaserSubToolbar.h"

LaserSubToolbar::LaserSubToolbar(QWidget* parent)
    : SubToolbar(parent)
{
    addColorButtons(Kit::Laser, tr("Color preset %1 (click to select, click again to edit)"),
                    tr("Select Laser Pointer Color"));
    refresh();
}
