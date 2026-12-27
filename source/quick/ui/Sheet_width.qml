import QtQuick
import SpeedyNote 1.0

// Changes one of the tool's widths, at once
Column {
    id: sheet
    property var values: ({})
    readonly property int index: values.index === undefined ? -1 : values.index
    readonly property real now: index >= 0 && index < Tools.widths.length ? Tools.widths[index] : 1
    readonly property var limits: { Tools.tool; return Tools.limits() }
    spacing: 10
    Label { text: qsTr("Width"); size: Theme.large; weight: Theme.strong }
    Item {
        width: parent.width; height: 72
        Rectangle { anchors.centerIn: parent; width: Tools.tool === "eraser" ? height : parent.width * 0.6; height: Math.min(72, sheet.now); radius: height / 2; color: Tools.tool === "eraser" ? "transparent" : Tools.colorOf(Tools.tool); border { width: Tools.tool === "eraser" ? 1.5 : 0; color: Theme.text } }
    }
    // Small widths need more room than large ones
    Slider { width: parent.width; from: Math.sqrt(sheet.limits[0]); to: Math.sqrt(sheet.limits[1]); value: Math.sqrt(sheet.now); onMoved: v => Tools.setWidth(sheet.index, Math.round(v * v * 10) / 10) }
    Item {
        width: parent.width; height: done.height
        Label { anchors.verticalCenter: parent.verticalCenter; text: Number(sheet.now).toLocaleString(Qt.locale(), "f", 1); color: Theme.dim }
        Row {
            anchors.right: parent.right; spacing: Theme.gap
            Button { visible: Tools.widths.length > 1; main: false; ink: Theme.danger; label: qsTr("Remove"); onClicked: { const i = sheet.index; App.closeSheet(); Tools.removeWidth(i) } }
            Button { visible: Tools.widths.length < 8; main: false; label: qsTr("Another one"); onClicked: { const w = sheet.now; App.closeSheet(); Tools.addWidth(w) } }
            Button { id: done; label: qsTr("Done"); onClicked: App.closeSheet() }
        }
    }
}
