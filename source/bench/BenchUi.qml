// What --bench-pan shows in Qt Quick: a canvas, and the kinds of UI that will be on it
// (alpha3 4.4). Not the real UI. "launcher": 500 notebooks to flick through; "sheet":
// a list that is pulled up over the page; "tray": tools that open and close.
import QtQuick
import SpeedyNote 1.0
import "qrc:/quick"

Item {
    id: root
    property bool launcherShown: false
    property bool trayOpen: false
    property real sheetPos: 0  // 0 hidden .. 1 fully up
    function flick(speed) { launcher.item.view.flick(0, speed) }

    CanvasView { objectName: "canvas"; anchors.fill: parent; visible: !root.launcherShown }

    // ----- Tray -----
    Item {
        id: tray
        property int chosen: 1
        visible: !root.launcherShown
        anchors.horizontalCenter: parent.horizontalCenter
        y: 24
        width: 12 * 56 + 24
        height: root.trayOpen ? 152 : 64
        Behavior on height { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
        Rectangle { anchors { fill: parent; margins: -1; topMargin: 2; bottomMargin: -4 } radius: 33; color: "#22000000" }
        Rectangle { anchors.fill: parent; radius: 32; color: "#f7f8f9"; border.color: "#c8ccd0" }
        Item {
            anchors.fill: parent
            clip: true
            Row {
                x: 12; y: 8; spacing: 8
                Repeater {
                    model: ["\u270e", "\u2712", "\u25ac", "\u25d0", "\u2b1a", "\u2197", "\u25a6", "T", "\u2315", "\u21b6", "\u21b7", "\u22ef"]
                    Rectangle {
                        required property int index
                        required property string modelData
                        width: 48; height: 48; radius: 24
                        color: index === tray.chosen ? "#3daee9" : "transparent"
                        Text { anchors.centerIn: parent; text: parent.modelData; font.pixelSize: 24; color: parent.index === tray.chosen ? "white" : "#232629" }
                        TapHandler { onTapped: { tray.chosen = parent.index; root.trayOpen = !root.trayOpen } }
                    }
                }
            }
            Row {
                x: 12; y: 80; spacing: 8
                opacity: root.trayOpen ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 180 } }
                Repeater {
                    model: ["#232629", "#da4453", "#f67400", "#fdbc4b", "#27ae60", "#1d99f3", "#8e44ad", "#7f8c8d"]
                    Rectangle { required property string modelData; width: 48; height: 48; radius: 24; color: modelData; border.color: "#30000000" }
                }
            }
        }
    }

    // ----- Sheet -----
    Item {
        id: sheet
        width: Math.min(parent.width, 720)
        height: parent.height * 0.6
        anchors.horizontalCenter: parent.horizontalCenter
        y: parent.height - height * root.sheetPos
        visible: root.sheetPos > 0
        Rectangle { anchors { fill: parent; margins: -3; bottomMargin: -40 } radius: 23; color: "#20000000" }
        Rectangle { anchors { fill: parent; bottomMargin: -40 } radius: 20; color: "#fcfcfc" }
        Text { x: 24; y: 28; text: "Pages"; font { pixelSize: 22; weight: Font.DemiBold } color: "#232629" }
        ListView {
            anchors { fill: parent; topMargin: 70 }
            clip: true
            model: 400
            delegate: Item {
                id: row
                required property int index
                width: ListView.view.width; height: 88
                Rectangle {
                    x: 24; y: 6; width: 56; height: 76; color: "white"; border.color: "#c8ccd0"
                    Image { anchors { fill: parent; margins: 1 } source: "image://thumbs/" + (row.index % 97); asynchronous: true; sourceSize: Qt.size(320, 320); fillMode: Image.PreserveAspectCrop }
                }
                Text { x: 100; y: 20; text: "Page " + (row.index + 1); font.pixelSize: 17; color: "#232629" }
                Text { x: 100; y: 46; text: "Heading of this page, " + (row.index * 13 % 60) + " strokes"; font.pixelSize: 13; color: "#7f8c8d" }
                Rectangle { x: 24; y: 87; width: parent.width - 48; height: 1; color: "#e3e5e7" }
            }
        }
    }

    // ----- Launcher -----
    Loader {
        id: launcher
        anchors.fill: parent
        active: root.launcherShown
        sourceComponent: Rectangle {
            property alias view: grid
            color: "#eff0f1"
            Text { x: 24; y: 18; text: "Notebooks"; font { pixelSize: 28; weight: Font.DemiBold } color: "#232629" }
            GridView {
                id: grid
                anchors { fill: parent; topMargin: 72; leftMargin: 16; rightMargin: 16 }
                clip: true
                cellWidth: Math.floor(width / Math.max(2, Math.floor(width / 190))); cellHeight: 250
                model: 500; cacheBuffer: 1000; reuseItems: true
                flickDeceleration: 1500; maximumFlickVelocity: 8000
                delegate: Item {
                    id: card
                    required property int index
                    width: grid.cellWidth; height: grid.cellHeight
                    Rectangle { anchors { fill: parent; margins: 8; topMargin: 11; bottomMargin: 5 } radius: 13; color: "#18000000" }
                    Rectangle {
                        anchors { fill: parent; margins: 8 }
                        radius: 12; color: "white"; border.color: "#d5d8db"
                        Image { anchors { fill: parent; margins: 1; bottomMargin: 58; topMargin: 6 } source: "image://thumbs/" + (card.index % 97); asynchronous: true; fillMode: Image.PreserveAspectCrop; sourceSize: Qt.size(320, 320) }
                        Text { x: 12; y: parent.height - 50; width: parent.width - 44; text: "Lecture notes " + (card.index + 1); elide: Text.ElideRight; font.pixelSize: 15; color: "#232629" }
                        Text { x: 12; y: parent.height - 27; text: (card.index % 28 + 1) + " Dec \u00b7 " + (card.index * 7 % 240 + 1) + " pages"; font.pixelSize: 12; color: "#7f8c8d" }
                    }
                }
            }
        }
    }
}
