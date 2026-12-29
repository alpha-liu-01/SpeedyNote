import QtQuick
import SpeedyNote 1.0

Item {
    id: button
    property string icon
    property string label: ""           // next to the icon
    property string says: label         // for people who don't see it
    property bool on: false
    property bool available: true
    property color tint: on ? Theme.chosenInk : Theme.text
    property int size: Theme.target
    signal clicked()
    signal held()
    width: label === "" ? size : row.width + 24
    height: size
    opacity: available ? 1 : 0.35
    Behavior on opacity { NumberAnimation { duration: Theme.quick } }

    Back {
        anchors { fill: parent; margins: 3 }
        radius: Math.min(Theme.buttonRadius, height / 2)
        on: button.on; pressed: tap.pressed; hovered: hover.hovered && button.available
    }
    Row {
        id: row
        anchors.centerIn: parent
        spacing: Theme.gap
        Icon { name: button.icon; filled: button.on; color: button.tint; visible: button.icon !== ""; anchors.verticalCenter: parent.verticalCenter }
        Label { visible: button.label !== ""; text: button.label; color: button.tint; anchors.verticalCenter: parent.verticalCenter }
    }
    Reach { says: button.says; on: button.on; available: button.available; onPressed: button.clicked(); onHeld: button.held() }
    HoverHandler { id: hover }
    TapHandler {
        id: tap
        enabled: button.available
        gesturePolicy: TapHandler.ReleaseWithinBounds
        onTapped: button.clicked()
        onLongPressed: button.held()
    }
}
