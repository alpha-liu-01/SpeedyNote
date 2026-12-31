import QtQuick
import SpeedyNote 1.0

// The styles, each drawn with its own colours and corners
Flow {
    id: tiles
    spacing: 12
    readonly property int across: Math.max(2, Math.min(4, Math.floor((width + 12) / 140)))
    Repeater {
        model: { Theme.dark; return Theme.styles() }
        Item {
            id: tile
            required property var modelData
            readonly property bool on: Theme.style === modelData.id
            function corner(name, most) { return Math.min(most, modelData[name] / 2) }
            objectName: "style " + modelData.id
            width: Math.floor((tiles.width - (tiles.across - 1) * 12) / tiles.across); height: 120
            Rectangle {
                width: parent.width; height: 92; radius: Math.min(12, Theme.radius); color: tile.modelData.around; border { width: tile.on ? 2 : 1; color: tile.on ? Theme.accent : Theme.outline }
                Item {
                    anchors { fill: parent; margins: 2 } clip: true
                    Rectangle { width: parent.width; height: 16; color: tile.modelData.bar; topLeftRadius: 8; topRightRadius: 8
                        Rectangle { x: 8; y: tile.modelData.joinedTabs ? 4 : 3; width: 34; height: tile.modelData.joinedTabs ? 12 : 10; radius: tile.corner("tab", 5); color: tile.modelData.joinedTabs ? tile.modelData.surface : tile.modelData.chosen } }
                    Rectangle { x: parent.width * 0.16; y: 24; width: parent.width * 0.68; height: 80; color: Theme.dark ? "#2b2d31" : "#ffffff"
                        Repeater { model: 5; Rectangle { required property int index; x: 8; y: 26 + index * 10; width: parent.width - 16 - (index === 4 ? 24 : 0); height: 2; color: Theme.dark ? "#55595f" : "#d5dae0" } } }
                    Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 21; width: 84; height: 20; radius: tile.corner("tray", 10); color: tile.modelData.surface; border { width: 1; color: tile.modelData.outlined ? tile.modelData.outline : "transparent" }
                        Rectangle { x: 3; y: 3; width: 18; height: 14; radius: tile.corner("button", 7); color: tile.modelData.chosen }
                        Repeater { model: 3; Rectangle { required property int index; x: 30 + index * 17; y: 7; width: 7; height: 7; radius: 3.5; color: tile.modelData.dim } } }
                    Rectangle { anchors { right: parent.right; bottom: parent.bottom; margins: 7 } width: 30; height: 15; radius: tile.corner("button", 7); color: tile.modelData.accent }
                }
            }
            Label { y: 98; width: parent.width; horizontalAlignment: Text.AlignHCenter; elide: Text.ElideRight; text: tile.modelData.name; color: tile.on ? Theme.accentText : Theme.text; size: Theme.small; weight: tile.on ? Theme.marked : Font.Normal }
            Reach { role: Accessible.RadioButton; says: tile.modelData.name; on: tile.on; corner: Math.min(12, Theme.radius); onPressed: Theme.useStyle(tile.modelData.id) }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: Theme.useStyle(tile.modelData.id) }
        }
    }
}
