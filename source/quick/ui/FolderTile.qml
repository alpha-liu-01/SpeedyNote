import QtQuick
import SpeedyNote 1.0

// A folder above the notebooks
Item {
    id: tile
    property var folder
    property bool over: false
    signal opened()
    signal asked()
    height: 60; opacity: folder.there ? 1 : 0.5
    Rectangle {
        anchors.fill: parent; radius: Math.min(Theme.tileRadius, 18); color: Theme.surface; border { width: tile.over ? 2 : Theme.outlined ? 1 : 0; color: tile.over ? Theme.accent : Theme.outline }
        Back { anchors.fill: parent; radius: parent.radius; pressed: tap.pressed; hovered: hover.hovered }
    }
    Icon { id: icon; x: 16; anchors.verticalCenter: parent.verticalCenter; name: "folder"; filled: true; color: Theme.accentText }
    Column {
        anchors { left: icon.right; leftMargin: 14; right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
        spacing: 1
        Label { width: parent.width; elide: Text.ElideRight; text: tile.folder.name; weight: Theme.marked }
        Label { width: parent.width; elide: Text.ElideRight; text: tile.folder.there ? qsTr("%n notebook(s)", "", tile.folder.count) : qsTr("Not there right now"); color: Theme.dim; size: Theme.small }
    }
    HoverHandler { id: hover }
    Reach { says: tile.folder.name; corner: 18; onPressed: tile.opened(); onHeld: tile.asked() }
    TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: tile.opened(); onLongPressed: { App.tick(); tile.asked() } }
    TapHandler { acceptedButtons: Qt.RightButton; acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad; onTapped: tile.asked() }
}
