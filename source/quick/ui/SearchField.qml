import QtQuick
import SpeedyNote 1.0

// `typed` with each letter; `shown` is what somebody else wants to be in it

Rectangle {
    id: field
    property string hint: ""
    property string shown: ""
    signal typed(string text)
    signal entered(bool back)           // Shift: the other way
    function edit() { input.forceActiveFocus(Qt.ShortcutFocusReason); input.selectAll() }
    onShownChanged: if (input.text !== shown) input.text = shown
    height: 44; radius: Theme.fieldRadius; color: Theme.sunken
    border { width: input.activeFocus ? 2 : Theme.fieldOutlined ? 1 : 0; color: input.activeFocus ? Theme.accent : Theme.outline }
    Icon { x: 12; anchors.verticalCenter: parent.verticalCenter; name: "search"; size: 20; color: Theme.dim }
    TextInput {
        id: input
        objectName: "search"
        anchors { fill: parent; leftMargin: 42; rightMargin: wipe.visible ? 44 : 12 }
        verticalAlignment: TextInput.AlignVCenter
        color: Theme.text; selectionColor: Theme.accent; selectedTextColor: Theme.accentInk
        font: { Theme.number; return Theme.font(Theme.normal, Font.Normal) }
        clip: true; selectByMouse: true
        activeFocusOnTab: true
        Accessible.role: Accessible.EditableText
        Accessible.name: field.hint
        onTextEdited: field.typed(text)
        EnterKey.type: Qt.EnterKeySearch
        Keys.onReturnPressed: event => field.entered((event.modifiers & Qt.ShiftModifier) !== 0)
        Keys.onEnterPressed: event => field.entered((event.modifiers & Qt.ShiftModifier) !== 0)
        Keys.onShortcutOverride: event => { if (event.key === Qt.Key_Escape && text !== "") event.accepted = true }
        Keys.onEscapePressed: event => { if (text === "") event.accepted = false; else { text = ""; field.typed("") } }
    }
    Label { x: 42; width: parent.width - 54; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter; visible: input.text === "" && !input.activeFocus; text: field.hint; color: Theme.dim }
    IconButton { id: wipe; visible: input.text !== ""; icon: "close"; says: qsTr("Clear"); size: 44; tint: Theme.dim; anchors.right: parent.right; onClicked: { input.text = ""; field.typed("") } }
}
