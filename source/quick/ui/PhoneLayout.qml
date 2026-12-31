import QtQuick
import SpeedyNote 1.0

// Upright on a phone: the pens stand at the lower edge, and everything that opens comes from below
Item {
    id: root
    required property Item room         // of the panes
    required property Item carrier
    readonly property bool atLeft: Form.side === "left"
    readonly property int upper: Form.insetTop + 8
    readonly property int below: upper + Theme.target + 10
    readonly property int ledge: 60 + Form.insetBottom

    NameSign { x: 8 + Form.insetLeft; y: root.upper; paged: true; first: App.split; most: (App.split && !App.stacked ? App.panes[0].area.width : root.width - actions.width) - 24 }
    Loader { active: App.split; x: App.stacked ? 8 + Form.insetLeft : App.panes[1].area.x + 8; y: App.stacked ? App.panes[1].area.y + 8 : root.upper; sourceComponent: PaneSign { most: App.stacked ? root.width - 90 : actions.x - App.panes[1].area.x - 16 } }
    Surface {
        id: actions
        x: root.width - width - 8 - Form.insetRight; y: root.upper
        width: buttons.width + 8; height: Theme.target + 2; radius: Theme.trayRadius
        Row {
            id: buttons
            x: 4; y: 1
            IconButton { visible: App.paged; objectName: "overview"; icon: "overview"; says: qsTr("Pages"); onClicked: Talk.open("pages") }
            IconButton { objectName: "moreButton"; icon: "more"; says: qsTr("More"); on: App.panel === "more"; onClicked: App.panel = App.panel === "more" ? "" : "more" }
        }
    }
    Surface {                           // undo, where the thumb of the other hand is
        visible: !App.readOnly && !Words.on
        x: root.atLeft ? 8 + Form.insetLeft : parent.width - width - 8 - Form.insetRight
        y: parent.height - root.ledge - 40 - height; width: back.width + 8; height: Theme.target + 2; radius: Theme.trayRadius
        Row {
            id: back
            x: 4; y: 1
            IconButton { objectName: "undo"; icon: "undo"; says: qsTr("Undo"); available: App.canUndo; onClicked: App.run("edit.undo") }
            IconButton { objectName: "redo"; icon: "redo"; says: qsTr("Redo"); available: App.canRedo; onClicked: App.run("edit.redo") }
        }
    }
    Item {
        objectName: "rail"
        visible: !App.readOnly && !Words.on
        y: parent.height - root.ledge; width: parent.width; height: root.ledge
        Surface { x: -1; width: parent.width + 2; height: parent.height + 40; radius: Theme.trayRadius }
        PenBox {
            x: 4 + Form.insetLeft; y: 60 - height; width: Math.min(wanted, parent.width - x - tools.width - Form.insetRight); height: 96
            edge: "bottom"; deep: 96
            id: box
            onAsked: what => Talk.open(what)
        }
        Connections { target: App; function onColorsWanted() { box.askAboutPen() } }
        Row {
            id: tools
            x: parent.width - width - Form.insetRight; y: 8
            IconButton { size: 44; objectName: "text"; icon: "text"; says: qsTr("Text"); on: Tools.tool === "text"; onClicked: if (on) Talk.open("tool"); else Tools.pick("text") }
            IconButton { size: 44; objectName: "lasso"; icon: "lasso"; says: qsTr("Lasso"); on: Tools.tool === "lasso"; onClicked: Tools.pick("lasso") }
            IconButton {
                readonly property bool other: ["image", "highlighter", "laser", "hand"].indexOf(Tools.tool) >= 0
                size: 44; objectName: "add"; icon: other ? Tools.tool : "add"; says: qsTr("More tools"); on: other; onClicked: Talk.open("insert")
            }
        }
    }
    TabsMenu { carrier: root.carrier; homeX: 8 + Form.insetLeft; homeY: root.below }
    MoreMenu { x: root.width - width - 8 - Form.insetRight; y: root.below; most: root.height - y - 8 }
}
