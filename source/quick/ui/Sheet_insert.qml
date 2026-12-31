import QtQuick
import SpeedyNote 1.0

// The tools that aren't beside the pens, and below them the options of the one in hand
Column {
    id: sheet
    property var values: ({})
    readonly property var tools: [["note", qsTr("Note")], ["image", qsTr("Picture")], ["highlighter", qsTr("Highlight text")], ["laser", qsTr("Laser pointer")], ["hand", qsTr("Move the page")]]
    readonly property bool other: tools.some(t => t[0] === Tools.tool)
    spacing: 12
    Row {
        width: parent.width
        Repeater {
            model: sheet.tools
            Item {
                id: tile
                required property var modelData
                readonly property bool on: Tools.tool === modelData[0]
                objectName: modelData[0]
                width: sheet.width / sheet.tools.length; height: 56 + name.height + 8
                function go() { Tools.pick(modelData[0]); if (modelData[0] !== "highlighter") { App.panel = ""; if (Talk.sheet.name === "insert") Talk.close() } }
                Rectangle { anchors.horizontalCenter: parent.horizontalCenter; width: 52; height: 52; radius: Theme.tileRadius; color: tile.on ? Theme.chosen : Theme.sunken; Icon { anchors.centerIn: parent; name: tile.modelData[0]; filled: tile.on; color: tile.on ? Theme.chosenInk : Theme.text } }
                Label { id: name; y: 57; width: parent.width - 2; anchors.horizontalCenter: parent.horizontalCenter; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; text: tile.modelData[1]; size: sheet.width < 300 ? 11 : 12 }
                Reach { says: tile.modelData[1]; on: tile.on; onPressed: tile.go() }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: tile.go() }
            }
        }
    }
    Rectangle { visible: options.visible; width: parent.width; height: 1; color: Theme.outline }
    ToolOptions { id: options; visible: sheet.other && Tools.tool !== "hand"; width: parent.width }
}
