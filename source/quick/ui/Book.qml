import QtQuick
import SpeedyNote 1.0

// A notebook in the launcher
Item {
    id: book
    required property string path
    required property string name
    required property string date
    required property string kind       // "pages", "canvas", "pdf"
    required property bool star
    required property string cover
    required property int index
    readonly property bool pictured: !cover.endsWith("/")
    signal asked(var book, Item at)
    function ask() { asked({ path: path, name: name, star: star }, more) }
    Item {
        id: tile
        anchors { fill: parent; leftMargin: 8; rightMargin: 8; topMargin: 6; bottomMargin: 58 }
        scale: tap.pressed ? 0.97 : 1
        Behavior on scale { NumberAnimation { duration: Theme.quick } }
        Rectangle {                     // no picture yet
            anchors.fill: parent; visible: !book.pictured; radius: Theme.tileRadius; color: Theme.surface
            Icon { anchors.centerIn: parent; visible: parent.visible; size: 32; color: Theme.dim; name: book.kind === "canvas" ? "canvas" : book.kind === "pdf" ? "pdf" : "notebook" }
        }
        Image {
            anchors.fill: parent
            sourceSize: Qt.size(width, height)
            source: width > 0 && book.pictured ? "image://cover/" + Math.round(1000 * Theme.tileRadius / width) + "/" + book.kind + "/" + book.cover : ""
        }
        Rectangle { anchors.fill: parent; radius: Theme.tileRadius; color: "transparent"; border { width: 1; color: Theme.outline } }
        Rectangle { anchors.fill: parent; radius: Theme.tileRadius; color: "#000000"; opacity: hover.hovered ? 0.05 : 0 }
        Loader { active: book.star; anchors { right: parent.right; top: parent.top; margins: 9 } sourceComponent: Icon { name: "star"; filled: true; size: 18; color: "#e5a50a" } }
    }
    Label { id: title; x: 12; y: tile.y + tile.height + 8; width: parent.width - 58; elide: Text.ElideRight; text: book.name; horizontalAlignment: Text.AlignLeft; weight: Theme.marked }
    Label { x: 12; y: title.y + 21; width: parent.width - 58; elide: Text.ElideRight; text: book.date; size: Theme.small; color: Theme.dim }
    HoverHandler { id: hover }
    Reach { says: book.name + ", " + book.date; corner: Theme.tileRadius; onPressed: App.openNotebook(book.path); onHeld: book.ask(); onActiveFocusChanged: if (activeFocus && Form.keys) book.GridView.view.positionViewAtIndex(book.index, GridView.Contain) }
    TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: App.openNotebook(book.path); onLongPressed: book.ask() }
    TapHandler { acceptedButtons: Qt.RightButton; onTapped: book.ask() }
    Item {                              // plainer than an IconButton: there are many
        id: more
        objectName: "more"
        x: parent.width - 48; y: tile.y + tile.height + 6; width: 44; height: 44
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("More")
        Icon { anchors.centerIn: parent; name: "more"; color: Theme.dim }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: book.ask() }
    }
}
