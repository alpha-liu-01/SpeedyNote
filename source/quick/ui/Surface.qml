import QtQuick
import SpeedyNote 1.0

// Something that floats over the page, with a soft shadow. Takes the input that falls on it.
Item {
    id: surface
    property bool solid: true           // see QuickInput
    property int radius: Theme.radius
    property color color: Theme.surface
    property bool deep: false           // a sheet or menu lies higher than a tray
    readonly property int corner: Math.min(radius, Math.floor(Math.min(width, height) / 2))
    Shadow { anchors.fill: parent; corner: surface.corner; high: surface.deep }
    Rectangle {
        anchors.fill: parent
        radius: surface.corner
        color: surface.color
        border { width: Theme.outlined ? 1 : 0; color: Theme.outline }
    }
}
