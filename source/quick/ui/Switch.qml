import QtQuick
import SpeedyNote 1.0

// A line of text with something that is on or off
Item {
    id: line
    property string label
    property bool on: false
    signal turned(bool on)
    height: Math.max(Theme.target, words.height + 8)
    Label { id: words; anchors { left: parent.left; right: knob.left; rightMargin: 12; verticalCenter: parent.verticalCenter } text: line.label; wrapMode: Text.Wrap }
    Knob { id: knob; on: line.on; anchors { right: parent.right; verticalCenter: parent.verticalCenter } }
    Reach { role: Accessible.CheckBox; says: line.label; on: line.on; corner: Theme.itemRadius; onPressed: line.turned(!line.on) }
    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: line.turned(!line.on) }
}
