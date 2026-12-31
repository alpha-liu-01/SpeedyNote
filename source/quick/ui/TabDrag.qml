import QtQuick
import SpeedyNote 1.0

// A tab that is dragged: where it would go, and its name at the finger
Item {
    id: drag
    objectName: "tabDrag"
    property Item room                  // of the panes
    property int carried: -1            // number of the tab
    property string name
    property point at
    property var strips: []
    property Item menu: null            // on phones and in the pens layout
    // Where it would go: a place in a strip, a side, or an edge
    property var strip: null
    property int before: -1             // number of a tab, -1: at the end
    property int side: -1
    property string edge
    property rect shown                 // in this item
    function add(strip) { strips = strips.concat([strip]) }
    function remove(strip) { strips = strips.filter(s => s !== strip) }

    function take(number, called, point, fromMenu) {
        menu = fromMenu || null
        carried = number; name = called; over(point)
    }
    function cancel() {
        carried = -1; menu = null; strip = null; side = -1; edge = ""
    }
    Connections {
        target: App
        function onTabsChanged() { drag.cancel() } // the indices may now name other notebooks
        function onPanelChanged() { if (drag.menu && !drag.menu.open) drag.cancel() }
    }
    function over(point) {
        if (carried < 0) return
        at = mapFromItem(null, point)
        strip = null; side = -1; edge = ""; before = -1
        if (menu) {
            const slot = menu.insertion(point)
            if (slot) {
                if (slot.side >= 0) {
                    strip = menu; side = slot.side; before = slot.before; shown = slot.mark
                }
                return
            }
        }
        for (const s of strips) {
            const p = s.mapFromItem(null, point)
            if (!s.visible || p.x < 0 || p.x > s.width || p.y < 0 || p.y > s.height) continue
            let place = s.placeOf(p.x)
            const all = s.model, corner = s.mapToItem(drag, place * s.wide - s.contentX + s.originX, 0)
            strip = s
            side = s.side >= 0 ? s.side : place > 0 ? all[place - 1].side : 0
            before = place < all.length && all[place].side === side ? all[place].index : -1
            shown = Qt.rect(corner.x - 2, corner.y + 6, 4, s.height - 12)
            return
        }
        const p = room.mapFromItem(null, point), w = room.width, h = room.height, corner = room.mapToItem(drag, 0, 0)
        const area = a => Qt.rect(corner.x + a.x, corner.y + a.y, a.width, a.height)
        if (p.x < 0 || p.y < 0 || p.x > w || p.y > h || !App.canSplit) return
        if (App.split) {
            for (const pane of App.panes) {
                const a = pane.area
                if (p.x >= a.x && p.x <= a.x + a.width && p.y >= a.y && p.y <= a.y + a.height) { side = pane.side; shown = area(a) }
            }
            if (side >= 0 && App.shownOn(side) === carried) side = -1
            return
        }
        // The nearest edge, unless it is in the middle
        const ways = []
        if (App.fits(false)) ways.push(["left", p.x / w], ["right", 1 - p.x / w])
        if (App.fits(true)) ways.push(["top", p.y / h], ["bottom", 1 - p.y / h])
        ways.sort((a, b) => a[1] - b[1])
        if (ways.length === 0 || ways[0][1] > 0.36) return
        edge = ways[0][0]
        shown = area(edge === "left" ? Qt.rect(0, 0, w / 2, h) : edge === "right" ? Qt.rect(w / 2, 0, w / 2, h) : edge === "top" ? Qt.rect(0, 0, w, h / 2) : Qt.rect(0, h / 2, w, h / 2))
    }
    function drop() {
        const number = carried, to = side, next = before, at = edge, fromMenu = menu !== null
        cancel()
        if (number < 0) return
        if (fromMenu && (to >= 0 || at !== "")) App.panel = ""
        // Later: the tab that is held belongs to a list that is made anew
        if (at !== "") Qt.callLater(() => App.dropAt(number, at))
        else if (to >= 0) Qt.callLater(() => App.moveTab(number, to, next))
    }
    // Reach tabs outside the visible part of a long row or menu without lifting the pen.
    Timer {
        interval: 24; repeat: true
        running: drag.carried >= 0 && drag.strip !== null
        onTriggered: {
            const vertical = !!drag.menu
            const view = vertical ? drag.menu.viewport : drag.strip
            if (!view) return
            const p = view.mapFromItem(drag, drag.at)
            const pos = vertical ? p.y : p.x, length = vertical ? view.height : view.width
            const zone = Math.min(36, length / 4)
            const by = pos < zone ? pos - zone : pos > length - zone ? pos - length + zone : 0
            if (!by) return
            const low = vertical ? view.originY : view.originX
            const current = vertical ? view.contentY : view.contentX
            const high = low + (vertical ? view.contentHeight : view.contentWidth) - length
            const to = Math.max(low, Math.min(high, current + by / 2))
            if (current === to || high <= low) return
            if (vertical) view.contentY = to
            else view.contentX = to
            drag.over(drag.mapToItem(null, drag.at))
        }
    }
    Rectangle {
        objectName: "dropMark"
        visible: drag.carried >= 0 && (drag.side >= 0 || drag.edge !== "")
        x: drag.shown.x; y: drag.shown.y; width: drag.shown.width; height: drag.shown.height
        radius: drag.strip ? 2 : 12
        color: Theme.accent; opacity: drag.strip ? 1 : 0.25
    }
    Surface {
        visible: drag.carried >= 0
        deep: true
        width: Math.min(220, called.implicitWidth + 32); height: 40; radius: Theme.trayRadius
        x: Math.max(4, Math.min(drag.width - width - 4, drag.at.x - width / 2)); y: Math.max(4, Math.min(drag.height - height - 4, drag.at.y - height - 18))
        Label { id: called; anchors.centerIn: parent; width: Math.min(implicitWidth, 188); elide: Text.ElideRight; text: drag.name }
    }
}
