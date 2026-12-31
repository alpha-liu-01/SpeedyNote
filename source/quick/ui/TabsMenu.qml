import QtQuick
import SpeedyNote 1.0

// The open notebooks, where there is no row of tabs. With two panes each has its own, at the name of that side.
Menu {
    id: menu
    objectName: "tabs"
    property real homeX: 8              // below the name of the first side
    property real homeY: 8
    property real lowerX: homeX         // the lower one, if they are on top of each other
    readonly property bool other: App.split && App.side === 1
    x: Math.max(8, Math.min(!other ? homeX : App.stacked ? lowerX : App.panes[1].area.x + 10, parent.width - width - 8))
    y: Math.max(8, Math.min(other && App.stacked ? App.panes[1].area.y + Theme.target + 20 : homeY, parent.height - height - 8 - Form.insetBottom))
    most: parent.height - homeY - 8
    open: App.panel === "tabs"
    readonly property var all: (App.tab, App.tabsOf(App.split ? App.side : -1))
    readonly property int second: App.split ? -1 : all.findIndex(t => t.side === 1)      // there are two, but no room for them
    entries: {
        const list = all.map(t => ({ icon: "notebook", text: t.name, on: t.index === App.tab, close: true, key: "tab", tab: t.index }))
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
}
