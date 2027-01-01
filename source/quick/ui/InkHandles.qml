import QtQuick
import SpeedyNote 1.0

// A drop below the first and the last selected word. Pulled to select more or less
Item {
    id: root
    Repeater {
        model: 2
        Item {
            id: handle
            required property int index
            readonly property point at: Ink.ends.length === 2 ? Ink.ends[index] : Qt.point(0, 0)
            property bool solid: true       // see QuickInput
            objectName: index === 0 ? "inkFirst" : "inkLast"
            visible: Ink.ends.length === 2 && !App.writing
            width: 48; height: 48
            x: at.x - (index === 0 ? 36 : 12); y: at.y - 4
            Rectangle {
                x: handle.index === 0 ? 14 : 12; y: 4; width: 22; height: 22; radius: 11; color: "#1f6feb"
                Rectangle { x: handle.index === 0 ? 11 : 0; width: 11; height: 11; color: parent.color }   // its corner is at the word
            }
            DragHandler {
                target: null
                dragThreshold: 0
                property point off              // from the finger to the line above it
                onActiveChanged: {
                    if (active) { const p = handle.mapToItem(null, centroid.pressPosition.x, centroid.pressPosition.y); off = Qt.point(handle.at.x - p.x, handle.at.y - 12 - p.y) }
                    Ink.pulling = active
                }
                onCentroidChanged: if (active) { const p = centroid.scenePosition; Ink.pull(handle.index === 1, p.x + off.x, p.y + off.y) }
            }
        }
    }
}
