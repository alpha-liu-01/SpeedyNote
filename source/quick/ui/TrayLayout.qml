import QtQuick
import SpeedyNote 1.0

// Tabs, a floating tray, and a sidebar that can stay open. For tablets held sideways and desktops.
Item {
    id: root
    required property Item book
    required property Item room         // of the panes
    property var carrier
    readonly property bool sideLeft: Form.side === "left"

    Tray { id: tray; topLimit: root.book.bar; leftLimit: root.book.leftLimit; rightLimit: root.book.rightLimit }
    component Sign: PageSign {          // each side has its own, near the border if they are side by side
        readonly property rect on: pane.area
        readonly property bool atEdge: root.sideLeft ? on.x <= 0 : on.x + on.width >= root.room.width - 1
        readonly property int beside: tray.edge === Form.side && atEdge ? tray.width + 28 : 14      // not under the tray
        readonly property bool toLeft: App.split && !App.stacked ? pane.side === 1 : root.sideLeft
        x: root.room.x + (toLeft ? Math.max(on.x, root.book.leftLimit > 0 ? 0 : Form.insetLeft) + beside
                               : Math.min(on.x + on.width, root.room.width - (root.book.rightLimit > 0 ? 0 : Form.insetRight)) - width - beside)
        y: root.room.y + Math.min(on.y + on.height, root.room.height - Form.insetBottom) - height - 14
    }
    Sign { pane: App.panes[0] }
    Loader { active: App.panes[1].area.width > 0; sourceComponent: Sign { objectName: "pageSign2"; pane: App.panes[1] } }
    Item {
        id: side
        objectName: "sidebar"
        property bool solid: true
        readonly property bool open: root.book.shown > 0
        width: root.book.sideWidth; height: parent.height - y
        x: root.sideLeft ? (root.book.shown - 1) * width : parent.width - root.book.shown * width
        y: root.book.bar
        visible: open
        Rectangle { anchors.fill: parent; color: Theme.side }
        Rectangle { x: root.sideLeft ? parent.width - 1 : 0; width: 1; height: parent.height; color: Theme.outline }
        Loader {
            active: side.open
            anchors { fill: parent; leftMargin: root.sideLeft ? Form.insetLeft : 0; rightMargin: root.sideLeft ? 0 : Form.insetRight; bottomMargin: Form.insetBottom }
            sourceComponent: Contents { onWent: if (!Form.roomy) App.sidebar = false }
        }
    }
    TabRow { width: parent.width; height: root.book.bar; carrier: root.carrier; border: root.room.x + App.panes[1].area.x }
    MoreMenu { x: parent.width - width - 10 - Form.insetRight - (root.sideLeft || !App.paged ? 0 : Theme.target); y: root.book.bar + 8; most: parent.height - y - 8 }
}
