import QtQuick
import SpeedyNote 1.0

// Widths to pick from, as dots
Grid {
    id: dots
    property var widths: []
    property int chosen: -1
    property bool hollow: false         // an eraser
    property int size: Math.max(36, Theme.target - 8)
    signal picked(int index)
    signal held(int index)
    readonly property real most: Math.max.apply(null, dots.widths.concat([1]))
    spacing: Theme.tight
    Repeater {
        model: dots.widths
        Item {
            id: dot
            required property real modelData
            required property int index
            readonly property bool on: index === dots.chosen
            objectName: "width" + index
            width: dots.size; height: dots.size
            Reach { role: Accessible.RadioButton; says: qsTr("Width %1").arg(Number(dot.modelData).toLocaleString(Qt.locale(), "f", 1)); on: dot.on; onPressed: dots.picked(dot.index); onHeld: dots.held(dot.index) }
            Back { anchors { fill: parent; margins: 1 } radius: Math.min(Theme.buttonRadius, height / 2); on: dot.on; pressed: tap.pressed; hovered: hover.hovered }
            Rectangle {
                anchors.centerIn: parent
                width: Math.max(3, 24 * Math.sqrt(dot.modelData / dots.most)); height: width; radius: width / 2
                readonly property color ink: dot.on ? Theme.chosenInk : Theme.text
                color: dots.hollow ? "transparent" : ink
                border { width: dots.hollow ? 1.5 : 0; color: ink }
            }
            HoverHandler { id: hover }
            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: dots.picked(dot.index); onLongPressed: { App.tick(); dots.held(dot.index) } }
        }
    }
}
