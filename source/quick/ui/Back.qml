import QtQuick
import SpeedyNote 1.0

// What lies behind an entry or button: chosen, pressed, or under the mouse
Rectangle {
    property bool on: false
    property bool pressed: false
    property bool hovered: false
    color: on ? Theme.chosen : Theme.text
    opacity: on ? 1 : pressed ? 0.12 : hovered ? 0.06 : 0
}
