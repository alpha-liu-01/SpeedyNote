import QtQuick
import SpeedyNote 1.0

// Options of the tool in hand
Column {
    property var values: ({})
    spacing: 12
    Label { text: ({ text: qsTr("Text"), image: qsTr("Picture"), highlighter: qsTr("Highlighter"), laser: qsTr("Laser pointer") })[Tools.tool] || ""; size: Theme.large; weight: Theme.strong }
    ToolOptions { width: parent.width }
}
