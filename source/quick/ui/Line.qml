import QtQuick
import SpeedyNote 1.0

// Between two groups of buttons
Rectangle {
    property bool upright: true
    width: upright ? 1 : 32; height: upright ? 28 : 1
    color: Theme.outline
}
