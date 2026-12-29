import QtQuick
import SpeedyNote 1.0

// Changes a width, at once: one of the tool's (index) or of a finished pen (pen)
Column {
    id: sheet
    property var values: ({})
    readonly property int index: values.index === undefined ? -1 : values.index
    readonly property int pen: values.pen === undefined ? -1 : values.pen
    readonly property var held: Tools.pens[pen] || { width: 1, color: "#000000" }
    readonly property real now: pen >= 0 ? held.width : index >= 0 && index < Tools.widths.length ? Tools.widths[index] : 1
    readonly property var limits: { Tools.tool; return Tools.limits() }
    readonly property bool erases: Tools.tool === "eraser"
    function change(w) { if (pen >= 0) Tools.changePen(pen, "width", w); else Tools.setWidth(index, w) }
    spacing: 10
    Label { text: qsTr("Width"); size: Theme.large; weight: Theme.strong }
    Rectangle {                         // on paper, or a dark colour wouldn't be seen
        width: parent.width; height: 84; radius: Math.min(12, Theme.radius); color: "white"; border { width: 1; color: Theme.outline } clip: true
        Rectangle { anchors.centerIn: parent; width: sheet.erases ? height : parent.width * 0.6; height: Math.min(76, sheet.now); radius: height / 2; color: sheet.erases ? "transparent" : sheet.pen >= 0 ? sheet.held.color : Tools.colorOf(Tools.tool); border { width: sheet.erases ? 1.5 : 0; color: "#333338" } }
        Label { anchors { right: parent.right; bottom: parent.bottom; margins: 8 } text: Number(sheet.now).toLocaleString(Qt.locale(), "f", 1); color: "#6e6e74"; size: Theme.small }
    }
    // Small widths need more room than large ones
    Slider { objectName: "width"; width: parent.width; says: qsTr("Width"); from: Math.sqrt(sheet.limits[0]); to: Math.sqrt(sheet.limits[1]); value: Math.sqrt(sheet.now); onMoved: v => sheet.change(Math.round(v * v * 10) / 10) }
    Flow {
        width: parent.width; spacing: Theme.gap; layoutDirection: Qt.RightToLeft
        Button { label: qsTr("Done"); onClicked: Talk.close() }
        Button { visible: sheet.index >= 0 && Tools.widths.length < 8; main: false; label: qsTr("Another one"); onClicked: { const w = sheet.now; Talk.close(); Tools.addWidth(w) } }
        Button { visible: sheet.index >= 0 && Tools.widths.length > 1; main: false; ink: Theme.danger; label: qsTr("Remove"); onClicked: { const i = sheet.index; Talk.close(); Tools.removeWidth(i) } }
    }
}
