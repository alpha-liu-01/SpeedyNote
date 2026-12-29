import QtQuick
import SpeedyNote 1.0

// One of the finished pens: what it is, its colour and its width. Changes at once.
Column {
    id: sheet
    property var values: ({})
    readonly property int index: Tools.pen
    readonly property var pen: Tools.pens[index] || { tool: "pen", color: "#000000", width: 1 }
    // Its own first, if it isn't one of the usual ones
    readonly property var usual: { const all = Tools.colors; return all.some(c => Qt.colorEqual(c, pen.color)) ? all : [pen.color].concat(all) }
    readonly property var widths: { const all = Tools.widthsFor(pen.tool); return all.some(w => Math.abs(w - pen.width) < 0.05) ? all : all.concat([pen.width]).sort((a, b) => a - b) }
    readonly property int size: 48
    readonly property int across: Math.floor((width + 4) / (size + 4))
    spacing: 14
    Segments {
        objectName: "kind"
        width: parent.width; says: qsTr("Kind")
        choices: [["pen", qsTr("Pen")], ["marker", qsTr("Marker")]]
        value: sheet.pen.tool; onPicked: v => Tools.changePen(sheet.index, "tool", v)
    }
    Swatches {
        objectName: "swatches"
        anchors.horizontalCenter: parent.horizontalCenter
        columns: sheet.across; size: sheet.size; colors: sheet.usual; more: true
        chosen: sheet.usual.findIndex(c => Qt.colorEqual(c, sheet.pen.color))
        onPicked: (i, c) => { if (i === chosen) Talk.open("color", { pen: sheet.index }); else Tools.changePen(sheet.index, "color", c) }
        onHeld: (i, c) => { Tools.changePen(sheet.index, "color", c); Talk.open("color", { pen: sheet.index }) }
        onAdded: Talk.open("color", { pen: sheet.index })
    }
    Widths {
        objectName: "widths"
        anchors.horizontalCenter: parent.horizontalCenter
        columns: sheet.across; size: sheet.size; widths: sheet.widths
        chosen: sheet.widths.findIndex(w => Math.abs(w - sheet.pen.width) < 0.05)
        onPicked: i => { if (i === chosen) Talk.open("width", { pen: sheet.index }); else Tools.changePen(sheet.index, "width", widths[i]) }
        onHeld: i => { Tools.changePen(sheet.index, "width", widths[i]); Talk.open("width", { pen: sheet.index }) }
    }
    Switch { objectName: "straight"; width: parent.width; label: qsTr("Straight lines"); on: Tools.straight; onTurned: v => Tools.straight = v }
    Flow {
        width: parent.width; spacing: 4
        IconButton { objectName: "addPen"; icon: "add"; label: qsTr("New pen"); available: Tools.pens.length < 12; onClicked: Tools.addPen() }
        IconButton { objectName: "removePen"; icon: "delete"; label: qsTr("Remove"); tint: Theme.danger; available: Tools.pens.length > 1; onClicked: { App.panel = ""; if (Talk.sheet.name === "pen") Talk.close(); App.removePen(sheet.index) } }
    }
}
