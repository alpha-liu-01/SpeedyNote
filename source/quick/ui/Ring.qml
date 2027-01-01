import QtQuick
import SpeedyNote 1.0

// How far a download is, from 0 to 1
Canvas {
    id: ring
    property real value: 0
    property int size: 28
    property color back: Theme.outline
    property color front: Theme.accent
    width: size; height: size
    Accessible.role: Accessible.ProgressBar
    onValueChanged: requestPaint()
    onBackChanged: requestPaint()
    onFrontChanged: requestPaint()
    onPaint: {
        const to = getContext("2d"), r = size / 2 - 2
        to.reset()
        to.lineWidth = 3; to.lineCap = "round"
        to.strokeStyle = back; to.beginPath(); to.arc(size / 2, size / 2, r, 0, 2 * Math.PI); to.stroke()
        to.strokeStyle = front; to.beginPath(); to.arc(size / 2, size / 2, r, -Math.PI / 2, (2 * Math.max(0.01, Math.min(1, value)) - 0.5) * Math.PI); to.stroke()
    }
}
