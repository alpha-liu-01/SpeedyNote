import QtQuick
import SpeedyNote 1.0

// What lies beside the pages. Moves and grows with them, as one.
Item {
    id: canvasArea
    Item {
        objectName: "desk"
        x: Cards.desk.x; y: Cards.desk.y; scale: Cards.zoom; transformOrigin: Item.TopLeft
        Repeater {
            model: Cards.pinned
            Loader {                    // made between frames, as there may be many when a page comes into view
                id: place
                required property var modelData
                asynchronous: true
                z: item ? item.z : 0
                sourceComponent: PinnedCard { modelData: place.modelData; area: canvasArea }
            }
        }
    }
    Rectangle {                         // the place that a link led to
        id: ring
        objectName: "arrived"
        readonly property bool shown: Cards.arrived.width > 0
        property rect at
        Connections { target: Cards; function onMoved() { if (ring.shown) ring.at = Cards.arrived } }
        visible: opacity > 0
        opacity: shown ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: ring.shown ? 0 : Theme.calm } }
        x: at.x - 6; y: at.y - 6; width: at.width + 12; height: at.height + 12; radius: 8
        color: "transparent"; border { width: 3; color: Theme.accent }
        SequentialAnimation on scale { running: ring.shown; NumberAnimation { from: 1.35; to: 1; duration: Theme.calm * 2; easing.type: Easing.OutCubic } }
    }
}
