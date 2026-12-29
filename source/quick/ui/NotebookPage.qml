import QtQuick
import SpeedyNote 1.0

// The canvas, and on it one of three layouts. What belongs to a place on the paper is here, the rest is in the layout.
Item {
    id: page
    property bool used: true            // nothing else is in front
    property bool wanted: true          // or it will be soon
    readonly property bool tabbed: Form.layout === "tray"
    readonly property int bar: 50 + Form.insetTop
    readonly property int sideWidth: 320 + (Form.side === "left" ? Form.insetLeft : Form.insetRight)
    property real shown: tabbed && App.sidebar && App.paged ? 1 : 0         // how far the sidebar is out
    readonly property real beside: Form.roomy ? shown * sideWidth : 0       // else it lies over the page
    readonly property real leftLimit: Form.side === "left" ? beside : 0
    readonly property real rightLimit: Form.side === "left" ? 0 : beside
    Behavior on shown { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
    Connections { target: App; function onCanvasPressed() { if (!Form.roomy) App.sidebar = false } }

    Rectangle { anchors.fill: parent; color: Theme.around; visible: App.tabs.length === 0 }
    Item {
        objectName: "canvases"          // AppWindow puts them here
        anchors { fill: parent; topMargin: page.tabbed ? page.bar : 0; leftMargin: page.leftLimit; rightMargin: page.rightLimit }
    }
    Binding {                           // of the canvas: what one goes to is shown below that
        target: App; property: "covered"
        value: Math.max(page.tabbed ? 84 : 66 + Form.insetTop, finder.active ? finder.y + finder.height + 8 - (page.tabbed ? page.bar : 0) : 0)
    }
    ScrollBars {
        id: scrolling
        enabled: page.used
        x: page.leftLimit + Form.insetLeft; width: parent.width - page.leftLimit - page.rightLimit - Form.insetLeft - Form.insetRight
        y: page.tabbed ? page.bar : Form.insetTop; height: parent.height - y - Form.insetBottom
        under: Form.layout === "phone" && !App.readOnly ? 60 : 0
    }
    Loader {
        id: layout
        active: page.wanted
        anchors.fill: parent
        enabled: page.used
        sourceComponent: page.tabbed ? tray : Form.layout === "pens" ? pens : phone
        Component { id: tray; TrayLayout { book: page } }
        Component { id: pens; PensLayout {} }
        Component { id: phone; PhoneLayout {} }
    }
    // Search and layers, where the sidebar doesn't have them. The layout has made room for neither, so they lie on it.
    Loader {
        id: finder
        active: Find.open && !(page.tabbed && App.sidebar && App.paged)
        enabled: page.used
        readonly property real room: page.width - page.leftLimit - page.rightLimit - Form.insetLeft - Form.insetRight - 16
        x: page.leftLimit + Form.insetLeft + 8 + (room - width) / 2; y: page.tabbed ? page.bar + 8 : Form.insetTop + 8
        width: Math.min(700, room)
        sourceComponent: FindBar {}
    }
    Loader {
        id: layers
        objectName: "layersPanel"
        active: App.layersOpen && !Form.narrow && !Form.low
        enabled: page.used
        x: Form.side === "left" ? page.width - page.rightLimit - Form.insetRight - width - 12 : page.leftLimit + Form.insetLeft + 12
        y: page.tabbed ? page.bar + 12 : Form.insetTop + 8 + Theme.target + 10
        sourceComponent: Surface {
            width: 280; height: list.height + 20
            LayerList { id: list; x: 14; y: 8; width: parent.width - 28; closes: true; most: page.height - layers.y - 110 - Form.insetBottom; onClosed: App.layersOpen = false }
        }
    }
    SelectionMenu { anchors.fill: parent; enabled: page.used; leftLimit: page.leftLimit; rightLimit: page.rightLimit; topLimit: page.tabbed ? page.bar + 12 : 66 + Form.insetTop }
    TextBar { anchors.fill: parent; enabled: page.used; leftLimit: page.leftLimit + Form.insetLeft; rightLimit: page.rightLimit + Form.insetRight; topLimit: page.tabbed ? page.bar + App.covered : 66 + Form.insetTop }
    Surface {                           // what the user should know
        id: notice
        objectName: "notice"
        enabled: page.used
        visible: App.notice !== ""
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: Math.max(Form.layout === "phone" ? 158 : 66, Form.keyboard + 66) + Form.insetBottom }
        readonly property bool under: act.visible && width < 480      // the button below the words
        readonly property real beside: act.visible && !under ? act.width : 0
        width: Math.min(parent.width - 28, 680, words.implicitWidth + (act.visible ? act.width : 0) + 74); height: words.height + 24 + (under ? act.height : 0)
        Label { id: words; x: 16; y: 12; width: notice.width - 66 - notice.beside; wrapMode: Text.Wrap; text: App.notice }
        IconButton { id: act; objectName: "act"; visible: label !== ""; label: App.noticeAction; tint: Theme.accentText; x: notice.under ? 6 : notice.width - 46 - width; y: notice.under ? notice.height - height - 4 : (notice.height - height) / 2; onClicked: App.actOnNotice() }
        IconButton { objectName: "closeNotice"; icon: "close"; says: qsTr("Close"); size: 44; anchors { right: parent.right; rightMargin: 4 } y: notice.under ? 2 : (notice.height - height) / 2; onClicked: App.closeNotice() }
    }
    Loader { active: App.debugs; anchors { fill: parent; topMargin: page.bar } sourceComponent: Item { DebugPanel {} } }
}
