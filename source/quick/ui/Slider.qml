import QtQuick
import SpeedyNote 1.0

Item {
    id: slider
    property real from: 0
    property real to: 1
    property real value: 0
    property Gradient colors: null      // of the track; without: what is chosen is filled
    signal moved(real v)
    readonly property real part: Math.max(0, Math.min(1, (value - from) / (to - from)))
    height: Math.max(36, Theme.target - 8)
    Rectangle {
        x: 10; width: parent.width - 20; height: slider.colors ? 12 : 4; radius: height / 2
        anchors.verticalCenter: parent.verticalCenter
        color: Theme.outline
        gradient: slider.colors
        Rectangle { visible: !slider.colors; width: parent.width * slider.part; height: parent.height; radius: parent.radius; color: Theme.accent }
    }
    Rectangle {
        x: (parent.width - 20) * slider.part; width: 20; height: 20; radius: 10
        anchors.verticalCenter: parent.verticalCenter
        color: Theme.knob === "growing" ? Theme.accent : Theme.knob === "small" ? Theme.surface : "#ffffff"
        border { width: Theme.knob === "growing" ? 0 : 1; color: Theme.knob === "full" ? "#40000000" : Theme.outline }
        Rectangle { visible: Theme.knob === "small"; anchors.centerIn: parent; width: 10; height: 10; radius: 5; color: Theme.accent }
    }
    MouseArea {
        anchors.fill: parent
        preventStealing: true
        function go(x) { slider.moved(slider.from + Math.max(0, Math.min(1, (x - 10) / (width - 20))) * (slider.to - slider.from)) }
        onPressed: e => go(e.x)
        onPositionChanged: e => go(e.x)
    }
}
