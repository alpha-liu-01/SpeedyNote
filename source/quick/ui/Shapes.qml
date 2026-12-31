import QtQuick
import SpeedyNote 1.0

// What pen and marker pull open instead of writing. The one that is on, tapped again: they write
Grid {
    id: shapes
    property int size: Math.max(36, Theme.target - 4)
    spacing: 0
    Repeater {
        model: [["line", qsTr("Straight line")], ["arrow", qsTr("Arrow")], ["rectangle", qsTr("Rectangle")], ["ellipse", qsTr("Ellipse")], ["triangle", qsTr("Triangle")], ["polygon", qsTr("Polygon: draw it, and its sides become straight")]]
        IconButton {
            required property var modelData
            objectName: modelData[0]; size: shapes.size; icon: modelData[0]; says: modelData[1]
            on: Tools.shape === modelData[0]
            onClicked: Tools.shape = on ? "" : modelData[0]
        }
    }
}
