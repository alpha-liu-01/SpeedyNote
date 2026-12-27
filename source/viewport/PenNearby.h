#pragma once

// ============================================================================
// PenNearby - No gestures while the pen is close to the screen
// ============================================================================
// A setting (Stylus > "Disable touch gestures when stylus is active", off unless
// the user wants it), for systems that let a palm through. The pen counts as near
// from when the system first notices it until a moment after it has gone.
// ============================================================================

#include <QObject>

class PenNearby : public QObject
{
public:
    static PenNearby& instance();

    /// What touches the screen now is a palm.
    bool isNear() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    PenNearby();

    bool m_near = false;
    qint64 m_leftMs = -1;  ///< InputSystem's clock; -1: never
};
