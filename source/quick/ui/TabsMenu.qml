import QtQuick
import SpeedyNote 1.0

// The open notebooks, where there is no row of tabs
Menu {
    objectName: "tabs"
    open: App.panel === "tabs"
    entries: App.tabs.map((name, i) => ({ icon: "notebook", text: name, on: i === App.tab, close: true, key: "tab" }))
        .concat([{ text: "" }, { icon: "home", text: qsTr("Open another"), key: "open" }, { icon: "add", text: qsTr("New notebook"), key: "new" }])
    onChosen: (index, key) => {
        App.panel = ""
        if (key === "tab") App.tab = index
        else if (key === "open") App.showLauncher()
        else App.newNotebook(false)
    }
    onClosed: index => App.closeTab(index)
}
