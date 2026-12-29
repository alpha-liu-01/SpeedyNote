import QtQuick
import SpeedyNote 1.0

// The entries of a menu, in a sheet
Column {
    id: rows
    property var entries: []            // as in Menu
    signal chosen(string key)
    Repeater {
        model: rows.entries
        Item {
            id: row
            required property var modelData
            required property int index
            readonly property color ink: modelData.danger ? Theme.danger : Theme.text
            objectName: "entry " + modelData.key
            width: rows.width; height: modelData.text === "" ? 9 : 48
            Rectangle { visible: row.modelData.text === ""; y: 4; width: parent.width; height: 1; color: Theme.outline }
            Item {
                visible: row.modelData.text !== ""
                anchors { fill: parent; leftMargin: -8; rightMargin: -8 }
                Back { anchors.fill: parent; radius: Theme.itemRadius; pressed: tap.pressed; hovered: hover.hovered }
                Icon { x: 10; anchors.verticalCenter: parent.verticalCenter; name: row.modelData.icon || ""; color: row.ink }
                Label { x: 48; width: parent.width - x - 8; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter; text: row.modelData.text; color: row.ink }
                HoverHandler { id: hover }
                Reach { role: Accessible.MenuItem; says: row.modelData.text; corner: Theme.itemRadius; onPressed: rows.chosen(row.modelData.key) }
                TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: rows.chosen(row.modelData.key) }
            }
        }
    }
}
