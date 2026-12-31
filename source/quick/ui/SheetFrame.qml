import QtQuick
import SpeedyNote 1.0

// A sheet with Sheet_<name>.qml in it: from below where there is little room, else in the middle. Follows when the
// window changes from one to the other. Tapped beside, or pulled down, it closes.
FocusScope {
    id: frame
    property int number: 0
    property var values: ({})
    property bool open: false
    property real pulled: 0
    readonly property bool below: Form.narrow || Form.low
    readonly property bool onTop: { const all = parent ? parent.frames : []; return open && all.length > 0 && all[all.length - 1] === frame }
    anchors.fill: parent
    enabled: onTop
    Component.onCompleted: {
        inside.setSource("Sheet_" + values.name + ".qml")
        open = true
        forceActiveFocus()
        if (inside.item && inside.item.begin) inside.item.begin()
        else if (Form.keys) nextItemInFocusChain().forceActiveFocus(Qt.TabFocusReason)
    }
    onOnTopChanged: if (onTop) forceActiveFocus()
    function leave() { open = false; gone.start() }
    Timer { id: gone; interval: 300; onTriggered: frame.destroy() }
    Keys.onEscapePressed: Talk.close()
    Keys.onBackPressed: Talk.close()

    Rectangle {
        property bool solid: frame.open
        anchors.fill: parent
        color: "black"
        opacity: frame.open ? 0.32 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.calm } }
        // A tap on the sheet itself comes here, too, if nothing there wants it
        TapHandler { enabled: frame.onTop; onTapped: point => { if (!body.contains(body.mapFromItem(null, point.scenePosition))) Talk.close() } }
        WheelHandler {}
    }
    Surface {
        id: body
        objectName: "sheet"
        readonly property int handle: frame.below ? 28 : 20
        readonly property real room: frame.height - Form.insetTop - 12 - Form.keyboard - (frame.below ? 0 : 12 + Form.insetBottom)
        readonly property real safeBottom: frame.below && Form.keyboard === 0 ? Form.insetBottom : 0
        readonly property real footerSpace: actions.item ? actions.height + 16 : 0
        readonly property real wanted: (inside.item ? inside.item.implicitHeight : 100) + handle + view.padding + footerSpace + safeBottom
        readonly property real tall: Math.min(room, wanted)
        readonly property int beyond: frame.below ? 40 : 0      // its lower corners aren't seen
        deep: true
        solid: frame.open
        radius: height < 2.6 * Theme.sheetRadius ? height / 2 : Theme.sheetRadius     // one line: round, not almost
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width - (frame.below ? 0 : 32), inside.item && inside.item.wide ? inside.item.wide : 480)
        height: tall + beyond
        // Both move it, but the window's own height doesn't
        property real shown: frame.open ? 1 : 0
        property real up: frame.below ? tall + Form.keyboard - frame.pulled : tall
        opacity: frame.below ? 1 : shown
        scale: frame.below ? 1 : 0.95 + 0.05 * shown
        y: frame.below ? frame.height + 50 - (up + 50) * shown
                       : Form.insetTop + 12 + Math.max(0, (room - tall) / 2) + frame.pulled
        Behavior on shown { NumberAnimation { duration: frame.below ? 260 : Theme.quick; easing.type: Easing.OutCubic } }
        Behavior on up { enabled: !pull.active && body.shown === 1 && frame.below; NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
        TapHandler {}
        Item {
            width: parent.width; height: body.handle
            Rectangle { visible: frame.below; anchors.centerIn: parent; width: 36; height: 4; radius: 2; color: Theme.dim; opacity: 0.6 }
            DragHandler {
                id: pull
                target: null; margin: 12
                onTranslationChanged: if (active) frame.pulled = Math.max(0, activeTranslation.y)
                onActiveChanged: if (!active) { if (frame.pulled > 80) Talk.close(); frame.pulled = 0 }
            }
        }
        Flickable {                     // for windows lower than what is in it, such as a phone held sideways
            id: view
            PenScroll { scroller: view; blocked: !["book", "color", "folder", "give", "marks"].includes(frame.values.name) }
            readonly property bool fills: inside.item !== null && inside.item.fills === true      // it scrolls by itself
            y: body.handle; width: parent.width       // as wide as the sheet, or it would cut off what reaches into its edge
            readonly property int padding: actions.item ? 12 : 16
            height: Math.max(0, body.tall - y - body.safeBottom - body.footerSpace)
            contentHeight: fills ? height : inside.height + padding; interactive: contentHeight > height + 1; clip: interactive || fills
            boundsBehavior: Flickable.StopAtBounds
            Loader {
                id: inside
                x: 20; width: view.width - 40; height: view.fills ? view.height : undefined
                onLoaded: item.values = frame.values
            }
            // What is typed into is never covered
            readonly property Item typed: frame.Window.activeFocusItem
            onTypedChanged: reveal()
            onHeightChanged: reveal()
            function reveal() {
                if (!interactive || !typed || !frame.onTop) return
                for (let p = typed; p; p = p.parent) {
                    if (p !== inside) continue
                    const at = typed.mapToItem(inside, 0, 0)
                    contentY = Math.max(0, Math.min(contentHeight - height, Math.max(at.y + typed.height + 16 - height, Math.min(contentY, at.y - 16))))
                }
            }
        }
        // A sheet may keep its actions outside the scrolling area, above the keyboard and navigation bar.
        Loader {
            id: actions
            x: inside.x; width: inside.width; y: view.y + view.height
            sourceComponent: inside.item ? inside.item.footer || null : null
        }
    }
}
