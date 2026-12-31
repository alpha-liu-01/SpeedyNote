import QtQuick
import SpeedyNote 1.0

// Marks for several notebooks: paths
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 420
    spacing: 8
    Label { width: parent.width; text: qsTr("Marks"); size: Theme.large; weight: Theme.strong }
    MarkRow { anchors.horizontalCenter: parent.horizontalCenter; size: Math.min(46, sheet.width / 7); paths: sheet.values.paths || [] }
}
