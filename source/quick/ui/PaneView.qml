import QtQuick
import SpeedyNote 1.0

// One of the two sides: what lies on its page, and moves with it. The canvas itself is under it.
Item {
    id: view
    required property var pane
    property Item room                  // for both
    readonly property bool first: pane.side === 0
    readonly property bool atLeft: pane.area.x <= 0
    readonly property bool atTop: pane.area.y <= 0
    readonly property bool atRight: pane.area.x + pane.area.width >= room.width - 1
    readonly property bool atBottom: pane.area.y + pane.area.height >= room.height - 1
    property real inset: 0              // the window has no bar above it
    x: pane.area.x; y: pane.area.y; width: pane.area.width; height: pane.area.height
    visible: width > 0
    Desk { anchors.fill: parent; clip: App.split; side: view.pane.side; cards: view.pane.cards }  // not over the other side
    ScrollBars {
        pane: view.pane; scroll: view.pane.scroll
        // Side by side, each has it at its outer edge
        atRight: App.split && !App.stacked ? !view.first : Form.side === "left"
        anchors {
            fill: parent
            leftMargin: view.atLeft ? Form.insetLeft : 0; rightMargin: view.atRight ? Form.insetRight : 0
            topMargin: view.atTop ? view.inset : 0; bottomMargin: view.atBottom ? Form.insetBottom : 0
        }
        under: view.atBottom && Form.layout === "phone" && !App.readOnly ? 60 : 0
    }
    Rectangle { objectName: "inUse"; visible: App.split && view.pane.used; width: parent.width; height: 2; color: Theme.accent }
}
