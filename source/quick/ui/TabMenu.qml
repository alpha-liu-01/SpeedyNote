import QtQuick
import SpeedyNote 1.0

// What can be done with a tab
Menu {
    id: menu
    objectName: "tabMenu"
    property int tab: -1
    open: App.panel === "tab"
    entries: {
        const all = [], number = tab
        if (App.canSplit) {
            if (App.split) {
                all.push({ icon: "beside", text: qsTr("To the other side"), key: "beside" })
            } else if (App.tabs.length > 1) {
                all.push({ icon: "beside", text: qsTr("Open beside"), key: "beside" })
            }
            all.push({ icon: "copy", text: qsTr("Open a second time beside"), key: "twice" })
            if (App.split) all.push({ icon: App.stacked ? "beside" : "stacked", text: App.stacked ? qsTr("Side by side") : qsTr("On top of each other"), key: "turn", off: !App.fits(!App.stacked) },
                { icon: "paper", text: qsTr("Only one side"), key: "merge" })
            all.push({ text: "" })
        }
        all.push({ icon: "close", text: qsTr("Close"), key: "close" })
        return all
    }
    Connections {
        target: App
        function onTabMenuRequested(number, at, wide) {
            menu.tab = number
            menu.x = Qt.binding(() => Math.max(8, Math.min(at.x, menu.parent.width - menu.width - 8)))
            menu.y = Qt.binding(() => Math.max(8, Math.min(at.y, menu.parent.height - menu.height - 8)))
            App.panel = "tab"
        }
    }
    onChosen: (index, key) => {
        const number = tab
        App.panel = ""
        if (key === "beside") App.openBeside(number)
        else if (key === "twice") App.openTwice(number)
        else if (key === "turn") App.turnPanes()
        else if (key === "merge") App.mergePanes()
        else App.closeTab(number)
    }
}
