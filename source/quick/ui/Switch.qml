import QtQuick
import SpeedyNote 1.0

// A line of text with something that is on or off
Item {
    id: line
    property string label
    property bool on: false
    signal turned(bool on)
    readonly property bool small: Theme.knob === "small"
    readonly property bool growing: Theme.knob === "growing"
    height: Theme.target
    Label { anchors { left: parent.left; right: track.left; rightMargin: 12; verticalCenter: parent.verticalCenter } text: line.label; elide: Text.ElideRight }
    Rectangle {
        id: track
        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
        width: line.small ? 40 : line.growing ? 52 : 46
        height: line.small ? 20 : line.growing ? 32 : 26
        radius: height / 2
        color: line.on ? Theme.accent : line.growing ? Theme.sunken : line.small ? "transparent" : Qt.alpha(Theme.text, 0.18)
        border { width: line.on || (!line.small && !line.growing) ? 0 : line.small ? 1 : 2; color: Theme.dim }
        Rectangle {
            width: line.small ? 12 : line.growing ? (line.on ? 24 : 16) : 20; height: width; radius: width / 2
            anchors.verticalCenter: parent.verticalCenter
            x: line.on ? parent.width - (parent.height + width) / 2 : (parent.height - width) / 2
            color: Theme.knob === "full" ? "#ffffff" : line.on ? Theme.accentInk : Theme.dim
            Behavior on x { NumberAnimation { duration: Theme.quick; easing.type: Easing.OutCubic } }
        }
    }
    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: line.turned(!line.on) }
}
