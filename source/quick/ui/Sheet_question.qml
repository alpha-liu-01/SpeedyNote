import QtQuick
import SpeedyNote 1.0

// title, text and buttons, the first of which is the main one, unless it is the one that loses something
Column {
    id: sheet
    property var values: ({})
    spacing: 12
    Label { width: parent.width; wrapMode: Text.Wrap; text: sheet.values.title || ""; size: Theme.large; weight: Theme.strong }
    Label { width: parent.width; wrapMode: Text.Wrap; visible: text !== ""; text: sheet.values.text || ""; color: Theme.dim }
    Flow {
        width: parent.width; spacing: Theme.gap; layoutDirection: Qt.RightToLeft; topPadding: 4
        Repeater {
            model: sheet.values.buttons || []
            Button { required property string modelData; required property int index; objectName: "button" + index; label: modelData; main: index === 0 && index !== sheet.values.danger; ink: index === sheet.values.danger ? Theme.danger : main ? Theme.accentInk : Theme.accentText; onClicked: Talk.answer(index) }
        }
    }
}
