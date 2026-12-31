import QtQuick
import SpeedyNote 1.0

// The open notebooks, where there is no row of tabs. With two panes each has its own, at the name of that side.
Menu {
    id: menu
    objectName: "tabs"
    required property Item carrier
    property real homeX: 8              // below the name of the first side
    property real homeY: 8
    property real lowerX: homeX         // the lower one, if they are on top of each other
    readonly property bool other: App.split && App.side === 1
    x: Math.max(8, Math.min(!other ? homeX : App.stacked ? lowerX : App.panes[1].area.x + 10, parent.width - width - 8))
    y: Math.max(8, Math.min(other && App.stacked ? App.panes[1].area.y + Theme.target + 20 : homeY, parent.height - height - 8 - Form.insetBottom))
    // Keep an edge of the page reachable even when long names fill a phone's width.
    most: Math.max(56, parent.height - homeY - Form.insetBottom - (App.canSplit ? 80 : 8))
    open: App.panel === "tabs"
    readonly property var all: (App.tab, App.tabsOf(App.split ? App.side : -1))
    readonly property int second: App.split ? -1 : all.findIndex(t => t.side === 1)      // there are two, but no room for them
    entries: {
        const list = all.map(t => ({ leading: grip, text: t.name, on: t.index === App.tab, close: true, key: "tab", tab: t.index, side: t.side }))
        if (second > 0) list.splice(second, 0, { text: "" })
        list.push({ text: "" })
        if (App.split) list.push({ icon: "beside", text: qsTr("To the other side"), key: "beside" })
        else if (App.canSplit && second < 0) list.push({ icon: "beside", text: qsTr("Open beside"), key: "split" })
        list.push({ icon: "home", text: qsTr("Open another"), key: "open" }, { icon: "add", text: qsTr("New notebook"), key: "new" })
        return list
    }
    onChosen: (index, key) => {
        const tab = entries[index].tab
        App.panel = ""
        if (key === "tab") App.tab = tab
        else if (key === "beside") App.openBeside(App.tab)
        else if (key === "split") App.run("view.split_right")
        else if (key === "open") App.showLauncher()
        else App.newNotebook(false)
    }
    onClosed: index => App.closeTab(entries[index].tab)

    // Only the grip takes a drag. The rest of a row still scrolls the list or selects the tab.
    Component {
        id: grip
        Item {
            id: handle
            readonly property var entry: parent.option
            objectName: "tabGrip" + entry.tab
            Grid {
                anchors.centerIn: parent; columns: 2; spacing: 4
                Repeater { model: 6; Rectangle { width: 4; height: 4; radius: 2; color: handle.entry.on ? Theme.chosenInk : Theme.dim } }
            }
            DragHandler {
                target: null; dragThreshold: 5
                grabPermissions: PointerHandler.CanTakeOverFromAnything
                onActiveChanged: {
                    if (active) {
                        App.tick()
                        menu.carrier.take(handle.entry.tab, handle.entry.text, centroid.scenePosition, menu)
                    } else menu.carrier.drop()
                }
                onCentroidChanged: if (active) menu.carrier.over(centroid.scenePosition)
                onCanceled: menu.carrier.cancel()
            }
        }
    }

    // Test the actual rows, including the scroll offset and the separator between sides.
    function insertion(point) {
        const p = mapFromItem(null, point)
        if (!contains(p)) return null
        for (let i = 0; i < entries.length; ++i) {
            const e = entries[i]
            if (e.key !== "tab") continue
            const row = entryAt(i)
            const y = row.mapFromItem(null, point).y
            if (y < 0 || y > row.height) continue
            const after = y > row.height / 2
            const next = entries[i + (after ? 1 : 0)]
            const top = row.mapToItem(carrier, 0, after ? row.height : 0)
            return { side: e.side, before: next && next.side === e.side ? next.tab : -1,
                     mark: Qt.rect(top.x, top.y - 2, row.width, 4) }
        }
        return { side: -1 } // over a menu action, never over the canvas behind it
    }
}
