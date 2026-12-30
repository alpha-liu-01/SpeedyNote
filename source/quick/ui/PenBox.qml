import QtQuick
import SpeedyNote 1.0

// The finished pens and the eraser next to each other, along any edge. They scroll if there isn't room.
Flickable {
    id: box
    property string edge: "left"
    property int step: 44
    property int deep: 92               // how far a pen reaches into the window
    readonly property bool upright: edge === "bottom"
    readonly property real wanted: (Tools.pens.length + 1) * step
    /// "pen" or "eraser": its options are wanted. @p at: where it lies in here
    signal asked(string what, real at)
    clip: upright ? contentWidth > width + 1 : contentHeight > height + 1
    interactive: clip
    contentWidth: upright ? all.width : width; contentHeight: upright ? height : all.height
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: upright ? Flickable.HorizontalFlick : Flickable.VerticalFlick
    function show(i) {
        if (!interactive || i < 0) return
        if (upright) contentX = Math.max(0, Math.min(contentWidth - width, Math.max(contentX, (i + 1) * step - width), i * step))
        else contentY = Math.max(0, Math.min(contentHeight - height, Math.min(Math.max(contentY, (i + 1) * step - height), i * step)))
    }
    function askAboutPen() { if (Tools.pen >= 0) asked("pen", Tools.pen * step - (upright ? contentX : contentY)) }
    Connections { target: Tools; function onChanged() { box.show(Tools.pen) } }
    Grid {
        id: all
        columns: box.upright ? 99 : 1
        Repeater {
            model: Tools.pens
            Pen {
                required property var modelData
                required property int index
                objectName: "pen" + index
                width: box.upright ? box.step : box.deep; height: box.upright ? box.deep : box.step
                edge: box.edge; shape: modelData.tool; ink: modelData.color; on: Tools.pen === index
                says: (modelData.tool === "marker" ? qsTr("Marker %1") : qsTr("Pen %1")).arg(index + 1)
                onClicked: if (on) box.asked("pen", index * box.step - (box.upright ? box.contentX : box.contentY)); else { App.panel = ""; Tools.pickPen(index) }
                onHeld: { Tools.pickPen(index); box.asked("pen", index * box.step - (box.upright ? box.contentX : box.contentY)) }
            }
        }
        Pen {
            objectName: "eraser"
            width: box.upright ? box.step : box.deep; height: box.upright ? box.deep : box.step
            edge: box.edge; shape: "eraser"; ink: "#e8a0a8"; on: Tools.tool === "eraser"; says: qsTr("Eraser")
            onClicked: if (on) box.asked("eraser", Tools.pens.length * box.step - box.contentY); else { App.panel = ""; Tools.pick("eraser") }
            onHeld: { Tools.pick("eraser"); box.asked("eraser", Tools.pens.length * box.step - box.contentY) }
        }
    }
}
