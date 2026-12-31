import QtQuick
import SpeedyNote 1.0

// The page has the whole window: pens at the edge, small buttons in the corners. Also for phones held sideways.
Item {
    id: root
    required property Item room         // of the panes
    required property Item carrier
    readonly property bool atLeft: Form.side === "left"
    readonly property bool low: Form.low
    readonly property int upper: Form.insetTop + 8
    readonly property int below: upper + Theme.target + 10
    /// With panes on top of each other the pens stand beside both: what is on a page stays clear of them
    function clearOfPens(y, height) { return App.stacked && rail.visible && y < rail.y + rail.height + 8 && y + height > rail.y - 8 ? rail.inset + 100 : 0 }
    readonly property real lowerX: Math.max(12 + Form.insetLeft, atLeft ? clearOfPens(App.panes[1].area.y + 8, Theme.target + 2) : 0)

    Item {
        id: rail
        objectName: "rail"
        visible: !App.readOnly
        readonly property int step: 44
        readonly property int inset: root.atLeft ? Form.insetLeft : Form.insetRight
        readonly property real room: root.height - root.below - 12 - Form.insetBottom
        /// Beside the rail, or in a sheet where a window is too low for that
        function ask(what, at) {
            if (root.low) { Talk.open(what); return }
            beside.at = at
            App.panel = App.panel === what ? "" : what
        }
        Connections { target: App; function onColorsWanted() { box.askAboutPen() } }
        width: 62 + inset; height: Math.min(room, box.wanted + rest.height + 20)
        x: root.atLeft ? 0 : root.width - width
        y: root.low ? root.below : Math.max(root.below, (root.height - height) / 2)
        Surface { anchors { fill: parent; leftMargin: root.atLeft ? -30 : 0; rightMargin: root.atLeft ? 0 : -30 } radius: Theme.trayRadius }
        PenBox {
            id: box
            x: root.atLeft ? rail.inset : parent.width - width - rail.inset
            y: 8; width: 92; height: rail.height - rest.height - 20
            edge: Form.side; step: rail.step
            onAsked: (what, at) => rail.ask(what, y + at)
        }
        Column {
            id: rest
            readonly property int size: root.low ? 44 : Theme.target
            y: box.y + box.height + 6; x: (root.atLeft ? rail.inset : 0) + (62 - width) / 2
            IconButton { size: rest.size; objectName: "text"; icon: "text"; says: qsTr("Text"); on: Tools.tool === "text"; onClicked: if (on) rail.ask("tool", rest.y); else { App.panel = ""; Tools.pick("text") } }
            IconButton { size: rest.size; objectName: "lasso"; icon: "lasso"; says: qsTr("Lasso"); on: Tools.tool === "lasso"; onClicked: { App.panel = ""; Tools.pick("lasso") } }
            IconButton {
                readonly property bool other: ["image", "highlighter", "laser", "hand"].indexOf(Tools.tool) >= 0
                size: rest.size; objectName: "add"; icon: other ? Tools.tool : "add"; says: qsTr("More tools"); on: other || App.panel === "insert"; onClicked: rail.ask("insert", rest.y)
            }
            IconButton { visible: !root.low; objectName: "undo"; icon: "undo"; says: qsTr("Undo"); available: App.canUndo; onClicked: App.run("edit.undo") }
            IconButton { visible: !root.low; objectName: "redo"; icon: "redo"; says: qsTr("Redo"); available: App.canRedo; onClicked: App.run("edit.redo") }
        }
    }
    Surface {                           // options, beside what they are for
        id: beside
        objectName: "beside"
        property real at: 0
        property string what: ""
        readonly property bool open: ["pen", "eraser", "tool", "insert"].indexOf(App.panel) >= 0
        readonly property real most: root.height - root.below - 12 - Form.insetBottom
        Connections { target: App; function onPanelChanged() { if (beside.open) beside.what = App.panel } }
        deep: true; solid: open
        visible: opacity > 0; opacity: open ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.quick } }
        width: 300; height: Math.min(most, inside.height + 32)
        x: root.atLeft ? rail.width + 44 : rail.x - width - 44
        y: Math.max(root.below, Math.min(root.height - height - 12 - Form.insetBottom, rail.y + at - 40))
        TapHandler {}
        Flickable {
            anchors { fill: parent; margins: 16 }
            contentHeight: inside.height; interactive: contentHeight > height + 1; clip: interactive; boundsBehavior: Flickable.StopAtBounds
            Loader { id: inside; width: parent.width; enabled: beside.open; active: beside.visible && beside.what !== ""; source: active ? "Sheet_" + beside.what + ".qml" : "" }
        }
    }

    NameSign { x: 12 + Form.insetLeft; y: root.upper; first: App.split; most: (App.split && !App.stacked ? App.panes[0].area.width - 24 : root.width - 24 - Form.insetRight - actions.width - 12) - Form.insetLeft; z: 1 }
    TabsMenu { carrier: root.carrier; homeX: 12 + Form.insetLeft; homeY: root.below; lowerX: root.lowerX; z: 2 }
    Surface {
        id: actions
        objectName: "corner"
        x: root.width - width - 12 - Form.insetRight; y: root.upper
        width: buttons.width + 8; height: Theme.target + 2; radius: Theme.trayRadius
        Row {
            id: buttons
            x: 4; y: 1
            IconButton { visible: root.low; objectName: "undo"; icon: "undo"; says: qsTr("Undo"); available: App.canUndo; onClicked: App.run("edit.undo") }
            IconButton { visible: root.low; objectName: "redo"; icon: "redo"; says: qsTr("Redo"); available: App.canRedo; onClicked: App.run("edit.redo") }
            Line { visible: root.low; anchors.verticalCenter: parent.verticalCenter }
            IconButton { visible: App.paged; objectName: "overview"; icon: "overview"; says: qsTr("Pages"); onClicked: Talk.open("pages") }
            IconButton { objectName: "moreButton"; icon: "more"; says: qsTr("More"); on: App.panel === "more"; onClicked: App.panel = App.panel === "more" ? "" : "more" }
        }
    }
    MoreMenu { x: root.width - width - 12 - Form.insetRight; y: root.below; most: root.height - y - 8; z: 2 }
    component Sign: PageSign {
        readonly property rect on: pane.area
        readonly property bool toLeft: App.split && !App.stacked ? pane.side === 1 : root.atLeft
        readonly property real low: root.room.y + Math.min(on.y + on.height, root.room.height - Form.insetBottom)
        readonly property real aside: root.clearOfPens(y, height)
        x: root.room.x + (toLeft ? Math.max(on.x + 14, Form.insetLeft + 14, aside) : Math.min(on.x + on.width - 14, root.room.width - Form.insetRight - 14, root.room.width - aside) - width)
        y: low - height - 14
        visible: (pane.paged || pane.shows) && on.width > 0 && !root.low && (on.y + on.height < root.room.height - 1 || rail.y + rail.height < y - 8 || (root.atLeft ? x > rail.width : x + width < rail.x))
    }
    Sign { pane: App.panes[0] }
    Loader { active: App.panes[1].area.width > 0; sourceComponent: Sign { objectName: "pageSign2"; pane: App.panes[1] } }
    Loader { active: App.split; x: App.stacked ? root.lowerX : App.panes[1].area.x + 10; y: App.stacked ? App.panes[1].area.y + 8 : root.upper; sourceComponent: PaneSign { most: Math.min(240, App.stacked ? 240 : actions.x - App.panes[1].area.x - 20) } }
}
