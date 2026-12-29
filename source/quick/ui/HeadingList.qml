import QtQuick
import SpeedyNote 1.0

// Bookmarks first, then the headings of the PDFs
ListView {
    id: list
    objectName: "headings"
    signal went()
    clip: true; boundsBehavior: Flickable.StopAtBounds
    model: Headings.lines
    Component.onCompleted: { Headings.shown = true; if (Headings.now >= 0) positionViewAtIndex(Headings.now, ListView.Center) }
    Component.onDestruction: Headings.shown = false
    Label {
        visible: !Headings.any
        anchors { top: parent.top; topMargin: 40; left: parent.left; right: parent.right; margins: 20 }
        wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; color: Theme.dim
        text: qsTr("There are no headings and no bookmarks. Choose a page and tap the ribbon to make a bookmark.")
    }
    delegate: Item {
        id: line
        required property var modelData
        required property int index
        readonly property bool on: index === Headings.now
        readonly property bool there: modelData.number > 0
        readonly property bool renames: modelData.kind === "bookmark" && Pages.canChange
        readonly property bool more: modelData.more || renames      // a button at the end
        readonly property color ink: on ? Theme.chosenInk : there || modelData.kind === "pdf" ? Theme.text : Theme.dim
        objectName: "heading" + index
        width: list.width; height: 44
        function go() { const page = there; Headings.go(index); if (page) list.went() }
        Back { anchors { fill: parent; leftMargin: 4; rightMargin: 4; topMargin: 1; bottomMargin: 1 } radius: Theme.itemRadius; on: line.on; pressed: tap.pressed; hovered: hover.hovered }
        Rectangle { visible: line.modelData.slot >= 0; x: 5; y: 8; width: 3; height: parent.height - 16; radius: 1.5; color: line.modelData.slot >= 0 ? Headings.colorOf(line.modelData.slot, Theme.dark) : "transparent" }
        Icon { visible: line.modelData.kind !== "heading"; x: 14; anchors.verticalCenter: parent.verticalCenter; size: 18; name: line.modelData.kind; filled: line.modelData.kind === "bookmark"; color: line.modelData.kind === "bookmark" ? Theme.accent : line.ink }
        Label {
            id: name
            x: line.modelData.kind !== "heading" ? 40 : 14 + 16 * Math.min(6, line.modelData.depth)
            width: parent.width - x - (number.visible ? number.width + 8 : 0) - (line.more ? 44 : 14)
            elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter
            text: line.modelData.text; textFormat: Text.PlainText; color: line.ink; weight: line.modelData.depth === 0 ? Theme.marked : Font.Normal
        }
        Label { id: number; visible: line.there; anchors { right: parent.right; rightMargin: line.more ? 46 : 14; verticalCenter: parent.verticalCenter } text: line.modelData.number; size: Theme.small; color: line.on ? Theme.chosenInk : Theme.dim }
        HoverHandler { id: hover }
        Reach { says: line.modelData.text + (line.there ? ", " + qsTr("Page %1").arg(line.modelData.number) : ""); on: line.on; corner: Theme.itemRadius; onPressed: line.go(); onActiveFocusChanged: if (activeFocus && Form.keys) list.positionViewAtIndex(line.index, ListView.Contain) }
        TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: line.go() }
        IconButton { visible: line.modelData.more; size: 44; tint: line.on ? Theme.chosenInk : Theme.dim; anchors.right: parent.right; icon: line.modelData.open ? "down" : "next"; says: line.modelData.open ? qsTr("Fold") : qsTr("Unfold"); onClicked: Headings.toggle(line.index) }
        IconButton { visible: line.renames; size: 44; tint: line.on ? Theme.chosenInk : Theme.dim; anchors.right: parent.right; icon: "rename"; says: qsTr("Rename"); onClicked: Pages.nameBookmark(line.modelData.number) }
    }
}
