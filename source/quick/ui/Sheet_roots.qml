import QtQuick
import SpeedyNote 1.0

// The notes folders: which there are, and which one is for new notebooks
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 560
    spacing: 8
    Label { width: parent.width; wrapMode: Text.Wrap; text: qsTr("Notes folders"); size: Theme.large; weight: Theme.strong }
    Label { width: parent.width; wrapMode: Text.Wrap; color: Theme.dim; size: Theme.small; text: qsTr("New notebooks go into the chosen one. If you remove a folder here, nothing in it is changed.") }
    Repeater {
        model: Shelf.roots
        Item {
            id: line
            required property var modelData
            required property int index
            objectName: "root" + index
            width: sheet.width; height: Math.max(56, words.height + 12)
            Back { anchors { fill: parent; leftMargin: -8; rightMargin: -8 } radius: Theme.itemRadius; pressed: tap.pressed }
            Rectangle {
                x: 2; anchors.verticalCenter: parent.verticalCenter; width: 22; height: 22; radius: 11; color: "transparent"; border { width: 2; color: line.modelData.main ? Theme.accentText : Theme.dim }
                Rectangle { visible: line.modelData.main; anchors.centerIn: parent; width: 10; height: 10; radius: 5; color: Theme.accentText }
            }
            Column {
                id: words
                x: 40; anchors.verticalCenter: parent.verticalCenter; width: parent.width - x - (drop.visible ? 48 : 0); spacing: 1
                Label { width: parent.width; elide: Text.ElideRight; text: line.modelData.name; weight: line.modelData.main ? Theme.marked : Font.Normal }
                Label { width: parent.width; elide: Text.ElideMiddle; text: line.modelData.there ? line.modelData.shown : qsTr("Not there right now"); color: Theme.dim; size: Theme.small }
            }
            Reach { role: Accessible.RadioButton; says: line.modelData.name; on: line.modelData.main; corner: Theme.itemRadius; onPressed: Shelf.setMainRoot(line.modelData.path) }
            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: Shelf.setMainRoot(line.modelData.path) }
            IconButton { id: drop; objectName: "drop"; visible: Shelf.roots.length > 1; anchors { right: parent.right; rightMargin: -8; verticalCenter: parent.verticalCenter } size: 44; icon: "close"; says: qsTr("Remove %1").arg(line.modelData.name); tint: Theme.dim; onClicked: Shelf.dropRoot(line.modelData.path) }
        }
    }
    Row {
        anchors.right: parent.right; spacing: Theme.gap
        Button { objectName: "add"; main: false; icon: "folder-add"; label: qsTr("Another folder"); onClicked: Shelf.addRoot() }
        Button { label: qsTranslate("QPlatformTheme", "OK"); onClicked: Talk.close() }
    }
}
