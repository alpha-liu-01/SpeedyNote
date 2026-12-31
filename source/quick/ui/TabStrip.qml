import QtQuick
import SpeedyNote 1.0

// Tabs, of one side or of both. The menu of one: hold it, or tap the one in use again. A tab can be dragged: to another place, to the
// other side, or to an edge of the page. The mouse takes it at once, a finger downwards, or after holding it.
ListView {
    id: tabs
    property int side: -1               // -1: of both
    property var carrier                // TabDrag
    readonly property real wide: Math.max(110, Math.min(190, width / Math.max(1, count)))
    readonly property int second: { const all = model; for (let i = 0; i < all.length; ++i) if (all[i].side === 1) return i; return -1 }
    readonly property bool grouped: side < 0 && second > 0
    objectName: side < 0 ? "tabs" : "tabs of " + side
    orientation: ListView.Horizontal
    boundsBehavior: Flickable.StopAtBounds
    clip: true
    interactive: contentWidth > width && (!carrier || carrier.carried < 0)
    model: { App.tab; return App.tabsOf(side) }
    currentIndex: {
        // ListView keeps its current delegate alive even while it scrolls far out of view.
        if (carrier && carrier.carried >= 0) {
            const held = model.findIndex(t => t.index === carrier.carried)
            if (held >= 0) return held
        }
        const mine = side < 0 ? App.tab : (App.tab, App.shownOn(side))
        return model.findIndex(t => t.index === mine)
    }
    highlightMoveDuration: Theme.calm
    Component.onCompleted: if (carrier) carrier.add(tabs)
    Component.onDestruction: if (carrier) carrier.remove(tabs)
    /// Before which of its tabs a dragged one would come; its count: after the last
    function placeOf(x) { return Math.max(0, Math.min(count, Math.round((x + contentX - originX) / wide))) }
    delegate: Item {
        id: tab
        required property var modelData
        required property int index
        readonly property int number: modelData.index
        readonly property bool on: number === App.tab                                   // in use
        readonly property bool seen: on || (App.split && modelData.shown)               // or on the other side
        readonly property bool begins: tabs.grouped && index === tabs.second            // those of the second side
        property bool lifted: false         // held long enough
        property bool moved: false
        objectName: "tab" + number
        width: tabs.wide; height: tabs.height
        opacity: tabs.carrier && tabs.carrier.carried === number ? 0.4 : lifted ? 0.7 : 1
        function press() { if (on) App.askAboutTab(number, mapToItem(null, 0, 0), width); else App.tab = number }
        Reach { role: Accessible.PageTab; says: tab.modelData.name; on: tab.on; corner: Theme.tabRadius; onPressed: tab.press(); onHeld: App.askAboutTab(tab.number, tab.mapToItem(null, 0, 0), tab.width); onActiveFocusChanged: if (activeFocus) tabs.positionViewAtIndex(tab.index, ListView.Contain) }
        // Joined with what is below, or a pill in the row
        Rectangle { visible: tab.seen && Theme.joinedTabs; anchors { fill: parent; topMargin: 8; bottomMargin: -8 } radius: Theme.tabRadius; color: tab.on ? Theme.side : "transparent"; border.color: Theme.outline }
        Rectangle { visible: tab.seen && !Theme.joinedTabs; anchors { fill: parent; topMargin: 7; bottomMargin: 7; leftMargin: 2; rightMargin: 2 } radius: Theme.tabRadius; color: tab.on ? Theme.chosen : "transparent"; border { width: tab.on ? 0 : 1; color: Theme.outline } }
        Rectangle { visible: !tab.seen && tab.index + 1 < tabs.count && !tabs.model[tab.index + 1].shown; anchors { right: parent.right; verticalCenter: parent.verticalCenter } width: 1; height: 18; color: Theme.outline }
        Rectangle { objectName: "sides"; visible: tab.begins; x: -1; anchors.verticalCenter: parent.verticalCenter; width: 3; height: 28; radius: 1.5; color: Theme.accent }
        Label {
            anchors { left: parent.left; leftMargin: 14; right: parent.right; rightMargin: shut.visible ? 42 : 14; verticalCenter: parent.verticalCenter }
            text: tab.modelData.name; elide: Text.ElideRight; horizontalAlignment: Text.AlignLeft
            color: tab.on ? Theme.tabInk : tab.seen ? Theme.text : Theme.dim
            weight: tab.on && !Theme.joinedTabs ? Theme.marked : Font.Normal
        }
        TapHandler { onTapped: tab.press(); onLongPressed: { App.tick(); tab.lifted = true } }
        TapHandler { acceptedButtons: Qt.RightButton; acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad; onTapped: App.askAboutTab(tab.number, tab.mapToItem(null, 0, 0), tab.width) }
        TapHandler { acceptedButtons: Qt.MiddleButton; acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad; onTapped: App.closeTab(tab.number) }
        PointHandler {
            onActiveChanged: {
                if (active) tab.moved = false
                else if (tab.lifted && !tab.moved) App.askAboutTab(tab.number, tab.mapToItem(null, 0, 0), tab.width)
                tab.lifted = false
            }
        }
        component Carried: DragHandler {
            target: null
            grabPermissions: PointerHandler.CanTakeOverFromAnything
            onActiveChanged: if (tabs.carrier) {
                if (active) {
                    tab.moved = true
                    tabs.carrier.take(tab.number, tab.modelData.name, centroid.scenePosition)
                } else tabs.carrier.drop()
            }
            onCanceled: if (tabs.carrier) tabs.carrier.cancel()
            onCentroidChanged: if (active && tabs.carrier) tabs.carrier.over(centroid.scenePosition)
        }
        Carried { acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad | PointerDevice.Stylus; dragThreshold: 8 }
        Carried { acceptedDevices: PointerDevice.TouchScreen; xAxis.enabled: tab.lifted || !tabs.interactive; dragThreshold: tab.lifted ? 6 : 14 }
        IconButton { id: shut; objectName: "close"; icon: "close"; says: qsTr("Close"); visible: tab.on || (tabs.side >= 0 && tab.seen); size: 44; tint: Theme.dim; anchors { right: parent.right; verticalCenter: parent.verticalCenter } onClicked: App.closeTab(tab.number) }
    }
}
