import QtQuick
import SpeedyNote 1.0

// What a line of handwriting really says: a small card below it. Closed by a press on the page,
// which keeps what was typed
Item {
    id: root
    property real topLimit: 12
    property real leftLimit: 0
    property real rightLimit: 0
    readonly property real floor: height - Form.insetBottom - Form.keyboard - 12
    readonly property real under: Ink.line.y + Ink.line.height + Ink.lifted + 10      // if the page hadn't moved
    property var choice: ({})
    property var unsure: []
    Connections {
        target: Ink
        function onOpenChanged() { if (Ink.open) root.begin() }
        function onFinish() { Ink.done(field.text) }
    }
    Component.onCompleted: if (Ink.open) begin()
    function begin() {
        field.text = Ink.text
        look()
        // the first word it wasn't sure of, or the end
        field.cursorPosition = unsure.length > 0 ? unsure[0].from + unsure[0].length : field.length
        field.forceActiveFocus(Qt.PopupFocusReason)
    }
    function look() { unsure = Ink.unsure(field.text); choice = Ink.choices(field.text, field.cursorPosition) }
    function take(word) {
        const from = choice.from, text = field.text
        field.text = text.slice(0, from) + word + text.slice(from + choice.length)
        field.cursorPosition = from + word.length
        look()
    }
    readonly property real lack: Ink.open && Form.keyboard > 0 ? Math.max(0, Math.min(under + card.height - floor, under - 10 - Ink.line.height - topLimit)) : 0
    onLackChanged: Ink.lift(lack)

    Surface {
        id: card
        objectName: "inkCard"
        visible: Ink.open
        deep: true
        width: Math.min(430, root.width - root.leftLimit - root.rightLimit - 24); height: inside.height + 30
        x: Math.max(12 + root.leftLimit, Math.min(root.width - root.rightLimit - width - 12, Ink.line.x))
        y: {
            const below = Ink.line.y + Ink.line.height + 10
            if (below + height <= root.floor) return Math.max(root.topLimit, below)
            const above = Ink.line.y - height - 10
            return above >= root.topLimit ? above : Math.max(root.topLimit, root.floor - height)
        }
        Column {
            id: inside
            x: 16; y: 16; width: parent.width - 32; spacing: 10
            Rectangle {
                width: parent.width; height: 48; radius: Math.min(Theme.fieldRadius, 12); color: Theme.sunken
                border { width: field.activeFocus ? 2 : Theme.fieldOutlined ? 1 : 0; color: field.activeFocus ? Theme.accent : Theme.outline }
                TextInput {
                    id: field
                    objectName: "inkText"
                    anchors { fill: parent; leftMargin: 14; rightMargin: 14 }
                    verticalAlignment: TextInput.AlignVCenter
                    color: Theme.text; selectionColor: Theme.accent; selectedTextColor: Theme.accentInk
                    font: Theme.font(18, Font.Normal)
                    clip: true; selectByMouse: true; activeFocusOnTab: true
                    Accessible.role: Accessible.EditableText
                    Accessible.name: qsTr("What the handwriting says")
                    EnterKey.type: Qt.EnterKeyDone
                    onTextEdited: root.look()
                    onCursorPositionChanged: root.look()
                    Keys.onReturnPressed: Ink.done(text)
                    Keys.onEnterPressed: Ink.done(text)
                    Keys.onShortcutOverride: event => { if (event.key === Qt.Key_Escape) event.accepted = true }
                    Keys.onEscapePressed: Ink.cancel()
                    Repeater {          // dots under the words it wasn't sure of
                        model: root.unsure
                        Row {
                            required property var modelData
                            readonly property rect from: { field.contentWidth; field.width; field.cursorPosition; return field.positionToRectangle(modelData.from) }
                            readonly property rect to: { field.contentWidth; field.width; field.cursorPosition; return field.positionToRectangle(modelData.from + modelData.length) }
                            x: from.x; y: field.height - 11; spacing: 2.6
                            Repeater { model: Math.max(1, Math.round((parent.to.x - parent.from.x) / 5)); Rectangle { width: 2.4; height: 2.4; radius: 1.2; color: Theme.danger } }
                        }
                    }
                }
            }
            Flow {
                width: parent.width; spacing: 8; visible: root.choice.words !== undefined
                Repeater {
                    model: root.choice.words || []
                    Rectangle {
                        id: chip
                        required property string modelData
                        readonly property bool on: field.text.slice(root.choice.from, root.choice.from + root.choice.length) === modelData
                        objectName: "inkChoice " + modelData
                        width: Math.max(44, word.width + 28); height: 44; radius: Math.min(Theme.chipRadius, 22)
                        color: on ? Theme.chosen : "transparent"
                        border { width: on ? 0 : 1; color: Theme.outline }
                        Label { id: word; anchors.centerIn: parent; text: chip.modelData; color: chip.on ? Theme.chosenInk : Theme.text }
                        Reach { says: chip.modelData; onPressed: root.take(chip.modelData) }
                        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: root.take(chip.modelData) }
                    }
                }
            }
            Item {
                width: parent.width; height: Math.max(44, hint.height)
                Label { id: hint; anchors.verticalCenter: parent.verticalCenter; width: parent.width - ready.width - 12; wrapMode: Text.Wrap; text: field.text.trim() === "" ? qsTr("Without any text, it isn't writing.") : qsTr("Your ink stays as it is."); color: Theme.dim; size: Theme.small }
                Button { id: ready; objectName: "inkDone"; anchors { right: parent.right; verticalCenter: parent.verticalCenter } label: qsTr("Done"); onClicked: Ink.done(field.text) }
            }
        }
    }
}
