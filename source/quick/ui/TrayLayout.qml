import QtQuick
import SpeedyNote 1.0

// Tabs, a floating tray, and a sidebar that can stay open. For tablets held sideways and desktops.
Item {
    id: root
    required property Item book
    readonly property bool sideLeft: Form.side === "left"

    Tray { id: tray; topLimit: root.book.bar; leftLimit: root.book.leftLimit; rightLimit: root.book.rightLimit }
    PageSign {
        readonly property int beside: tray.edge === Form.side ? tray.width + 28 : 14      // not under the tray
        x: root.sideLeft ? Math.max(root.book.leftLimit, Form.insetLeft) + beside : parent.width - Math.max(root.book.rightLimit, Form.insetRight) - width - beside
        anchors { bottom: parent.bottom; bottomMargin: 14 + Form.insetBottom }
        onClicked: App.sidebar = !App.sidebar
    }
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
    TabRow { width: parent.width; height: root.book.bar }
    MoreMenu { x: parent.width - width - 10 - Form.insetRight - (root.sideLeft || !App.paged ? 0 : Theme.target); y: root.book.bar + 8; most: parent.height - y - 8 }
}
