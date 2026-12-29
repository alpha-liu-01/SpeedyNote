import QtQuick
import SpeedyNote 1.0

// Signs for a formula, as they look
Surface {
    id: menu
    property var groups: []             // of { signs: [[what is shown, what is written, name]] }
    property bool open: false
    property real most: 300
    property real widest: 400
    readonly property int cell: Math.max(44, Theme.target)
    readonly property int across: Math.max(4, Math.min(8, Math.floor((widest - 16) / cell)))
    signal chosen(string latex)
    visible: opacity > 0; solid: open; deep: true
    opacity: open ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: Theme.quick } }
    width: across * cell + 16; height: Math.min(most, all.height + 16)
    Flickable {
        x: 8; y: 8; width: parent.width - 16; height: parent.height - 16
        contentHeight: all.height; interactive: contentHeight > height + 1; clip: interactive; boundsBehavior: Flickable.StopAtBounds
        Column {
            id: all
            width: parent.width
            Repeater {
                model: menu.visible ? menu.groups : []
                Column {
                    id: group
                    required property var modelData
                    required property int index
                    width: all.width
                    Rectangle { visible: group.index > 0; width: parent.width; height: 1; color: Theme.outline }
                    Flow {
                        width: parent.width
                        Repeater {
                            model: group.modelData
                            SignButton { required property var modelData; objectName: "sign " + modelData[1]; size: menu.cell; shows: modelData[0]; says: modelData[2] || modelData[1]; onClicked: menu.chosen(modelData[1]) }
                        }
                    }
                }
            }
        }
    }
}
