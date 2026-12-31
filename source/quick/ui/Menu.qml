import QtQuick
import SpeedyNote 1.0

// A short list that opens at the button it belongs to
Surface {
    id: menu
    property var entries: []            // { icon, text, key, on, off, close }
    property var marked: []             // paths of notebooks: their marks are on top
    property bool open: false
    property bool made: true            // false: its entries are only made with make(), before it opens
    property real most: parent.height - 16
    property Item former: null          // had the focus before, if keys are used
    readonly property alias viewport: options
    function entryAt(index) { return rows.itemAt(index) }
    readonly property bool icons: entries.some(e => e.icon !== undefined)
    signal chosen(int index, string key)
    signal closed(int index)            // of an entry with `close`
    onOpenChanged: {
        if (open && Form.keys) { former = Window.activeFocusItem; Qt.callLater(enter) }
        else if (!open) { if (former && former.enabled) former.forceActiveFocus(Qt.OtherFocusReason); former = null }
    }
    function make() { if (!made) { made = true; list.measure() } }
    function enter() { if (open) nextItemInFocusChain().forceActiveFocus(Qt.TabFocusReason) }      // its entries can have the focus now
    function step(forward) {
        const next = Window.activeFocusItem.nextItemInFocusChain(forward)
        for (let p = next; p; p = p.parent) if (p === menu) next.forceActiveFocus(forward ? Qt.TabFocusReason : Qt.BacktabFocusReason)
    }
    Keys.onUpPressed: step(false)
    Keys.onDownPressed: step(true)
    deep: true
    width: Math.min(parent.width - 16, Math.max(marked.length > 0 ? 7 * 32 + 24 : 200, list.widest + 24))
    height: Math.min(most, list.height + 12)
    visible: opacity > 0
    solid: open
    opacity: open ? 1 : 0
    scale: open ? 1 : 0.96
    transformOrigin: Item.Top
    Behavior on opacity { NumberAnimation { duration: Theme.quick } }
    Behavior on scale { NumberAnimation { duration: Theme.quick; easing.type: Easing.OutCubic } }
    Flickable {
        id: options
        PenScroll { scroller: options; blocked: menu.marked.length === 0 }
        x: 6; y: 6; width: parent.width - 12; height: parent.height - 12
        contentHeight: list.height; interactive: contentHeight > height + 1; clip: interactive; boundsBehavior: Flickable.StopAtBounds
        Column {
            id: list
            property real widest: 0
            function measure() { let w = 0; for (let i = 0; i < rows.count; ++i) if (rows.itemAt(i)) w = Math.max(w, rows.itemAt(i).wants); widest = w }
            width: parent.width
            Loader {
                active: menu.marked.length > 0; visible: active
                width: parent.width; height: active ? 52 : 0
                sourceComponent: Item {
                    MarkRow { objectName: "marks"; anchors.horizontalCenter: parent.horizontalCenter; paths: menu.marked }
                    Rectangle { y: 47; width: parent.width; height: 1; color: Theme.outline }
                }
            }
            Repeater {
                model: menu.made ? menu.entries : []
                id: rows
                Item {
                    id: entry
                    required property var modelData
                    required property int index
                    readonly property bool line: modelData.text === ""
                    readonly property bool on: modelData.on === true
                    readonly property real wants: name.x + name.implicitWidth + 12 + (modelData.close ? 44 : 0)
                    onWantsChanged: Qt.callLater(list.measure)
                    readonly property color ink: on ? Theme.chosenInk : modelData.danger ? Theme.danger : Theme.text
                    objectName: "entry" + index
                    width: list.width; height: line ? 9 : Math.max(38, Theme.target - 4)   // 44 for fingers
                    opacity: modelData.off === true ? 0.4 : 1
                    Rectangle { visible: entry.line; y: 4; width: parent.width; height: 1; color: Theme.outline }
                    Back { visible: !entry.line; anchors.fill: parent; radius: Theme.itemRadius; on: entry.on; pressed: tap.pressed; hovered: hover.hovered }
                    Icon { x: 12; anchors.verticalCenter: parent.verticalCenter; name: entry.modelData.icon || ""; filled: entry.on; size: 22; color: entry.ink }
                    Loader {
                        property var option: entry.modelData
                        width: 44; height: entry.height
                        sourceComponent: menu.open ? entry.modelData.leading || null : null
                    }
                    Label {
                        id: name
                        x: menu.icons ? 46 : 14
                        anchors.verticalCenter: parent.verticalCenter
                        text: entry.modelData.text; color: entry.ink; elide: Text.ElideRight
                        width: Math.min(implicitWidth, entry.width - x - (shut.visible ? shut.width : 8))
                    }
                    IconButton { id: shut; z: 1; visible: entry.modelData.close === true; icon: "close"; says: qsTr("Close %1").arg(entry.modelData.text); size: entry.height; tint: Theme.dim; anchors { right: parent.right; verticalCenter: parent.verticalCenter } onClicked: menu.closed(entry.index) }
                    Reach { role: Accessible.MenuItem; says: entry.modelData.text; on: entry.on; available: menu.open && !entry.line && entry.modelData.off !== true; corner: Theme.itemRadius; onPressed: menu.chosen(entry.index, entry.modelData.key || "") }
                    HoverHandler { id: hover; enabled: !entry.line }
                    TapHandler {
                        id: tap
                        enabled: menu.open && !entry.line && entry.modelData.off !== true
                        gesturePolicy: TapHandler.ReleaseWithinBounds
                        onTapped: menu.chosen(entry.index, entry.modelData.key || "")
                    }
                }
            }
        }
    }
}
