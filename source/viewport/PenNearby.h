#pragma once

// ============================================================================
// PenNearby - No gestures while the pen is close to the screen
// ============================================================================
// A setting (Stylus > "Disable touch gestures when stylus is active", off unless
// the user wants it), for systems that let a palm through. The pen counts as near
// from when the system first notices it until a moment after it has gone.
//
// It also says when a pen comes, whatever the setting: fingers don't write then.
// ============================================================================

#include <QObject>

class PenNearby : public QObject
{
    Q_OBJECT

public:
    static PenNearby& instance();

    /// What touches the screen now is a palm.
    bool isNear() const;

signals:
    /// A pen is noticed, or used again after a while. Some systems only tell of what it does.
    void arrived();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    PenNearby();

    bool m_near = false;
    static constexpr qint64 kAwayMs = 2000;
    qint64 m_usedMs = -1;  ///< The same clock
    qint64 m_leftMs = -1;  ///< InputSystem's clock; -1: never
};
