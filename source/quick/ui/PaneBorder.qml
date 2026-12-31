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
    readonly property real span: Math.max(1, flat ? room.height - App.between - height : room.width - width)
    readonly property real extent: flat ? one.height : one.width
    x: flat ? 0 : one.x + one.width; y: flat ? one.y + one.height : 0
    width: flat ? room.width : 10; height: flat ? 10 : room.height
    visible: App.split

    component Drag: DragHandler {
        property real from: 0
        target: null; dragThreshold: 1
        // Start at the visible divider, even if a rotation has clamped the saved share.
        onActiveChanged: if (active) from = border.extent
        onActiveTranslationChanged: if (active) {
            const next = from + (border.flat ? activeTranslation.y : activeTranslation.x)
            const centre = centroid.device.type === PointerDevice.TouchScreen && Math.abs(next - border.span / 2) <= 6
            App.share = centre ? 0.5 : next / border.span
        }
    }
    Rectangle { anchors.fill: parent; color: Theme.bar }
    Rectangle {
        anchors.centerIn: parent
        width: border.flat ? 72 : 5; height: border.flat ? 5 : 72; radius: 2.5
        color: border.held ? Theme.accent : Theme.dim; opacity: border.held || over.hovered ? 1 : 0.6
    }
    HoverHandler { id: over; cursorShape: border.flat ? Qt.SplitVCursor : Qt.SplitHCursor }
    Drag { id: line }
    TapHandler { onDoubleTapped: App.share = 0.5 }
    Reach {
        says: qsTr("Border between the two sides"); role: Accessible.Slider
        onPressed: App.share = 0.5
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
        // Shift up when tabs sit immediately below the divider so their buttons remain usable.
        anchors.verticalCenterOffset: border.flat && App.between > 0 ? -22 : 0
        width: border.flat ? 136 : 56; height: border.flat ? 56 : 136
        Drag { id: grip; acceptedDevices: PointerDevice.TouchScreen; dragThreshold: 4 }
        TapHandler { acceptedDevices: PointerDevice.TouchScreen; onDoubleTapped: App.share = 0.5 }
    }
    Loader {
        active: border.held
        x: border.flat ? (border.width - width) / 2 : border.width + 14
        y: border.flat ? -height - 56 : (border.height - height) / 2 - 90
        sourceComponent: Rectangle {
            objectName: "splitRatio"
            readonly property int percent: Math.round(100 * border.extent / border.span)
            width: ratio.implicitWidth + 24; height: 36; radius: Theme.itemRadius
            color: Theme.surface; border.color: Theme.outline
            Label { id: ratio; anchors.centerIn: parent; text: parent.percent + "%  /  " + (100 - parent.percent) + "%" }
        }
    }
}
