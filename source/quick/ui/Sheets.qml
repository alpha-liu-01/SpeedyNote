import QtQuick
import SpeedyNote 1.0

// Hosts what comes up from below: one at a time, whichever App.sheet names. Pulled down, or tapped beside, it closes.
Item {
    id: host
    objectName: "sheets"
    readonly property bool open: App.sheet.name !== undefined
    property var values: ({})           // stay while it slides away
    property real pulled: 0
    // Above the keyboard; Android says how high that is in pixels of the screen
    readonly property real keyboard: !Qt.inputMethod.visible ? 0
        : Math.max(0, Qt.inputMethod.keyboardRectangle.height / (Qt.platform.os === "android" ? Screen.devicePixelRatio : 1) - App.insetBottom)
    visible: open || body.shown > 0
    Connections { target: App; function onSheetChanged() { if (App.sheet.name !== undefined) { host.values = App.sheet; inside.source = ""; inside.source = "Sheet_" + App.sheet.name + ".qml" } } }

    Rectangle {
        property bool solid: host.open
        anchors.fill: parent
        color: "black"
        opacity: host.open ? 0.32 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.calm } }
        TapHandler { enabled: host.open; onTapped: App.closeSheet() }
        WheelHandler {}
    }
    Surface {
        id: body
        objectName: "sheet"
        readonly property real tall: Math.min(host.height - App.insetTop - 12, (inside.item ? inside.item.implicitHeight : 100) + 44 + App.insetBottom)
        deep: true
        solid: host.open
        radius: Theme.sheetRadius
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width, 480)
        height: tall + 40               // its lower corners aren't seen
        // Both move it, but the window's own height doesn't
        property real shown: host.open ? 1 : 0
        property real up: tall - host.pulled + host.keyboard
        y: host.height + 50 - (up + 50) * shown
        Behavior on shown { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        Behavior on up { enabled: !pull.active && body.shown > 0; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        TapHandler {}
        Item {
            width: parent.width; height: 28
            Rectangle { anchors.centerIn: parent; width: 36; height: 4; radius: 2; color: Theme.dim; opacity: 0.6 }
            DragHandler {
                id: pull
                target: null; margin: 12
                onTranslationChanged: if (active) host.pulled = Math.max(0, activeTranslation.y)
                onActiveChanged: if (!active) { if (host.pulled > 80) App.closeSheet(); host.pulled = 0 }
            }
        }
        Flickable {                     // for windows lower than what is in it, such as a phone held sideways
            x: 20; y: 28; width: parent.width - 40; height: body.tall - 28 - App.insetBottom
            contentHeight: inside.height + 16; interactive: contentHeight > height + 1; clip: interactive
            boundsBehavior: Flickable.StopAtBounds
            Loader { id: inside; width: parent.width; enabled: host.open; onLoaded: item.values = host.values }
        }
    }
}
