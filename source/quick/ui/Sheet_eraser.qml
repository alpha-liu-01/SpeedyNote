import QtQuick
import SpeedyNote 1.0

// What the eraser takes away, and how large it is
Column {
    id: sheet
    property var values: ({})
    spacing: 4
    Repeater {
        model: [qsTr("Whole strokes"), qsTr("Only what it touches"), qsTr("Strokes in a loop"), qsTr("What is inside a loop")]
        Item {
            id: line
            required property string modelData
            required property int index
            readonly property bool on: Tools.eraserMode === index
            objectName: "mode" + index
            width: sheet.width; height: Math.max(46, words.height + 14)
            Back { anchors.fill: parent; radius: Theme.itemRadius; on: line.on; pressed: tap.pressed }
            Label { id: words; x: 14; width: parent.width - 28; wrapMode: Text.Wrap; anchors.verticalCenter: parent.verticalCenter; text: line.modelData; color: line.on ? Theme.chosenInk : Theme.text }
            Reach { role: Accessible.RadioButton; says: line.modelData; on: line.on; corner: Theme.itemRadius; onPressed: Tools.eraserMode = line.index }
            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: Tools.eraserMode = line.index }
        }
    }
    Widths {
        objectName: "widths"
        visible: Tools.widths.length > 0
        topPadding: 6; anchors.horizontalCenter: parent.horizontalCenter
        size: 48; columns: Math.floor((sheet.width + 4) / (size + 4)); hollow: true
        widths: Tools.widths; chosen: Tools.width
        onPicked: i => { if (i === Tools.width) Talk.open("width", { index: i }); else Tools.pickWidth(i) }
        onHeld: i => { Tools.pickWidth(i); Talk.open("width", { index: i }) }
    }
}
