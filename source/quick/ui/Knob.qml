import QtQuick
import SpeedyNote 1.0

// What a switch shows: on or off, in the form of the style
Rectangle {
    id: track
    property bool on: false
    readonly property bool small: Theme.knob === "small"
    readonly property bool growing: Theme.knob === "growing"
    width: small ? 40 : growing ? 52 : 46
    height: small ? 20 : growing ? 32 : 26
    radius: height / 2
    color: on ? Theme.accent : growing ? Theme.sunken : small ? "transparent" : Qt.alpha(Theme.text, 0.18)
    border { width: on || (!small && !growing) ? 0 : small ? 1 : 2; color: Theme.dim }
    Rectangle {
        width: track.small ? 12 : track.growing ? (track.on ? 24 : 16) : 20; height: width; radius: width / 2
        anchors.verticalCenter: parent.verticalCenter
        x: track.on ? parent.width - (parent.height + width) / 2 : (parent.height - width) / 2
        color: Theme.knob === "full" ? "#ffffff" : track.on ? Theme.accentInk : Theme.dim
        Behavior on x { NumberAnimation { duration: Theme.quick; easing.type: Easing.OutCubic } }
    }
}
