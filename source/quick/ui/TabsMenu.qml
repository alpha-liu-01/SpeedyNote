import QtQuick
import SpeedyNote 1.0

// The open notebooks, where there is no row of tabs. With two panes, those of the second one are below a line.
Menu {
    id: menu
    objectName: "tabs"
    open: App.panel === "tabs"
    readonly property var all: (App.tab, App.tabsOf(-1))
    readonly property int second: all.findIndex(t => t.side === 1)
    entries: {
        const list = all.map(t => ({ icon: "notebook", text: t.name, on: t.index === App.tab, close: true, key: "tab", tab: t.index }))
        if (second > 0) list.splice(second, 0, { text: "" })
        list.push({ text: "" })
        if (App.canSplit && second < 0) list.push({ icon: "beside", text: qsTr("Open beside"), key: "beside" })
        list.push({ icon: "home", text: qsTr("Open another"), key: "open" }, { icon: "add", text: qsTr("New notebook"), key: "new" })
        return list
    }
    onChosen: (index, key) => {
        const tab = entries[index].tab
        App.panel = ""
        if (key === "tab") App.tab = tab
        else if (key === "beside") App.run("view.split_right")
        else if (key === "open") App.showLauncher()
        else App.newNotebook(false)
    }
    onClosed: index => App.closeTab(entries[index].tab)
}
