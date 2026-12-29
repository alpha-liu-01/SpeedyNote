import QtQuick
import SpeedyNote 1.0

// All seven marks, to put on notebooks or take off
Row {
    id: row
    property var paths: []
    property int size: 32
    property int turn: 0
    readonly property var on: { turn; return Library.marksOf(paths) }
    Connections { target: Library; function onPlacesChanged() { ++row.turn } }
    Repeater {
        model: 7
        Item {
            id: one
            required property int index
            readonly property int mark: index + 1
            readonly property bool is: row.on.indexOf(mark) >= 0
            objectName: "mark" + mark
            width: row.size; height: 44
            Rectangle {
                anchors.centerIn: parent; width: 24; height: 24; radius: 12; color: Theme.marks[one.index]; scale: tap.pressed ? 0.85 : 1
                Icon { visible: one.is; anchors.centerIn: parent; name: "check"; size: 16; color: "#ffffff" }
            }
            Rectangle { visible: one.is; anchors.centerIn: parent; width: 30; height: 30; radius: 15; color: "transparent"; border { width: 2; color: Theme.marks[one.index] } }
            Reach { role: Accessible.CheckBox; says: Library.markName(one.mark); on: one.is; corner: 22; onPressed: Shelf.toggleMark(row.paths, one.mark) }
            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: Shelf.toggleMark(row.paths, one.mark) }
        }
    }
}
