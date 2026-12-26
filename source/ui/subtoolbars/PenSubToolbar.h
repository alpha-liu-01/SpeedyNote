#ifndef PENSUBTOOLBAR_H
#define PENSUBTOOLBAR_H

#include "SubToolbar.h"

/// The pen's colors and widths
class PenSubToolbar : public SubToolbar {
    Q_OBJECT

public:
    explicit PenSubToolbar(QWidget* parent = nullptr);
};

#endif // PENSUBTOOLBAR_H
