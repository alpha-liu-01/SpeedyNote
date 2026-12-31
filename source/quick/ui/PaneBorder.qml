import QtQuick
import SpeedyNote 1.0

// Between two panes. The mouse and the pen take it anywhere, fingers at the handle, which reaches over the pages for them.
Item {
    id: border
    objectName: "border"
    property Item room
    readonly property rect one: App.panes[0].area
    readonly property bool flat: App.stacked
    readonly property bool held: line.active || grip.active
    x: flat ? 0 : one.x + one.width; y: flat ? one.y + one.height : 0
    width: flat ? room.width : 10; height: flat ? 10 : room.height
    visible: App.split

    component Drag: DragHandler {
        property real from: 0
        target: null; dragThreshold: 1; margin: 0
        onActiveChanged: if (active) from = App.share
        onActiveTranslationChanged: if (active) App.share = from + (border.flat ? activeTranslation.y / (border.room.height - App.between - 10) : activeTranslation.x / (border.room.width - 10))
    }
    Rectangle { anchors.fill: parent; color: Theme.bar }
    Rectangle {
        anchors.centerIn: parent
        width: border.flat ? 56 : 4; height: border.flat ? 4 : 56; radius: 2
        color: border.held ? Theme.accent : Theme.dim; opacity: border.held || over.hovered ? 1 : 0.6
    }
    HoverHandler { id: over; cursorShape: border.flat ? Qt.SplitVCursor : Qt.SplitHCursor }
    Drag { id: line }
    TapHandler { onDoubleTapped: App.share = 0.5 }
    Reach {
        says: qsTr("Border between the two sides"); role: Accessible.Slider
        Keys.onPressed: event => {
            const less = border.flat ? Qt.Key_Up : Qt.Key_Left, more = border.flat ? Qt.Key_Down : Qt.Key_Right
            if (event.key !== less && event.key !== more) return
            event.accepted = true
            App.share += event.key === less ? -0.05 : 0.05
        }
    }
    Item {                              // for fingers
        objectName: "borderGrip"
        property bool onlyForFingers: true
        anchors.centerIn: parent
        width: border.flat ? 96 : 44; height: border.flat ? 44 : 96
        Drag { id: grip; acceptedDevices: PointerDevice.TouchScreen }
        TapHandler { acceptedDevices: PointerDevice.TouchScreen; onDoubleTapped: App.share = 0.5 }
    }
}
