#ifndef MARKERSUBTOOLBAR_H
#define MARKERSUBTOOLBAR_H

#include "SubToolbar.h"

/// The marker's colors, which the highlighter shares, and its widths
class MarkerSubToolbar : public SubToolbar {
    Q_OBJECT

public:
    explicit MarkerSubToolbar(QWidget* parent = nullptr);
};

#endif // MARKERSUBTOOLBAR_H
