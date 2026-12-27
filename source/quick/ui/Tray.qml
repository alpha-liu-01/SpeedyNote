import QtQuick
import SpeedyNote 1.0

// The tools. Floats, sticks to any edge, opens a second row for colour and width, and folds up while writing.
Surface {
    id: tray
    objectName: "tray"
    property real topLimit: 0
    property bool more: false           // the second row
    property bool folded: false
    property real dx: 0                 // while it is dragged
    property real dy: 0
    readonly property real length: 10 * Theme.target + 50   // all buttons in a row
    readonly property string edge: parent.width > length || App.trayEdge === "right" ? App.trayEdge : "left"
    readonly property bool upright: edge === "left" || edge === "right"
    readonly property bool chooses: Tools.tool === "text" || Tools.tool === "image"
    readonly property bool erases: Tools.tool === "eraser"
    readonly property bool hasOptions: chooses || erases || Tools.colors.length > 0
    readonly property bool opened: more && hasOptions && !folded
    enabled: !App.readOnly
    visible: !App.readOnly
    radius: Theme.trayRadius
    width: folded ? 60 : tools.width + 12 + (upright && opened ? options.width + 14 : 0)
    height: folded ? 60 : tools.height + 12 + (!upright && opened ? options.height + 14 : 0)
    readonly property real homeX: edge === "left" ? 14 + App.insetLeft : edge === "right" ? parent.width - width - 14 - App.insetRight : (parent.width - width) / 2
    readonly property real homeY: edge === "top" ? topLimit + 12 : edge === "bottom" ? parent.height - height - 14 - App.insetBottom : Math.max(topLimit + 6, topLimit + (parent.height - topLimit - height) / 2)
    x: homeX + dx; y: homeY + dy
    Behavior on width { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
    Behavior on height { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }

    function use(name) {
        App.panel = ""
        if (Tools.tool === name) more = !more
        else Tools.pick(name)
    }

    Timer { id: fold; interval: 350; onTriggered: if (App.trayFolds && App.writing) { tray.folded = true; tray.more = false } }
    Connections {
        target: App
        function onWritingChanged() { if (App.writing) fold.start(); else fold.stop() }
        function onTrayChanged() { tray.folded = false }
        function onPageChanged() { tray.folded = false }
    }
    Connections {                       // the pen comes near: open
        target: App
        enabled: tray.folded
        function onPenHovers(at) {
            if (at.x > tray.x - 24 && at.x < tray.x + tray.width + 24 && at.y > tray.y - 24 && at.y < tray.y + tray.height + 24) tray.folded = false
        }
    }

    // Folded: what I write with
    Item {
        anchors.fill: parent
        opacity: tray.folded ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.quick } }
        Icon { anchors { centerIn: parent; verticalCenterOffset: inHand.visible ? -5 : 0 } name: Tools.tool }
        Rectangle {
            id: inHand
            readonly property color ink: { Tools.color; return Tools.colorOf(Tools.tool) }
            visible: Tools.colors.length > 0
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 9 }
            width: 26; height: 5; radius: 2.5; color: ink; border { width: 1; color: Theme.dark ? "#60ffffff" : "#20000000" }
        }
        HoverHandler { enabled: tray.folded && !App.writing; onHoveredChanged: if (hovered) tray.folded = false }
        TapHandler { enabled: tray.folded; onTapped: tray.folded = false }
    }

    Item {
        anchors.fill: parent; clip: true
        opacity: tray.folded ? 0 : 1
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.quick } }
        Grid {
            id: tools
            x: 6; y: 6
            columns: tray.upright ? 1 : 99
            horizontalItemAlignment: Grid.AlignHCenter; verticalItemAlignment: Grid.AlignVCenter
            Repeater {
                model: ["pen", "marker", "highlighter", "eraser", "lasso", "hand"]
                IconButton {
                    required property string modelData
                    readonly property color ink: { Tools.color; Tools.colors; Tools.tool; return Tools.colorOf(modelData) }
                    objectName: modelData
                    icon: modelData; says: modelData; on: Tools.tool === modelData
                    onClicked: tray.use(modelData)
                    Rectangle { visible: parent.ink.valid; anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 5 } width: 18; height: 4; radius: 2; color: parent.ink; border { width: Theme.dark ? 1 : 0; color: "#60ffffff" } }
                }
            }
            Line { upright: !tray.upright }
            IconButton { objectName: "text"; icon: "text"; says: qsTr("Text"); on: Tools.tool === "text"; onClicked: tray.use("text") }
            IconButton { objectName: "image"; icon: "image"; says: qsTr("Picture"); on: Tools.tool === "image"; onClicked: tray.use("image") }
            Line { upright: !tray.upright }
            IconButton { objectName: "undo"; icon: "undo"; says: qsTr("Undo"); available: App.canUndo; onClicked: App.run("edit.undo") }
            IconButton { objectName: "redo"; icon: "redo"; says: qsTr("Redo"); available: App.canRedo; onClicked: App.run("edit.redo") }
            Item {                      // the grip
                objectName: "grip"
                width: tray.upright ? Theme.target : 26; height: tray.upright ? 26 : Theme.target
                Grid {
                    anchors.centerIn: parent; columns: tray.upright ? 3 : 2; spacing: 4
                    Repeater { model: 6; Rectangle { width: 4; height: 4; radius: 2; color: Theme.dim } }
                }
                DragHandler {
                    target: null
                    onTranslationChanged: if (active) { tray.dx = activeTranslation.x; tray.dy = activeTranslation.y }
                    onActiveChanged: {
                        if (active) { tray.more = false; return }
                        const cx = tray.x + tray.width / 2, cy = tray.y + tray.height / 2, w = tray.parent.width, h = tray.parent.height
                        const far = { left: cx, right: w - cx, top: (cy - tray.topLimit) * 1.2, bottom: (h - cy) * 1.2 }
                        App.trayEdge = Object.keys(far).reduce((a, b) => far[a] <= far[b] ? a : b)
                        home.start()
                    }
                }
            }
        }
        Grid {
            id: options
            readonly property real room: tray.parent.width - 60 - (Tools.widths.length + 1) * (Theme.target - 4)
            visible: tray.hasOptions && opacity > 0
            enabled: tray.opened
            opacity: tray.opened ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.quick } }
            x: tray.upright ? tools.width + 14 : 6 + (tools.width - width) / 2
            y: tray.upright ? 6 + Math.max(0, (tools.height - height) / 2) : tools.height + 12
            columns: tray.upright ? 2 : 4
            spacing: 10
            verticalItemAlignment: Grid.AlignVCenter
            Row {
                visible: Tools.colors.length > 0
                Swatches {
                    objectName: "swatches"
                    columns: tray.upright ? 1 : Math.max(3, Math.min(Tools.colors.length, Math.floor(options.room / (Theme.target - 4))))
                    colors: Tools.colors; chosen: Tools.color
                    onPicked: i => { if (i === Tools.color) App.openSheet("color", { index: i }); else Tools.pickColor(i) }
                    onHeld: i => { Tools.pickColor(i); App.openSheet("color", { index: i }) }
                }
                IconButton { visible: !tray.upright && Tools.colors.length < 12; icon: "add"; says: qsTr("Another colour"); size: Math.max(36, Theme.target - 8); tint: Theme.dim; onClicked: { Tools.addColor("#1d99f3"); App.openSheet("color", { index: Tools.color }) } }
            }
            Segments {
                visible: tray.erases && !tray.upright
                choices: [[0, qsTr("Whole strokes")], [1, qsTr("Touched part")], [2, qsTr("Loop")], [3, qsTr("Inside a loop")]]
                width: Math.min(implicitWidth, tray.parent.width - 60 - Tools.widths.length * (Theme.target - 4))
                value: Tools.eraserMode; onPicked: v => Tools.eraserMode = v
            }
            Segments {
                visible: tray.chooses && !tray.upright
                choices: [[true, qsTr("New")], [false, qsTr("Choose")]]
                value: Tools.creates; onPicked: v => Tools.creates = v
            }
            Widths {
                objectName: "widths"
                visible: Tools.widths.length > 0
                widths: Tools.widths; chosen: Tools.width; hollow: tray.erases
                columns: tray.upright ? 1 : 12
                onPicked: i => { if (i === Tools.width) App.openSheet("width", { index: i }); else Tools.pickWidth(i) }
                onHeld: i => { Tools.pickWidth(i); App.openSheet("width", { index: i }) }
            }
        }
    }
    ParallelAnimation {
        id: home
        NumberAnimation { target: tray; property: "dx"; to: 0; duration: Theme.calm; easing.type: Easing.OutCubic }
        NumberAnimation { target: tray; property: "dy"; to: 0; duration: Theme.calm; easing.type: Easing.OutCubic }
    }
}
