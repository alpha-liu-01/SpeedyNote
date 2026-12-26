#include "MarkerSubToolbar.h"

MarkerSubToolbar::MarkerSubToolbar(QWidget* parent)
    : SubToolbar(parent)
{
    addColorButtons(Kit::Marker, tr("Color preset %1 (click to select, click again to edit)"),
                    tr("Select Marker Color"));
    addSeparator();
    addWidthButtons(Kit::Marker, tr("Thickness preset %1 (click to select, click again to edit)"),
                    tr("Edit Marker Thickness"));
    refresh();
}
