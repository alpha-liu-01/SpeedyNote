#ifndef LASERSUBTOOLBAR_H
#define LASERSUBTOOLBAR_H

#include "SubToolbar.h"

/// The laser pointer's colors
class LaserSubToolbar : public SubToolbar {
    Q_OBJECT

public:
    explicit LaserSubToolbar(QWidget* parent = nullptr);
};

#endif // LASERSUBTOOLBAR_H
