import QtQuick
import SpeedyNote 1.0

// The two layouts for writing, as little pictures
Row {
    id: tiles
    property var value
    signal picked(string v)
    spacing: 12
    Repeater {
        model: [["tray", qsTr("Tabs and tray")], ["pens", qsTr("Pens at the edge")]]
        Item {
            id: tile
            required property var modelData
            readonly property bool on: tiles.value === modelData[0]
            readonly property bool tray: modelData[0] === "tray"
            readonly property bool atLeft: Form.side === "left"
            objectName: "layout " + modelData[0]
            width: Math.min(230, (tiles.width - 12) / 2); height: 119 + name.height
            Rectangle {
                id: frame
                width: parent.width; height: 112; radius: Math.min(12, Theme.radius); color: Theme.around; border { width: tile.on ? 2 : 1; color: tile.on ? Theme.accent : Theme.outline } clip: true
                Rectangle { visible: tile.tray; x: 2; y: 2; width: parent.width - 4; height: 16; color: Theme.bar; topLeftRadius: 9; topRightRadius: 9
                    Repeater { model: 3; Rectangle { required property int index; x: 10 + index * 40; y: 4; width: 34; height: 9; radius: 3; color: index === 0 ? Theme.chosen : Theme.outline } } }
                Rectangle { x: parent.width * 0.2; y: tile.tray ? 30 : 10; width: parent.width * 0.6; height: parent.height - y - 2; color: "white"
                    Repeater { model: tile.tray ? 5 : 7; Rectangle { required property int index; x: 10; y: 18 + index * 11; width: parent.width - 20; height: 1; color: "#cfd6de" } } }
                Rectangle { visible: tile.tray; anchors.horizontalCenter: parent.horizontalCenter; y: 23; width: parent.width * 0.5; height: 17; radius: Math.min(8, Theme.trayRadius); color: Theme.surface; border { width: 1; color: Theme.outline }
                    Row { anchors.centerIn: parent; spacing: 7; Repeater { model: 6; Rectangle { required property int index; width: 6; height: 6; radius: 3; color: index === 0 ? Theme.accent : Theme.dim } } } }
                Repeater { model: tile.tray ? [] : ["#232629", "#1d6fd0", "#da4453", "#fdbc4b", "#7ddb8f"]
                    Rectangle { required property string modelData; required property int index; width: index === 1 ? 34 : 26; height: 9; radius: 4; x: tile.atLeft ? 2 : frame.width - width - 2; y: 20 + index * 15; color: modelData; border { width: 1; color: Theme.outline } } }
            }
            Label { id: name; y: 119; width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; text: tile.modelData[1]; color: tile.on ? Theme.accentText : Theme.text; size: Theme.small; weight: tile.on ? Theme.marked : Font.Normal }
            Reach { role: Accessible.RadioButton; says: tile.modelData[1]; on: tile.on; corner: Math.min(12, Theme.radius); onPressed: tiles.picked(tile.modelData[0]) }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: tiles.picked(tile.modelData[0]) }
        }
    }
}
