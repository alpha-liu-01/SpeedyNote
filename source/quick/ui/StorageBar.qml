import QtQuick
import SpeedyNote 1.0

// What SpeedyNote keeps on this device besides the notebooks
Column {
    id: bar
    spacing: 10
    Component.onCompleted: Options.measure()
    readonly property bool known: Options.storage.known === true
    readonly property var parts: [[qsTr("Earlier versions"), Options.storage.history || 0, "#e5a50a"], [qsTr("Copies for SpeedyNote 1.x"), Options.storage.copies || 0, "#2ec27e"], [qsTr("Positions and indexes"), Options.storage.other || 0, "#9141ac"]]
    readonly property real sum: parts.reduce((s, p) => s + p[1], 0)
    Label { width: parent.width; wrapMode: Text.Wrap; text: bar.known ? qsTr("%1 besides the notebooks").arg(Options.size(bar.sum)) : qsTr("Calculating...") }
    Rectangle {
        width: parent.width; height: 14; radius: 7; color: Theme.sunken; clip: true
        Row { spacing: 2; Repeater { model: bar.parts; Rectangle { required property var modelData; visible: modelData[1] > 0; width: visible ? Math.max(4, modelData[1] / bar.sum * (bar.width - 6)) : 0; height: 14; radius: 4; color: modelData[2] } } }
    }
    Flow {
        objectName: "legend"
        width: parent.width; spacing: 14
        Repeater {
            model: bar.parts
            Row {
                required property var modelData
                spacing: 6
                Rectangle { width: 10; height: 10; radius: 5; color: parent.modelData[2]; anchors.verticalCenter: parent.verticalCenter }
                Label { width: Math.min(implicitWidth, bar.width - 16); wrapMode: Text.Wrap; text: parent.modelData[0] + "  " + (bar.known ? Options.size(parent.modelData[1]) : ""); color: Theme.dim; size: Theme.small }
            }
        }
    }
}
