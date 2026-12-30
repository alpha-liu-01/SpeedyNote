import QtQuick
import SpeedyNote 1.0

// The open notebooks, and what isn't needed while writing
Item {
    id: row
    property bool solid: true
    property var carrier                // TabDrag
    property real border: 0             // where the second pane begins
    readonly property bool parted: App.split && App.paneLook === "A"
    clip: true
    Rectangle { anchors.fill: parent; color: Theme.bar }
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.outline; visible: Theme.outlined }
    Item {
        id: inside
        anchors { fill: parent; topMargin: Form.insetTop; leftMargin: 4 + Form.insetLeft; rightMargin: 4 + Form.insetRight }
        readonly property bool sideLeft: Form.side === "left"
        component Side: IconButton { objectName: "sidebarButton"; icon: inside.sideLeft ? "side-left" : "side-right"; says: qsTr("Pages"); on: App.sidebar; onClicked: App.sidebar = !App.sidebar }
        Side { id: first; visible: inside.sideLeft && App.paged; anchors.verticalCenter: parent.verticalCenter }
        Side { id: last; visible: !inside.sideLeft && App.paged; anchors { right: parent.right; verticalCenter: parent.verticalCenter } }
        IconButton { id: home; objectName: "home"; icon: "home"; says: qsTr("Notebooks"); x: first.visible ? first.width : 0; anchors.verticalCenter: parent.verticalCenter; onClicked: App.showLauncher() }
        TabStrip {
            id: tabs
            side: row.parted ? 0 : -1
            carrier: row.carrier
            anchors { left: home.right; leftMargin: 6; right: beside.active ? beside.left : seek.left; rightMargin: beside.active ? 10 : 4; top: parent.top; bottom: parent.bottom }
        }
        Loader {                        // over the second pane
            id: beside
            active: row.parted && !App.stacked
            x: Math.max(home.x + home.width + 130, Math.min(seek.x - 130, row.border - inside.x)); width: seek.x - 4 - x
            height: parent.height
            sourceComponent: TabStrip { side: 1; carrier: row.carrier }
        }
        Rectangle { visible: beside.active; x: beside.x - 6; anchors.verticalCenter: parent.verticalCenter; width: 1; height: 24; color: Theme.outline }
        IconButton { id: seek; objectName: "find"; icon: "search"; says: qsTr("Search"); on: Find.open; anchors { right: make.left; verticalCenter: parent.verticalCenter } onClicked: if (Find.open) Find.open = false; else App.run("app.find") }
        IconButton { id: make; objectName: "new"; icon: "add"; says: qsTr("New notebook"); anchors { right: more.left; verticalCenter: parent.verticalCenter } onClicked: App.newNotebook(false) }
        IconButton { id: more; objectName: "moreButton"; icon: "more"; says: qsTr("More"); on: App.panel === "more"; anchors { right: parent.right; rightMargin: last.visible ? last.width : 0; verticalCenter: parent.verticalCenter } onClicked: App.panel = App.panel === "more" ? "" : "more" }
    }
}
