import QtQuick
import SpeedyNote 1.0

// The tools. Floats, sticks to any edge, opens a second row for colour and width, and folds up while writing.
Surface {
    id: tray
    objectName: "tray"
    property bool shapes: false         // which one can be chosen
    property real topLimit: 0
    property real leftLimit: 0          // a sidebar
    property real rightLimit: 0
    property bool more: false           // the second row
    property bool folded: false
    property real dx: 0                 // while it is dragged
    property real dy: 0
    readonly property real leftEdge: Math.max(leftLimit, Form.insetLeft)
    readonly property real rightEdge: Math.max(rightLimit, Form.insetRight)
    readonly property real roomX: parent.width - leftEdge - rightEdge - 28
    readonly property real roomY: parent.height - topLimit - Form.insetBottom - 26
    readonly property int count: Tools.tray.length + 2      // with undo and redo
    readonly property int size: Math.max(Math.min(44, Theme.target), Math.min(Theme.target, Math.floor((roomX - 56) / count)))
    readonly property string edge: roomX >= count * size + 56 || App.trayEdge === "right" ? App.trayEdge : "left"
    readonly property bool upright: edge === "left" || edge === "right"
    readonly property bool draws: Tools.tool === "pen" || Tools.tool === "marker"
    readonly property bool erases: Tools.tool === "eraser"
    readonly property bool highlights: Tools.tool === "highlighter"
    readonly property bool hasOptions: erases || highlights || Tools.colors.length > 0
    readonly property bool opened: more && hasOptions && !folded
    enabled: !App.readOnly
    visible: !App.readOnly
    radius: Theme.trayRadius
    width: folded ? 60 : Math.max(bar.width, !upright && opened ? options.width : 0) + 12 + (upright && opened ? options.width + 14 : 0)
    height: folded ? 60 : Math.max(bar.height, upright && opened ? options.height : 0) + 12 + (!upright && opened ? options.height + 14 : 0)
    readonly property real homeX: edge === "left" ? 14 + leftEdge : edge === "right" ? parent.width - width - 14 - rightEdge : leftEdge + (parent.width - leftEdge - rightEdge - width) / 2
    readonly property real homeY: edge === "top" ? topLimit + 12 : edge === "bottom" ? parent.height - height - 14 - Form.insetBottom : Math.max(topLimit + 6, topLimit + (parent.height - topLimit - Form.insetBottom - height) / 2)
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
        function onWritingChanged() { if (App.writing && !App.moving) fold.start(); else fold.stop() }
        function onTrayChanged() { tray.folded = false }
        function onPageChanged() { tray.folded = false }
        function onColorsWanted() { const open = tray.opened; tray.folded = false; tray.more = !open }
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
        Reach { says: qsTr("Tools"); available: tray.folded; onPressed: tray.folded = false }
        TapHandler { enabled: tray.folded; onTapped: tray.folded = false }
    }

    component Tool: IconButton {
        required property string modelData
        readonly property color ink: { Tools.color; Tools.colors; Tools.tool; return Tools.colorOf(modelData) }
        objectName: modelData; size: tray.size
        icon: modelData; says: tray.names[modelData]; on: Tools.tool === modelData
        onClicked: tray.use(modelData)
        onHeld: { App.tick(); Talk.open("tray") }
        Rectangle { visible: parent.ink.valid; anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 5 } width: 18; height: 4; radius: 2; color: parent.ink; border { width: Theme.dark ? 1 : 0; color: "#60ffffff" } }
    }
    readonly property var names: ({ pen: qsTr("Pen"), marker: qsTr("Marker"), highlighter: qsTr("Highlight text"), eraser: qsTr("Eraser"), lasso: qsTr("Lasso"),
        hand: qsTr("Move the page"), laser: qsTr("Laser pointer"), text: qsTr("Text"), note: qsTr("Note"), image: qsTr("Picture") })

    Item {
        anchors.fill: parent; clip: true
        opacity: tray.folded ? 0 : 1
        visible: opacity > 0
        enabled: !tray.folded
        Behavior on opacity { NumberAnimation { duration: Theme.quick } }
        Grid {
            id: bar
            x: 6 + (tray.upright ? 0 : Math.max(0, (tray.width - 12 - width) / 2)); y: 6 + (tray.upright ? Math.max(0, (tray.height - 12 - height) / 2) : 0)
            columns: tray.upright ? 1 : 99
            horizontalItemAlignment: Grid.AlignHCenter; verticalItemAlignment: Grid.AlignVCenter
            Flickable {                 // scrolls if even that is too much
                id: strip
                readonly property int most: Math.floor((tray.upright ? tray.roomY : tray.roomX) - 2 * tray.size - 56)
                width: tray.upright ? tools.width : Math.min(tools.width, most); height: tray.upright ? Math.min(tools.height, most) : tools.height
                contentWidth: tools.width; contentHeight: tools.height
                interactive: tools.width > width + 1 || tools.height > height + 1; clip: interactive; boundsBehavior: Flickable.StopAtBounds
                Grid { id: tools; columns: tray.upright ? 1 : 99; Repeater { model: Tools.tray; Tool {} } }
            }
            Line { upright: !tray.upright }
            IconButton { size: tray.size; objectName: "undo"; icon: "undo"; says: qsTr("Undo"); available: App.canUndo; onClicked: App.run("edit.undo") }
            IconButton { size: tray.size; objectName: "redo"; icon: "redo"; says: qsTr("Redo"); available: App.canRedo; onClicked: App.run("edit.redo") }
            Item {                      // the grip
                objectName: "grip"
                width: tray.upright ? tray.size : 26; height: tray.upright ? 26 : tray.size
                Grid {
                    anchors.centerIn: parent; columns: tray.upright ? 3 : 2; spacing: 4
                    Repeater { model: 6; Rectangle { width: 4; height: 4; radius: 2; color: Theme.dim } }
                }
                DragHandler {
                    target: null; margin: 9
                    onTranslationChanged: if (active) { tray.dx = activeTranslation.x; tray.dy = activeTranslation.y }
                    onActiveChanged: {
                        if (active) { tray.more = false; return }
                        const cx = tray.x + tray.width / 2, cy = tray.y + tray.height / 2, w = tray.parent.width, h = tray.parent.height
                        const far = { left: cx - tray.leftLimit, right: w - tray.rightLimit - cx, top: (cy - tray.topLimit) * 1.2, bottom: (h - cy) * 1.2 }
                        App.trayEdge = Object.keys(far).reduce((a, b) => far[a] <= far[b] ? a : b)
                        home.start()
                    }
                }
            }
        }
        // For a tray at the top or bottom two rows, for one at a side two or three columns
        Grid {
            id: options
            readonly property int dot: Math.max(36, Theme.target - 4)      // 44 for fingers
            readonly property int down: Math.max(3, Math.floor(tray.roomY / (dot + Theme.tight)))
            visible: tray.hasOptions && opacity > 0
            enabled: tray.opened
            opacity: tray.opened ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.quick } }
            x: tray.upright ? bar.width + 14 : 6 + Math.max(0, (tray.width - 12 - width) / 2)
            y: tray.upright ? 6 + Math.max(0, (tray.height - 12 - height) / 2) : bar.height + 12
            columns: tray.upright ? 99 : 1
            spacing: 8
            horizontalItemAlignment: Grid.AlignHCenter; verticalItemAlignment: Grid.AlignVCenter
            Grid {                      // the finished pens and, if there is room, the shapes in the same row
                id: first
                readonly property bool together: Tools.pens.length + 7 <= (tray.upright ? options.down : Math.floor(tray.roomX / options.dot))
                visible: tray.draws
                columns: tray.upright === together ? 1 : 2
                Grid {                      // the finished pens
                    objectName: "finished"
                    columns: tray.upright ? Math.ceil((Tools.pens.length + 1) / options.down) : Math.max(4, Math.floor(tray.roomX / options.dot))
                    verticalItemAlignment: Grid.AlignVCenter
                    Repeater {
                        model: Tools.pens
                        Item {
                            id: chip
                            required property var modelData
                            required property int index
                            readonly property bool on: Tools.pen === index
                            objectName: "pen" + index
                            width: options.dot; height: options.dot; clip: true
                            Back { anchors { fill: parent; margins: 1 } radius: Math.min(Theme.buttonRadius, height / 2); on: chip.on; pressed: press.pressed }
                            Image {         // stands in it with its tip upwards
                                width: 96; height: 32; x: (parent.width - width) / 2; y: chip.on ? 36 : 40; rotation: -90
                                Behavior on y { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutBack } }
                                sourceSize: Qt.size(96, 32); source: "image://pen/1/" + chip.modelData.tool + "/" + String(chip.modelData.color).slice(-6) + (Theme.dark ? "/dark" : "")
                            }
                            function change() { Tools.pickPen(index); Talk.open("pen") }
                            Reach { role: Accessible.RadioButton; says: (chip.modelData.tool === "marker" ? qsTr("Marker %1") : qsTr("Pen %1")).arg(chip.index + 1); on: chip.on; onPressed: if (chip.on) chip.change(); else Tools.pickPen(chip.index); onHeld: chip.change() }
                            TapHandler { id: press; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: if (chip.on) chip.change(); else Tools.pickPen(chip.index); onLongPressed: { App.tick(); chip.change() } }
                        }
                    }
                    IconButton {            // stays open as long as one of them is in the hand
                        objectName: "shapes"; size: options.dot; icon: "shapes"; says: qsTr("Shapes")
                        onClicked: { if (Tools.shape !== "") { Tools.shape = ""; tray.shapes = false } else tray.shapes = !tray.shapes }
                    }
                }
                Item {                  // pulled out of their button: the pens make room
                    readonly property bool open: tray.shapes || Tools.shape !== ""
                    readonly property bool down: tray.upright === first.together      // or to the right
                    property real part: open ? 1 : 0
                    Behavior on part { enabled: tray.opened; NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
                    visible: part > 0; enabled: open
                    opacity: part; clip: part < 1
                    width: shapeRow.width * (down ? 1 : part); height: shapeRow.height * (down ? part : 1)
                    Shapes { id: shapeRow; objectName: "shapeRow"; size: options.dot; columns: !tray.upright ? 6 : first.together ? 1 : Math.ceil(6 / options.down) }
                }
            }
            Grid {
                columns: 99; spacing: 10
                verticalItemAlignment: Grid.AlignVCenter
                Segments {
                    objectName: "highlight"
                    visible: tray.highlights
                    says: qsTr("On text")
                    choices: [[1, qsTr("Colour")], [2, qsTr("Line")], [3, qsTr("Dots")], [0, qsTr("Only select")]]
                    width: tray.upright ? 170 : Math.min(implicitWidth, tray.roomX - 220)
                    value: Tools.highlight; onPicked: v => Tools.highlight = v
                }
                Swatches {
                    objectName: "swatches"
                    visible: Tools.colors.length > 0
                    readonly property int all: Tools.colors.length + (Tools.colors.length < 12 ? 1 : 0)
                    size: options.dot; more: true
                    columns: tray.upright ? Math.ceil(all / options.down) : Math.max(3, Math.min(all, Math.floor((tray.roomX - 24 - (tray.highlights ? 200 : 0) - Tools.widths.length * (options.dot + Theme.tight)) / (options.dot + Theme.tight))))
                    colors: Tools.colors; chosen: Tools.color
                    onPicked: i => { if (i === Tools.color) Talk.open("color", { index: i }); else Tools.pickColor(i) }
                    onHeld: i => { Tools.pickColor(i); Talk.open("color", { index: i }) }
                    onAdded: { Tools.addColor("#1d99f3"); Talk.open("color", { index: Tools.color }) }
                }
                Segments {
                    objectName: "modes"
                    visible: tray.erases
                    says: qsTr("Eraser")
                    choices: [[0, qsTr("Whole strokes")], [1, qsTr("Touched part")], [2, qsTr("Loop")], [3, qsTr("Inside a loop")]]
                    width: tray.upright ? 170 : Math.min(implicitWidth, tray.roomX - 24 - Tools.widths.length * (options.dot + Theme.tight))
                    value: Tools.eraserMode; onPicked: v => Tools.eraserMode = v
                }
                Widths {
                    objectName: "widths"
                    visible: Tools.widths.length > 0
                    size: options.dot
                    widths: Tools.widths; chosen: Tools.width; hollow: tray.erases
                    columns: tray.upright ? 1 : 12
                    onPicked: i => { if (i === Tools.width) Talk.open("width", { index: i }); else Tools.pickWidth(i) }
                    onHeld: i => { Tools.pickWidth(i); Talk.open("width", { index: i }) }
                }
            }
        }
    }
    ParallelAnimation {
        id: home
        NumberAnimation { target: tray; property: "dx"; to: 0; duration: Theme.calm; easing.type: Easing.OutCubic }
        NumberAnimation { target: tray; property: "dy"; to: 0; duration: Theme.calm; easing.type: Easing.OutCubic }
    }
}
