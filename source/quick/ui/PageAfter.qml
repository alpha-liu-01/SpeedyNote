import QtQuick
import SpeedyNote 1.0

// "After page [ 12 ]": a number that is typed
Item {
    id: line
    property int count: 0
    readonly property int page: { const n = parseInt(input.text); return n >= 1 && n <= count ? n : 0 }
    signal entered()
    height: 44
    Label { id: words; anchors.verticalCenter: parent.verticalCenter; text: qsTr("After page") }
    Rectangle {
        anchors { left: words.right; leftMargin: 12 }
        width: 90; height: 44; radius: Theme.fieldRadius; color: Theme.sunken
        border { width: input.activeFocus ? 2 : Theme.fieldOutlined ? 1 : 0; color: input.text !== "" && line.page === 0 ? Theme.danger : input.activeFocus ? Theme.accent : Theme.outline }
        TextInput {
            id: input
            objectName: "after"
            anchors { fill: parent; leftMargin: 12; rightMargin: 12 }
            verticalAlignment: TextInput.AlignVCenter; inputMethodHints: Qt.ImhDigitsOnly; maximumLength: 6
            color: Theme.text; selectionColor: Theme.accent; selectedTextColor: Theme.accentInk
            font: { Theme.number; return Theme.font(Theme.normal, Font.Normal) }
            clip: true; selectByMouse: true; activeFocusOnTab: true
            Accessible.role: Accessible.EditableText
            Accessible.name: words.text
            onAccepted: if (line.page > 0) line.entered()
        }
    }
    Label { anchors { left: words.right; leftMargin: 114; verticalCenter: parent.verticalCenter } text: qsTr("of %1").arg(line.count); color: Theme.dim }
}
