import QtQuick
import SpeedyNote 1.0

Rectangle {
    id: field
    height: 44; radius: Theme.fieldRadius; color: Theme.sunken
    border { width: input.activeFocus ? 2 : Theme.fieldOutlined ? 1 : 0; color: input.activeFocus ? Theme.accent : Theme.outline }
    Icon { x: 12; anchors.verticalCenter: parent.verticalCenter; name: "search"; size: 20; color: Theme.dim }
    TextInput {
        id: input
        objectName: "search"
        anchors { fill: parent; leftMargin: 42; rightMargin: 12 }
        verticalAlignment: TextInput.AlignVCenter
        color: Theme.text; selectionColor: Theme.accent; selectedTextColor: Theme.accentInk
        font: { Theme.number; return Theme.font(Theme.normal, Font.Normal) }
        clip: true; selectByMouse: true
        text: Library.text
        onTextEdited: Library.text = text
        Keys.onEscapePressed: { Library.text = ""; focus = false }
    }
    Label { x: 42; width: parent.width - 54; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter; visible: input.text === "" && !input.activeFocus; text: qsTr("Search notebooks"); color: Theme.dim }
}
