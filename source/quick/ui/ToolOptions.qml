import QtQuick
import SpeedyNote 1.0

// Everything that can be changed about the tool in hand, below each other. Pen, marker and eraser have sheets of their own.
Column {
    id: options
    spacing: 12
    Loader { active: Tools.tool === "text"; visible: active; width: parent.width; sourceComponent: Letters { objectName: "letters"; of: "new" } }
    Segments {
        objectName: "highlight"
        visible: Tools.tool === "highlighter"
        width: parent.width; says: qsTr("On text")
        choices: [[1, qsTr("Colour")], [2, qsTr("Line")], [3, qsTr("Dots")], [0, qsTr("Only select")]]
        value: Tools.highlight; onPicked: v => Tools.highlight = v
    }
    Swatches {
        objectName: "swatches"
        visible: Tools.colors.length > 0
        size: 46; columns: Math.floor((parent.width + 4) / (size + 4))
        colors: Tools.colors; chosen: Tools.color; more: true
        onPicked: i => { if (i === Tools.color) Talk.open("color", { index: i }); else Tools.pickColor(i) }
        onHeld: i => { Tools.pickColor(i); Talk.open("color", { index: i }) }
        onAdded: { Tools.addColor("#1d99f3"); Talk.open("color", { index: Tools.color }) }
    }
    Widths {
        objectName: "widths"
        visible: Tools.widths.length > 0
        size: 46; columns: Math.floor((parent.width + 4) / (size + 4))
        widths: Tools.widths; chosen: Tools.width
        onPicked: i => { if (i === Tools.width) Talk.open("width", { index: i }); else Tools.pickWidth(i) }
        onHeld: i => { Tools.pickWidth(i); Talk.open("width", { index: i }) }
    }
}
