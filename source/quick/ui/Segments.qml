import QtQuick
import SpeedyNote 1.0

// One of a few: a raised piece in a track, or joined buttons
Rectangle {
    id: bar
    property var choices: []            // [value, text]
    property var value
    signal picked(var v)
    implicitWidth: { let all = 6; for (let i = 0; i < parts.count; ++i) all += parts.itemAt(i) ? parts.itemAt(i).wants : 0; return all }
    implicitHeight: 40
    radius: Theme.trackRadius
    color: Theme.joinedButtons ? "transparent" : Theme.sunken
    border { width: Theme.trackOutlined ? 1 : 0; color: Theme.outline }
    Row {
        anchors { fill: parent; margins: 3 }
        Repeater {
            id: parts
            model: bar.choices
            Item {
                id: part
                required property var modelData
                required property int index
                readonly property bool on: modelData[0] === bar.value
                readonly property real wants: says.implicitWidth + 26
                objectName: "choice" + index
                width: (bar.width - 6) * wants / Math.max(1, bar.implicitWidth - 6); height: 34
                Rectangle {
                    anchors.fill: parent; radius: Math.max(0, bar.radius - 3); visible: part.on
                    color: Theme.joinedButtons || Theme.dark ? Theme.chosen : Theme.surface
                    border { width: Theme.choiceBar ? 1 : 0; color: Theme.outline }
                    Rectangle { visible: Theme.choiceBar; anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter } width: 16; height: 3; radius: 1.5; color: Theme.accent }
                }
                Label { id: says; anchors.centerIn: parent; text: part.modelData[1]; size: Theme.small; weight: part.on ? Theme.marked : Font.Normal; color: part.on && Theme.joinedButtons ? Theme.chosenInk : Theme.text }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: bar.picked(part.modelData[0]) }
            }
        }
    }
}
