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
    SelectionMenu { enabled: page.used; leftLimit: page.leftLimit; rightLimit: page.rightLimit; topLimit: page.tabbed ? page.bar + 12 : 66 + Form.insetTop }
    Surface {                           // what the user should know
        id: notice
        property string hidden: ""
        enabled: page.used
        visible: App.notice !== "" && App.notice !== hidden
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: (Form.layout === "phone" ? 130 : 66) + Form.insetBottom }
        width: Math.min(parent.width - 28, 640, words.implicitWidth + 70); height: words.height + 24
        Label { id: words; x: 16; y: 12; width: parent.width - 66; wrapMode: Text.Wrap; text: App.notice }
        IconButton { icon: "close"; says: qsTr("Close"); size: 44; anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter } onClicked: notice.hidden = App.notice }
    }
}
