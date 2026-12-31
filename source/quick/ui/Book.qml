import QtQuick
import SpeedyNote 1.0

// A notebook in the launcher: cover above and name below, or a line in a list
Item {
    id: book
    required property string path
    required property string name
    required property string date
    required property string pages
    required property string kind       // "pages", "canvas", "pdf"
    required property var marks
    required property string category
    required property int rating
    required property string cover
    required property bool picked
    required property int daysLeft        // days until it goes for good, or -1
    required property int index
    property bool row: false
    readonly property bool pictured: !cover.endsWith("/")
    readonly property bool gone: daysLeft >= 0
    readonly property int corner: row ? Math.min(6, Theme.tileRadius) : Theme.tileRadius
    property bool lifted: false         // held by a finger, and can be dragged
    signal asked(var book, Item at)     // for its menu
    signal dragged(bool on)
    signal movedTo(point at)            // in the window, while it is dragged
    function info() { return { path: path, name: name, left: daysLeft } }
    function ask() { asked(info(), more) }
    function open() { if (Library.picking) Library.pick(path); else if (gone) ask(); else App.openNotebook(path) }
    Rectangle { visible: book.picked || (book.row && (tap.pressed || hover.hovered)); anchors { fill: parent; margins: book.row ? 1 : 2 } radius: Theme.itemRadius + 2; color: book.picked ? Theme.chosen : Theme.text; opacity: book.picked ? 1 : tap.pressed ? 0.1 : 0.05 }
    Item {
        id: tile
        x: book.row ? 10 : 8; y: book.row ? 8 : 6
        width: book.row ? 40 : book.width - 16; height: book.row ? 50 : book.height - 64
        opacity: book.gone ? 0.55 : 1
        scale: tap.pressed && !book.row ? 0.97 : 1
        Behavior on scale { NumberAnimation { duration: Theme.quick } }
        Rectangle {                     // no picture yet
            anchors.fill: parent; visible: !book.pictured; radius: book.corner; color: Theme.surface
            Icon { anchors.centerIn: parent; visible: parent.visible; size: book.row ? 20 : 32; color: Theme.dim; name: book.kind === "canvas" ? "canvas" : book.kind === "pdf" ? "pdf" : "notebook" }
        }
        Image {
            anchors.fill: parent
            sourceSize: Qt.size(width, height)
            source: width > 0 && book.pictured ? "image://cover/" + Math.round(1000 * book.corner / width) + "/" + book.kind + "/" + book.cover : ""
        }
        Rectangle { anchors.fill: parent; radius: book.corner; color: "transparent"; border { width: book.picked ? 2 : 1; color: book.picked ? Theme.accent : Theme.outline } }
        Rectangle { anchors.fill: parent; radius: book.corner; color: "#000000"; opacity: hover.hovered && !book.row ? 0.05 : 0 }
        Loader {
            active: Library.picking && !book.row
            anchors { right: parent.right; top: parent.top; margins: 8 }
            sourceComponent: Rectangle {
                width: 26; height: 26; radius: 13; color: book.picked ? Theme.accent : Theme.surface; border { width: book.picked ? 0 : 2; color: Theme.dim }
                Icon { visible: book.picked; anchors.centerIn: parent; name: "check"; size: 16; color: Theme.accentInk }
            }
        }
    }
    // A badge on the cover, or next to the title in a list. Dates and colour dots keep their own line.
    Loader {
        id: badge
        active: !book.gone && (book.category !== "" || book.rating > 0)
        x: book.row ? book.width - 50 - width : tile.x + 5
        y: book.row ? title.y - 2 : tile.y + tile.height - height - 5
        width: Math.min(implicitWidth, book.row ? Math.max(0, (book.width - 114) * 0.45) : Math.max(0, tile.width - 10))
        sourceComponent: Rectangle {
            implicitWidth: summary.implicitWidth + 14; implicitHeight: summary.implicitHeight + 6
            color: Theme.chosen; radius: Math.min(height / 2, Theme.itemRadius)
            Label {
                id: summary
                anchors.centerIn: parent; width: Math.max(0, parent.width - 14)
                elide: Text.ElideRight; size: Theme.small; weight: Theme.marked; color: Theme.chosenInk
                text: (book.rating ? "\u2605 " + book.rating + (book.category ? "  " : "") : "") + book.category
            }
        }
    }
    Label { id: title; x: book.row ? 64 : 12; y: book.row ? 12 : tile.y + tile.height + 8; width: book.width - x - 46 - (book.row && badge.active ? badge.width + 8 : 0); elide: Text.ElideRight; text: book.name; horizontalAlignment: Text.AlignLeft; weight: Theme.marked }
    Loader { id: dots; active: book.marks.length > 0; x: title.x; y: title.y + 25; width: active ? 8 * book.marks.length + 8 : 0; sourceComponent: Marks { marks: book.marks } }
    Label {
        x: title.x + dots.width; y: title.y + 21; width: book.width - x - 46; elide: Text.ElideRight; size: Theme.small; color: Theme.dim
        text: book.gone ? qsTr("%n day(s) left", "", book.daysLeft) : book.pages !== "" && (book.row || title.width - dots.width > 150) ? book.date + "  \u00b7  " + book.pages : book.date
    }
    HoverHandler { id: hover }
    Reach {
        says: [book.name, book.date, book.category, book.rating ? qsTr("%n star(s)", "", book.rating) : ""]
            .filter(s => s !== "").concat(book.marks.map(m => Library.markName(m))).join(", ")
        on: book.picked; corner: Theme.itemRadius
        onPressed: book.open(); onHeld: book.ask()
        onActiveFocusChanged: if (activeFocus && Form.keys) book.GridView.view.positionViewAtIndex(book.index, GridView.Contain)
    }
    TapHandler {
        id: tap
        gesturePolicy: TapHandler.ReleaseWithinBounds
        onTapped: book.open()
        onLongPressed: { App.tick(); Library.pick(book.path); if (!book.gone && book.picked) book.lifted = true }
    }
    PointHandler { id: held; onActiveChanged: if (!active) book.lifted = false }
    TapHandler { acceptedButtons: Qt.RightButton; acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad; onTapped: book.ask() }
    // Onto a folder: with a mouse at once, with a finger after holding it. "Move to folder" in the menu does the same.
    component Carried: DragHandler {
        target: null
        enabled: !book.gone
        onActiveChanged: book.dragged(active)
        onCentroidChanged: if (active) book.movedTo(book.mapToItem(null, centroid.position))
    }
    Carried { acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad; dragThreshold: 6 }
    Carried { acceptedDevices: PointerDevice.TouchScreen | PointerDevice.Stylus; dragThreshold: book.lifted ? 6 : 30000 }
    Item {                              // plainer than an IconButton: there are many
        id: more
        objectName: "more"
        visible: !Library.picking
        x: parent.width - (book.row ? 50 : 48); y: book.row ? 11 : tile.y + tile.height + 6; width: 44; height: 44
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("More")
        Icon { anchors.centerIn: parent; name: "more"; color: Theme.dim }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: book.ask() }
    }
}
