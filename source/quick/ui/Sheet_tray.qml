import QtQuick
import SpeedyNote 1.0

// Which tools are in the tray, and in which order: dragged by their grip
Column {
    id: sheet
    property var values: ({})
    readonly property var names: ({ pen: qsTr("Pen"), marker: qsTr("Marker"), highlighter: qsTr("Highlight text"), eraser: qsTr("Eraser"), lasso: qsTr("Lasso"),
        hand: qsTr("Move the page"), laser: qsTr("Laser pointer"), text: qsTr("Text"), note: qsTr("Note"), image: qsTr("Picture") })
    readonly property int step: 48
    property var order: Array.from(Tools.tray).concat(Array.from(Tools.notInTray))
    readonly property int shown: Tools.tray.length
    property string moved: ""           // the one that is dragged
    property real movedY: 0
    function move(name, to) {
        const now = Array.from(Tools.tray), from = now.indexOf(name)
        to = Math.max(0, Math.min(now.length - 1, to))
        if (from < 0 || from === to) return
        now.splice(from, 1); now.splice(to, 0, name)
        Tools.tray = now
    }
    spacing: 10
    Label { width: parent.width; wrapMode: Text.Wrap; text: qsTr("Tools in the tray"); size: Theme.large; weight: Theme.strong }
    Item {
        width: parent.width; height: Object.keys(sheet.names).length * sheet.step
        Repeater {
            model: Object.keys(sheet.names)         // always the same ones, so that they can move
            Item {
                id: line
                required property string modelData
                readonly property int place: sheet.order.indexOf(modelData)
                readonly property bool on: place < sheet.shown
                readonly property bool dragged: sheet.moved === modelData
                objectName: "tool " + modelData
                width: sheet.width; height: sheet.step; z: dragged ? 1 : 0
                y: dragged ? sheet.movedY : place * sheet.step
                Behavior on y { enabled: !line.dragged; NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
                Rectangle { anchors { fill: parent; leftMargin: -8; rightMargin: -8 } radius: Theme.itemRadius; color: Theme.surface; border { width: line.dragged ? 1 : 0; color: Theme.outline } }
                Icon { x: 4; anchors.verticalCenter: parent.verticalCenter; name: line.modelData; opacity: line.on ? 1 : 0.4 }
                Label { x: 40; width: parent.width - x - 116; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter; text: sheet.names[line.modelData]; opacity: line.on ? 1 : 0.5 }
                Item {
                    objectName: "turn"
                    visible: !Tools.staysInTray(line.modelData)
                    x: parent.width - 116; width: 64; height: parent.height
                    function turn() { const now = Array.from(Tools.tray); if (line.on) now.splice(now.indexOf(line.modelData), 1); else now.push(line.modelData); Tools.tray = now }
                    Knob { anchors.centerIn: parent; on: line.on }
                    Reach { role: Accessible.CheckBox; says: sheet.names[line.modelData]; on: line.on; onPressed: parent.turn() }
                    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: parent.turn() }
                }
                Item {
                    objectName: "grip"
                    visible: line.on
                    x: parent.width - 44; width: 44; height: parent.height
                    Column { anchors.centerIn: parent; spacing: 4; Repeater { model: 3; Rectangle { width: 18; height: 2; radius: 1; color: Theme.dim } } }
                    Reach { says: qsTr("Move %1 with the arrow keys").arg(sheet.names[line.modelData]) }
                    Keys.onUpPressed: sheet.move(line.modelData, line.place - 1)
                    Keys.onDownPressed: sheet.move(line.modelData, line.place + 1)
                    DragHandler {
                        property real from: 0
                        target: null; xAxis.enabled: false; dragThreshold: 4
                        grabPermissions: PointerHandler.CanTakeOverFromAnything
                        onActiveChanged: { if (active) { from = line.y; sheet.movedY = from; sheet.moved = line.modelData } else sheet.moved = "" }
                        onTranslationChanged: if (active) { sheet.movedY = Math.max(0, Math.min((sheet.shown - 1) * sheet.step, from + activeTranslation.y)); sheet.move(line.modelData, Math.round(sheet.movedY / sheet.step)) }
                    }
                }
            }
        }
    }
    Flow {
        width: parent.width; spacing: Theme.gap; layoutDirection: Qt.RightToLeft
        Button { objectName: "ok"; label: qsTr("Done"); onClicked: Talk.close() }
        Button { objectName: "reset"; main: false; label: qsTr("As it was"); onClicked: Tools.resetTray() }
    }
}
