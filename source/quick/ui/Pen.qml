import QtQuick
import SpeedyNote 1.0

// A pen that lies at the edge of the window, further in while it is in use
Item {
    id: pen
    property string shape               // pen, marker, eraser
    property color ink
    property string says
    property bool on: false
    property string edge: "left"        // or right, bottom
    property bool solid: true
    readonly property bool upright: edge === "bottom"
    signal clicked()
    signal held()
    Image {
        width: 96; height: 32
        property real out: pen.on ? 0 : pen.upright ? 32 : 30
        x: pen.upright ? (parent.width - width) / 2 : pen.edge === "left" ? -4 - out : parent.width - width + 4 + out
        y: pen.upright ? 32 + out : (parent.height - height) / 2
        Behavior on out { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutBack } }
        rotation: pen.upright ? -90 : 0
        mirror: pen.edge === "right"
        sourceSize: Qt.size(96, 32)
        source: "image://pen/1/" + pen.shape + "/" + String(pen.ink).slice(-6) + (Theme.dark ? "/dark" : "")
    }
    Reach { says: pen.says; on: pen.on; onPressed: pen.clicked(); onHeld: pen.held() }
    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: pen.clicked(); onLongPressed: { App.tick(); pen.held() } }
}
