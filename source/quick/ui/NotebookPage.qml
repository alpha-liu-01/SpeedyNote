import QtQuick
import SpeedyNote 1.0

// The canvas, and on it one of three layouts. What belongs to a place on the paper is here, the rest is in the layout.
Item {
    id: page
    property bool used: true            // nothing else is in front
    property bool wanted: true          // or it will be soon
    property int stage: 3               // since the start: what isn't seen at once comes a little later
    readonly property bool tabbed: Form.layout === "tray"
    readonly property int bar: (App.tabsHidden && tabbed ? 0 : 50) + Form.insetTop
    readonly property int sideWidth: 320 + (Form.side === "left" ? Form.insetLeft : Form.insetRight)
    property real shown: tabbed && App.sidebar && App.paged ? 1 : 0         // how far the sidebar is out
    readonly property real beside: Form.roomy ? shown * sideWidth : 0       // else it lies over the page
    readonly property real leftLimit: Form.side === "left" ? beside : 0
    readonly property real rightLimit: Form.side === "left" ? 0 : beside
    Behavior on shown { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
    Connections { target: App; function onCanvasPressed() { if (!Form.roomy) App.sidebar = false } }

    Rectangle { anchors.fill: parent; color: Theme.around; visible: App.tabs.length === 0 }
    Item {
        id: canvases
        objectName: "canvases"          // AppWindow puts them here
        anchors { fill: parent; topMargin: page.tabbed ? page.bar : 0; leftMargin: page.leftLimit; rightMargin: page.rightLimit }
    }
    Binding {                           // of the canvas: what one goes to is shown below that
        target: App; property: "covered"
        value: Math.max(page.tabbed ? 84 : 66 + Form.insetTop, finder.active ? finder.y + finder.height + 8 - (page.tabbed ? page.bar : 0) : 0)
    }
    Item {
        x: canvases.x; y: canvases.y; width: canvases.width; height: canvases.height
        enabled: page.used
        PaneView { pane: App.panes[0]; room: canvases; inset: page.tabbed ? 0 : Form.insetTop }
        Loader {
            property bool was: false
            active: App.panes[1].area.width > 0 || was
            onLoaded: was = true
            sourceComponent: PaneView { pane: App.panes[1]; room: canvases; inset: page.tabbed ? 0 : Form.insetTop }
        }
        Loader { active: App.split; anchors.fill: parent; sourceComponent: Item { PaneBorder { room: canvases } } }
        Loader {                        // the tabs of the lower pane
            active: App.between > 0
            y: App.panes[1].area.y - App.between; width: parent.width; height: App.between
            sourceComponent: Rectangle {
                property bool solid: true
                color: Theme.bar
                TabStrip { side: 1; carrier: drag; anchors { fill: parent; leftMargin: 8 + Form.insetLeft; rightMargin: 8 + Form.insetRight } }
            }
        }
    }
    // Under the system's bars, so that these can be read on every page. A bar for gestures needs none.
    component Shade: Rectangle {
        property int inset: 0
        property int deep: Math.round(inset * 1.25)
        property bool upright: true
        property bool ends: false       // the bar is at the end of it
        visible: inset > 0 && !App.fillsScreen
        readonly property color full: Qt.rgba(Theme.around.r, Theme.around.g, Theme.around.b, 0.85)
        readonly property color none: Qt.rgba(Theme.around.r, Theme.around.g, Theme.around.b, 0)
        gradient: Gradient {
            orientation: upright ? Gradient.Vertical : Gradient.Horizontal
            GradientStop { position: 0; color: ends ? none : full }
            GradientStop { position: ends ? 0.3 : 0.7; color: full }
            GradientStop { position: 1; color: ends ? full : none }
        }
    }
    Shade { objectName: "shadeTop"; inset: page.tabbed ? 0 : Form.insetTop; width: parent.width; height: deep }
    Shade { inset: Form.insetBottom >= 40 ? Form.insetBottom : 0; ends: true; y: parent.height - height; width: parent.width; height: deep }
    Shade { inset: Form.insetLeft >= 40 ? Form.insetLeft : 0; upright: false; width: deep; height: parent.height }
    Shade { inset: Form.insetRight >= 40 ? Form.insetRight : 0; upright: false; ends: true; x: parent.width - width; width: deep; height: parent.height }
    Item { id: inUse; x: canvases.x + App.pane.area.x; y: canvases.y + App.pane.area.y; width: App.pane.area.width; height: App.pane.area.height }
    Loader {
        id: layout
        active: page.wanted
        anchors.fill: parent
        enabled: page.used
        sourceComponent: page.tabbed ? tray : Form.layout === "pens" ? pens : phone
        Component { id: tray; TrayLayout { book: page; carrier: drag; room: canvases } }
        Component { id: pens; PensLayout { room: canvases; carrier: drag } }
        Component { id: phone; PhoneLayout { room: canvases; carrier: drag } }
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
    Loader {
        property bool was: false
        active: page.stage > 1 || App.selected.kind !== undefined || was
        onLoaded: was = true
        anchors.fill: parent; enabled: page.used
        sourceComponent: SelectionMenu { leftLimit: page.leftLimit; rightLimit: page.rightLimit; topLimit: page.tabbed ? page.bar + 12 : 66 + Form.insetTop }
    }
    Loader {                            // words in handwriting or a PDF
        property bool was: false
        active: Ink.ends.length > 0 || was
        onLoaded: was = true
        anchors.fill: parent; enabled: page.used
        sourceComponent: InkHandles { }
    }
    Loader {
        property bool was: false
        active: Ink.open || was
        onLoaded: was = true
        anchors.fill: parent; enabled: page.used
        sourceComponent: InkCard { leftLimit: page.leftLimit; rightLimit: page.rightLimit; topLimit: page.tabbed ? page.bar + 12 : 66 + Form.insetTop }
    }
    Loader {
        property bool was: false
        active: Remake.trying !== "" || Remake.canGoBack || was
        onLoaded: was = true
        anchors.fill: parent; enabled: page.used
        sourceComponent: RemakeBar { leftLimit: page.leftLimit + Form.insetLeft; rightLimit: page.rightLimit + Form.insetRight; topLimit: page.tabbed ? page.bar + 12 : 66 + Form.insetTop }
    }
    Loader {
        id: annotation
        readonly property real topLimit: page.tabbed ? page.bar + 12 : 66 + Form.insetTop
        property bool was: false        // stays then
        active: App.cards.open || was
        onLoaded: was = true
        enabled: page.used
        anchors.fill: parent
        sourceComponent: OpenCard { topLimit: annotation.topLimit; leftLimit: page.leftLimit + Form.insetLeft; rightLimit: page.rightLimit + Form.insetRight; area: inUse }
    }
    Surface {                           // a place on the page is wanted
        objectName: "wanted"
        enabled: page.used
        visible: App.cards.wanted !== ""
        deep: true
        radius: Theme.trayRadius
        width: Math.min(parent.width - 28, asks.implicitWidth + stop.width + 30); height: Math.max(Theme.target + 6, asks.height + 20)
        x: page.leftLimit + (parent.width - page.leftLimit - page.rightLimit - width) / 2; y: page.tabbed ? page.bar + App.covered : annotation.topLimit
        Label { id: asks; x: 18; anchors.verticalCenter: parent.verticalCenter; width: parent.width - stop.width - 30; wrapMode: Text.Wrap; text: App.cards.wanted }
        IconButton { id: stop; objectName: "stopWanted"; label: qsTr("Cancel"); tint: Theme.accentText; anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter } onClicked: App.cards.stopWaiting() }
    }
    Loader {
        property bool was: false
        active: page.stage > 2 || Words.on || was
        onLoaded: was = true
        anchors.fill: parent; enabled: page.used
        sourceComponent: TextBar { card: annotation.item ? annotation.item.box : Qt.rect(0, 0, 0, 0); leftLimit: page.leftLimit + Form.insetLeft; rightLimit: page.rightLimit + Form.insetRight; topLimit: page.tabbed ? page.bar + App.covered : 66 + Form.insetTop }
    }
    Loader {
        id: thorough
        readonly property bool besideLayers: layers.active && Form.side === "left"
        active: Thorough.reading || Thorough.state === "coming" || Thorough.state === "paused"
        enabled: page.used
        // At the corner, but not on the tools: below them, or beside them if they are at that edge
        readonly property Item tools: page.tabbed && layout.item && layout.item.tools ? layout.item.tools : null
        readonly property real corner: page.width - page.rightLimit - Form.insetRight - width - 14
        readonly property real high: besideLayers ? layers.y + layers.height + 10 : annotation.topLimit + 2
        readonly property bool meets: tools !== null && tools.visible && tools.x + tools.width > corner - 10 && tools.y < high + height + 10 && tools.y + tools.height > high - 10
        readonly property bool beside: meets && tools.height > tools.width
        x: beside ? tools.x - width - 10 : corner; y: meets && !beside ? tools.y + tools.height + 10 : high
        sourceComponent: ThoroughRing {}
    }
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
    TabMenu { }
    Loader {                            // where pages of the sidebar would go in the other notebook
        active: App.drop.target !== undefined
        sourceComponent: Item {
            Rectangle { objectName: "dropPages"; x: App.drop.mark.x; y: App.drop.mark.y; width: App.drop.mark.width; height: App.drop.mark.height; radius: 2; color: Theme.accent }
            Surface {
                deep: true; width: goes.implicitWidth + 32; height: 40; radius: Theme.trayRadius
                x: Math.max(4, Math.min(page.width - width - 4, App.drop.at.x - width / 2)); y: Math.max(4, App.drop.at.y - 62)
                Label { id: goes; anchors.centerIn: parent; text: App.drop.text }
            }
        }
    }
    TabDrag { id: drag; room: canvases; anchors.fill: parent }
    Loader { active: App.debugs; anchors { fill: parent; topMargin: page.bar } sourceComponent: Item { DebugPanel {} } }
}
