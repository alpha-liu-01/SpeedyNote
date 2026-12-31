#pragma once

// ============================================================================
// InputRecording - a gesture as the system reported it, and what came of it
// ============================================================================
// Made by InputRecorder on a device, played by InputPlayer in a test. A text
// file: some lines about the device and the view, then one line for each event
// ("12.345 touch begin ..."), and below it what changed because of it:
//
//   = view pan 0 812.5 1        the view, and the gesture it is in
//   = tool press pen 400 300 0.5    what the tool got
//
// Positions, times and pressures, no contents: it is made on empty pages.
// ============================================================================

#include "../viewport/InputSystem.h"

#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

struct InputRecording {
    // ----- Where it was made -----
    QString device;     ///< As the system calls itself, no names of people
    QString gesture;    ///< What the user was asked to do
    InputSystem::Platform platform = InputSystem::Platform::Other;
    QSize viewSize;
    QPointF startPan;
    qreal startZoom = 1.0;

    /// One event.
    struct Step {
        enum Kind { Touch, Pen, Mouse, Wheel, Pinch, Key, Notice, Resize };
        Kind kind = Notice;
        qint64 ns = 0;                 ///< Since the start of the recording
        InputSystem::Fingers fingers;  ///< What the system knew at that moment
        bool penIsEraser = false;

        TouchFrame touch;

        // The others. Which ones are used depends on the kind.
        int type = 0;            ///< QEvent::Type, or the type of the native gesture
        QPointF pos;
        int button = 0;
        int buttons = 0;
        int modifiers = 0;
        int source = 0;          ///< Mouse: Qt::MouseEventSource
        bool finger = false;     ///< Mouse: made by a finger
        qreal pressure = 0.0;
        QPointF tilt;
        qreal rotation = 0.0;
        bool eraserTip = false;  ///< Pen: Qt says that it is the eraser end
        QPoint angle, pixels;    ///< Wheel
        int phase = 0;           ///< Wheel
        qreal value = 0.0;       ///< Pinch
        int key = 0;
        bool repeated = false;   ///< Key held down
        QString text;            ///< Notice; pen: the name of its device
        QSize size;              ///< Resize

        QStringList results;     ///< Without the "= "
    };
    QVector<Step> steps;

    QByteArray toText() const;
    /// @return false if @p text isn't a recording; @p error says where.
    static bool fromText(const QByteArray& text, InputRecording* recording, QString* error);

    bool save(const QString& path) const;
    static bool load(const QString& path, InputRecording* recording, QString* error);
};
