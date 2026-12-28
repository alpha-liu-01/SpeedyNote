import QtQuick
import SpeedyNote 1.0

// The one window: the launcher slides over the notebook, menus and sheets lie on both
Item {
    id: root
    focus: true
    Keys.onEscapePressed: {
        if (App.panel !== "") App.panel = ""
        else if (App.sheet.name !== undefined) App.closeSheet()
        else if (App.page === "launcher") App.showNotebook()
    }

    NotebookPage {
        id: notebook
        anchors.fill: parent
        visible: launcher.away > 0       // under the launcher, the canvas needn't paint
    }
    LauncherPage {
        id: launcher
        width: parent.width; height: parent.height
        property real away: App.page === "launcher" ? 0 : 1    // not x, which changes with the window too
        x: -width * away
        visible: away < 1
        Behavior on away { enabled: root.width > 0 && App.tabs.length > 0; NumberAnimation { duration: 280; easing.type: Easing.OutCubic } }
    }

    // What the canvas asks for, such as cut and copy
    Menu {
        id: menu
        objectName: "menu"
        z: 1
        open: App.panel === "canvas"
        onOpenChanged: if (!open) App.chooseFromMenu(-1)    // nothing, if one was chosen before
        onChosen: index => { App.chooseFromMenu(index); App.panel = "" }
        Connections {
            target: App
            function onMenuRequested(entries, at) {
                menu.entries = entries.map(e => ({ text: e.text, off: !e.enabled }))
                menu.x = Qt.binding(() => Math.max(8, Math.min(at.x, root.width - menu.width - 8)))
                menu.y = Qt.binding(() => Math.max(8, Math.min(at.y, root.height - menu.height - 8)))
                App.panel = "canvas"
            }
        }
    }
    Sheets { z: 2; anchors.fill: parent }
}
