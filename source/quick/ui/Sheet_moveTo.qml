import QtQuick
import SpeedyNote 1.0

// Into which folder: paths
Item {
    id: sheet
    property var values: ({})
    readonly property bool fills: true
    readonly property int wide: 520
    implicitHeight: 52 + Math.max(150, Math.min(list.contentHeight + 8, 560))
    Label { y: 6; width: parent.width - add.width - 8; elide: Text.ElideRight; text: qsTr("Move to"); size: Theme.large; weight: Theme.strong }
    IconButton { id: add; objectName: "newFolder"; anchors.right: parent.right; anchors.rightMargin: -8; y: -6; icon: "folder-add"; label: qsTr("New folder"); tint: Theme.accentText; onClicked: { const paths = sheet.values.paths; Talk.close(); Shelf.newFolder("", paths) } }
    ListView {
        id: list
        PenScroll { scroller: list }
        objectName: "targets"
        x: -8; y: 46; width: parent.width + 16; height: parent.height - y
        clip: true; boundsBehavior: Flickable.StopAtBounds
        model: Library.wholeTree
        delegate: PlaceLine {
            required property var modelData
            objectName: modelData.id
            width: list.width; icon: "folder"; name: modelData.name; depth: modelData.depth; count: modelData.count; there: modelData.there
            onPicked: { if (!there) return; const paths = sheet.values.paths; Talk.close(); Shelf.moveTo(paths, modelData.id) }
        }
    }
}
