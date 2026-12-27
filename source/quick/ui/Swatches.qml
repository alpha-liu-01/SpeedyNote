import QtQuick
import SpeedyNote 1.0

// Colours to pick from
Grid {
    id: swatches
    property var colors: []
    property int chosen: -1
    property int size: Math.max(36, Theme.target - 8)
    signal picked(int index, color c)
    signal held(int index, color c)
    spacing: Theme.tight
    Repeater {
        model: swatches.colors
        Item {
            required property color modelData
            required property int index
            objectName: "color" + index
            width: swatches.size; height: swatches.size
            Accessible.role: Accessible.RadioButton
            Accessible.name: String(modelData)
            Rectangle { anchors.centerIn: parent; width: parent.width - 4; height: width; radius: width / 2; color: "transparent"; border { width: 2; color: Theme.ring } visible: parent.index === swatches.chosen }
            Rectangle { anchors.centerIn: parent; width: parent.width - 12; height: width; radius: width / 2; color: parent.modelData; border.color: Theme.dark ? "#50ffffff" : "#20000000" }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: swatches.picked(parent.index, parent.modelData); onLongPressed: swatches.held(parent.index, parent.modelData) }
        }
    }
}
