import QtQuick
import SpeedyNote 1.0

// A short list that opens at the button it belongs to
Surface {
    id: menu
    property var entries: []            // { icon, text, key, on, off, line }
    property bool open: false
    readonly property bool icons: entries.some(e => e.icon !== undefined)
    signal chosen(int index, string key)
    deep: true
    width: Math.max(200, list.widest + 24)
    height: list.height + 12
    visible: opacity > 0
    solid: open
    opacity: open ? 1 : 0
    scale: open ? 1 : 0.96
    transformOrigin: Item.Top
    Behavior on opacity { NumberAnimation { duration: Theme.quick } }
    Behavior on scale { NumberAnimation { duration: Theme.quick; easing.type: Easing.OutCubic } }
    Column {
        id: list
        property real widest: 0
        x: 6; y: 6; width: parent.width - 12
        Repeater {
            model: menu.entries
            onModelChanged: list.widest = 0
            Item {
                id: entry
                required property var modelData
                required property int index
                readonly property bool line: modelData.text === ""
                readonly property bool on: modelData.on === true
                readonly property color ink: on ? Theme.chosenInk : modelData.danger ? Theme.danger : Theme.text
                objectName: "entry" + index
                width: list.width; height: line ? 9 : Math.max(38, Theme.target - 4)
                opacity: modelData.off === true ? 0.4 : 1
                Accessible.role: Accessible.MenuItem
                Accessible.name: modelData.text
                Rectangle { visible: entry.line; y: 4; width: parent.width; height: 1; color: Theme.outline }
                Back { visible: !entry.line; anchors.fill: parent; radius: Theme.itemRadius; on: entry.on; pressed: tap.pressed; hovered: hover.hovered }
                Icon { x: 12; anchors.verticalCenter: parent.verticalCenter; name: entry.modelData.icon || ""; filled: entry.on; size: 22; color: entry.ink }
                Label {
                    x: menu.icons ? 46 : 14
                    anchors.verticalCenter: parent.verticalCenter
                    text: entry.modelData.text; color: entry.ink
                    onImplicitWidthChanged: list.widest = Math.max(list.widest, x + implicitWidth + 12)
                    Component.onCompleted: list.widest = Math.max(list.widest, x + implicitWidth + 12)
                }
                HoverHandler { id: hover; enabled: !entry.line }
                TapHandler {
                    id: tap
                    enabled: menu.open && !entry.line && entry.modelData.off !== true
                    gesturePolicy: TapHandler.ReleaseWithinBounds
                    onTapped: menu.chosen(entry.index, entry.modelData.key || "")
                }
            }
        }
    }
}
