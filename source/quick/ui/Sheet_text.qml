import QtQuick
import SpeedyNote 1.0

// Asks for one line of text: title, text, and value to begin with
Column {
    id: sheet
    property var values: ({})
    onValuesChanged: { input.text = values.value || ""; input.selectAll() }
    function begin() { input.forceActiveFocus() }
    // With what a keyboard is still putting together (Chinese, or a word that it may correct)
    readonly property string written: input.text.slice(0, input.cursorPosition) + input.preeditText + input.text.slice(input.cursorPosition)
    readonly property string wrong: Talk.sheet.name === "text" ? Talk.wrongWith(written) : ""
    readonly property bool ready: wrong === "" && (!values.needed || written.trim() !== "")
    function done() { if (ready) Talk.answer(0, written) }
    spacing: 12
    Label { width: parent.width; wrapMode: Text.Wrap; text: sheet.values.title || ""; size: Theme.large; weight: Theme.strong }
    Label { width: parent.width; wrapMode: Text.Wrap; visible: text !== ""; text: sheet.values.text || ""; color: Theme.dim }
    Rectangle {
        width: parent.width; height: 44; radius: Theme.fieldRadius; color: Theme.sunken
        border { width: input.activeFocus ? 2 : Theme.fieldOutlined ? 1 : 0; color: input.activeFocus ? Theme.accent : Theme.outline }
        TextInput {
            id: input
            objectName: "answer"
            anchors { fill: parent; leftMargin: 12; rightMargin: 12 }
            verticalAlignment: TextInput.AlignVCenter
            color: Theme.text; selectionColor: Theme.accent; selectedTextColor: Theme.accentInk
            font: { Theme.number; return Theme.font(Theme.normal, Font.Normal) }
            clip: true; selectByMouse: true; activeFocusOnTab: true
            Accessible.role: Accessible.EditableText
            Accessible.name: sheet.values.title || ""
            EnterKey.type: Qt.EnterKeyDone
            onAccepted: sheet.done()
        }
    }
    Label { objectName: "wrong"; width: parent.width; wrapMode: Text.Wrap; visible: text !== ""; text: sheet.wrong; size: Theme.small; color: Theme.danger }
    Row {
        anchors.right: parent.right; spacing: Theme.gap; topPadding: 4
        Button { objectName: "cancel"; main: false; label: qsTranslate("QPlatformTheme", "Cancel"); onClicked: Talk.close() }
        Button { objectName: "ok"; label: qsTranslate("QPlatformTheme", "OK"); available: sheet.ready; onClicked: sheet.done() }
    }
}
