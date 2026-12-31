import QtQuick
import SpeedyNote 1.0

// How far something is, from 0 to 1. -1: nobody knows, but it goes on.
Rectangle {
    id: bar
    property real part: -1
    height: 4; radius: 2; color: Theme.sunken; clip: true
    Accessible.role: Accessible.ProgressBar
    Rectangle {
        id: done
        property real at: 0
        height: parent.height; radius: 2; color: Theme.accent
        width: bar.part < 0 ? bar.width * 0.3 : bar.width * Math.min(1, bar.part)
        x: bar.part < 0 ? (bar.width + width) * at - width : 0
        NumberAnimation on at { running: bar.part < 0 && bar.visible; from: 0; to: 1; duration: 1400; loops: Animation.Infinite }
    }
}
