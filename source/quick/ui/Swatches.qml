import QtQuick
import SpeedyNote 1.0

// Colours to pick from
Grid {
    id: swatches
    property var colors: []
    property int chosen: -1
    property int size: Math.max(36, Theme.target - 8)
    property bool more: false           // one of its own can be added
    signal added()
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
            Reach { role: Accessible.RadioButton; says: qsTr("Colour %1").arg(String(parent.modelData)); on: parent.index === swatches.chosen; corner: width / 2; onPressed: swatches.picked(parent.index, parent.modelData); onHeld: swatches.held(parent.index, parent.modelData) }
            Rectangle { anchors.centerIn: parent; width: parent.width - 4; height: width; radius: width / 2; color: "transparent"; border { width: 2; color: Theme.ring } visible: parent.index === swatches.chosen }
            Rectangle { anchors.centerIn: parent; width: parent.width - 12; height: width; radius: width / 2; color: parent.modelData; border.color: Theme.dark ? "#50ffffff" : "#20000000" }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: swatches.picked(parent.index, parent.modelData); onLongPressed: { App.tick(); swatches.held(parent.index, parent.modelData) } }
        }
    }
    IconButton { objectName: "addColor"; visible: swatches.more && swatches.colors.length < 12; icon: "add"; says: qsTr("Another colour"); size: swatches.size; tint: Theme.dim; onClicked: swatches.added() }
}
