import QtQuick
import SpeedyNote 1.0

Image {
    property string name
    property bool filled: false     // some styles have a second, filled form for what is chosen
    property color color: Theme.text
    property int size: Theme.icon
    width: size; height: size
    sourceSize: Qt.size(size, size)     // Qt makes pixels of it
    source: name === "" ? "" : "image://icon/" + Theme.number + "/" + name + "/" + String(color).slice(-6) + (filled ? "/on" : "")
}
