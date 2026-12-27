import QtQuick
import SpeedyNote 1.0

// With text. The main one is filled.
Item {
    id: button
    property string icon
    property string label
    property bool main: true
    property color ink: main ? Theme.accentInk : Theme.accentText
    signal clicked()
    width: label === "" ? 56 : Math.max(72, row.width + 36)
    height: label === "" ? 56 : Math.max(40, Theme.target - 4)
    Accessible.role: Accessible.Button
    Accessible.name: label
    Accessible.onPressAction: clicked()
    Rectangle {
        anchors.fill: parent
        radius: Math.min(button.label === "" ? Theme.tileRadius : Theme.buttonRadius, height / 2)
        color: button.main ? Theme.accent : "transparent"
        Rectangle { anchors.fill: parent; radius: parent.radius; color: button.ink; opacity: tap.pressed ? 0.18 : hover.hovered ? 0.08 : 0 }
    }
    Row {
        id: row
        anchors.centerIn: parent
        spacing: Theme.gap
        Icon { name: button.icon; visible: button.icon !== ""; color: button.ink; anchors.verticalCenter: parent.verticalCenter }
        Label { visible: button.label !== ""; text: button.label; color: button.ink; weight: Theme.marked; anchors.verticalCenter: parent.verticalCenter }
    }
    HoverHandler { id: hover }
    TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: button.clicked() }
}
