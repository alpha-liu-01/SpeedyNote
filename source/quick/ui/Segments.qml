import QtQuick
import SpeedyNote 1.0

// One of a few: a raised piece in a track, or joined buttons. Below each other if the words don't fit.
Rectangle {
    id: bar
    property var choices: []            // [value, text]
    property var value
    property string says                // what is chosen here, for people who don't see it
    readonly property real wanted: { let all = 6; for (let i = 0; i < parts.count; ++i) all += parts.itemAt(i) ? parts.itemAt(i).wants : 0; return all }
    readonly property bool stacked: wanted > width + 1
    readonly property int line: Math.max(34, Theme.target - 4)
    signal picked(var v)
    implicitWidth: wanted
    implicitHeight: 6 + line * (stacked ? choices.length : 1)
    radius: Math.min(Theme.trackRadius, stacked ? 14 : height / 2)
    color: Theme.joinedButtons ? "transparent" : Theme.sunken
    border { width: Theme.trackOutlined ? 1 : 0; color: Theme.outline }
    Grid {
        anchors { fill: parent; margins: 3 }
        columns: bar.stacked ? 1 : 99
        Repeater {
            id: parts
            model: bar.choices
            Item {
                id: part
                required property var modelData
                required property int index
                readonly property bool on: modelData[0] === bar.value
                readonly property real wants: text.implicitWidth + 26
                objectName: "choice" + index
                width: bar.stacked ? bar.width - 6 : (bar.width - 6) * wants / Math.max(1, bar.wanted - 6); height: bar.line
                Rectangle {
                    anchors.fill: parent; radius: Math.max(0, Math.min(bar.radius - 3, height / 2)); visible: part.on
                    color: Theme.joinedButtons || Theme.dark ? Theme.chosen : Theme.surface
                    border { width: Theme.choiceBar ? 1 : 0; color: Theme.outline }
                    Rectangle { visible: Theme.choiceBar; anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter } width: 16; height: 3; radius: 1.5; color: Theme.accent }
                }
                Label { id: text; anchors.centerIn: parent; width: Math.min(implicitWidth, part.width - 8); elide: Text.ElideRight; text: part.modelData[1]; size: Theme.small; weight: part.on ? Theme.marked : Font.Normal; color: part.on && Theme.joinedButtons ? Theme.chosenInk : Theme.text }
                Reach { role: Accessible.RadioButton; says: (bar.says === "" ? "" : bar.says + ": ") + part.modelData[1]; on: part.on; corner: bar.radius - 3; onPressed: bar.picked(part.modelData[0]) }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: bar.picked(part.modelData[0]) }
            }
        }
    }
}
