import QtQuick
import SpeedyNote 1.0

// One from a list, for a setting: title, key, and choices as [value, text]
Column {
    id: sheet
    property var values: ({})
    readonly property var now: values.key ? Options.value(values.key) : undefined
    Label { width: parent.width; wrapMode: Text.Wrap; text: sheet.values.title || ""; size: Theme.large; weight: Theme.strong; bottomPadding: 8 }
    Repeater {
        model: sheet.values.choices || []
        Item {
            id: line
            required property var modelData
            required property int index
            readonly property bool on: modelData[0] === sheet.now
            objectName: "choice" + index
            width: sheet.width; height: 48
            function go() { Options.set(sheet.values.key, modelData[0]); Talk.close() }
            Back { anchors { fill: parent; leftMargin: -8; rightMargin: -8 } radius: Theme.itemRadius; pressed: tap.pressed }
            Icon { visible: line.on; anchors.verticalCenter: parent.verticalCenter; name: "check"; color: Theme.accentText }
            Label { x: 34; width: parent.width - x; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter; text: line.modelData[1]; weight: line.on ? Theme.marked : Font.Normal }
            Reach { role: Accessible.RadioButton; says: line.modelData[1]; on: line.on; corner: Theme.itemRadius; onPressed: line.go() }
            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: line.go() }
        }
    }
}
