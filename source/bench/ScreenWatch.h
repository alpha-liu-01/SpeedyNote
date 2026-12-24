#pragma once

// ============================================================================
// ScreenWatch - when a colour appears on the screen (R5, Windows)
// ============================================================================
// Windows does not tell a program when its frame is shown, as Wayland does. But
// it hands out the finished picture of the whole screen together with the time
// it was put together (desktop duplication). This follows one pixel of it, on a
// thread and a D3D device of its own, so it sees every kind of window alike.
// ============================================================================

#include <QColor>
#include <QPoint>
#include <QVector>

#include <memory>

class ScreenWatch {
public:
    struct Sample {
        qint64 shownNs;  ///< When the picture was put together, on nowNs()'s clock
        QColor colour;
    };

    /// Follows the pixel at @p screenPx (of the whole desktop). Null where that
    /// is not possible: another system, a locked session.
    static std::unique_ptr<ScreenWatch> start(const QPoint& screenPx);

    virtual ~ScreenWatch() = default;

    /// Ends it and returns one sample per new picture of the screen.
    virtual QVector<Sample> stop() = 0;

    static qint64 nowNs();
};
