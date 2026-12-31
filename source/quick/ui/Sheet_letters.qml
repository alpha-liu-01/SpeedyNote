import QtQuick
import SpeedyNote 1.0

// How text looks: of "typing", "box" or "new"
Column {
    id: sheet
    property var values: ({})
    readonly property string of: values.of || "typing"
    spacing: 12
    Label { text: sheet.of === "box" ? qsTr("Text box") : qsTr("Text"); size: Theme.large; weight: Theme.strong }
    Letters { id: letters; width: parent.width; of: sheet.of }
    Item {
        visible: sheet.of === "box" && (letters.look.background || "") !== ""
        width: parent.width; height: see.height
        Label { id: word; anchors.verticalCenter: parent.verticalCenter; text: qsTr("How dense") }
        Slider { id: see; anchors { left: word.right; leftMargin: 12; right: parent.right } says: word.text; from: 0.1; value: letters.look.opacity || 0; onMoved: v => Words.change("box", "opacity", v) }
    }
    Switch { objectName: "border"; visible: sheet.of === "box"; width: parent.width; label: qsTr("Frame"); on: letters.look.border === true; onTurned: on => Words.change("box", "border", on) }
    Segments {
        visible: sheet.of === "box"
        width: parent.width; says: qsTr("Alignment")
        choices: [["left", qsTr("Left")], ["center", qsTr("Centred")], ["right", qsTr("Right")]]
        value: letters.look.align || "left"; onPicked: v => Words.change("box", "align", v)
    }
}
