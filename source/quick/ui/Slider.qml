import QtQuick
import SpeedyNote 1.0

Item {
    id: slider
    property real from: 0
    property real to: 1
    property real value: 0
    property real step: 0               // 0: anything between
    property string says
    property Gradient colors: null      // of the track; without: what is chosen is filled
    property bool mouseInput: true      // colour sliders handle touch and pen directly
    signal moved(real v)
    readonly property real part: Math.max(0, Math.min(1, (value - from) / (to - from)))
    height: Math.max(36, Theme.target - 4)
    function move(to) {
        const inside = Math.max(from, Math.min(slider.to, step > 0 ? Math.round(to / step) * step : to))
        if (inside !== value) moved(inside)
    }
    function seek(x) { move(from + Math.max(0, Math.min(1, (x - 10) / Math.max(1, width - 20))) * (to - from)) }
    Reach { role: Accessible.Slider; says: slider.says; corner: Theme.itemRadius }
    Keys.onLeftPressed: move(value - (step > 0 ? step : (to - from) / 40))
    Keys.onRightPressed: move(value + (step > 0 ? step : (to - from) / 40))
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
        enabled: slider.mouseInput
        preventStealing: true
        onPressed: e => slider.seek(e.x)
        onPositionChanged: e => slider.seek(e.x)
    }
}
