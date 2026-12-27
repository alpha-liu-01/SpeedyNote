import QtQuick
import SpeedyNote 1.0

// The canvas, with tabs above it and the tray on it
Item {
    id: page
    readonly property int bar: 50 + App.insetTop

    Rectangle { anchors.fill: parent; color: Theme.around; visible: App.tabs.length === 0 }
    Item {
        objectName: "canvases"          // AppWindow puts them here
        anchors { fill: parent; topMargin: page.bar }
    }

    Tray { id: tray; topLimit: page.bar }
    SelectionMenu { topLimit: page.bar + 12 }

    Surface {                           // which page
        visible: App.paged
        x: tray.edge === "left" ? parent.width - width - 14 - App.insetRight : 14 + App.insetLeft
        y: parent.height - height - 14 - App.insetBottom
        width: number.width + 28; height: 38; radius: Theme.trayRadius
        Label { id: number; anchors.centerIn: parent; text: App.pageNumber + " / " + App.pageCount; size: Theme.small; weight: Theme.marked }
    }
    Surface {                           // what the user should know
        id: notice
        property string hidden: ""
        visible: App.notice !== "" && App.notice !== hidden
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 66 + App.insetBottom }
        width: Math.min(parent.width - 28, words.implicitWidth + 70); height: words.height + 24
        Label { id: words; x: 16; y: 12; width: parent.width - 66; wrapMode: Text.Wrap; text: App.notice }
        IconButton { icon: "close"; says: qsTr("Close"); size: 40; anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter } onClicked: notice.hidden = App.notice }
    }

    TabRow { width: parent.width; height: page.bar }
    Menu {
        objectName: "more"
        x: parent.width - width - 10 - App.insetRight; y: page.bar + 8
        open: App.panel === "more"
        entries: {
            const all = []
            if (App.unnamed) all.push({ icon: "rename", text: qsTr("Give it a name"), key: "name" })
            if (App.paged && !App.readOnly) all.push({ icon: "add", text: qsTr("Add a page"), key: "page" })
            if (App.canPaste) all.push({ icon: "paper", text: qsTr("Paste"), key: "paste" })
            all.push({ icon: "laser", text: qsTr("Laser pointer"), key: "laser", on: Tools.tool === "laser" })
            all.push({ icon: "overview", text: qsTr("Whole width"), key: "width" })
            all.push({ icon: "look", text: qsTr("Look"), key: "look" })
            all.push({ icon: "back", text: qsTr("Old interface"), key: "old" })
            return all
        }
        onChosen: (index, key) => {
            App.panel = ""
            if (key === "name") App.giveName()
            else if (key === "page") App.run("document.add_page")
            else if (key === "paste") App.run("edit.paste")
            else if (key === "laser") Tools.pick("laser")
            else if (key === "width") App.run("zoom.fit_width")
            else if (key === "look") App.openSheet("look")
            else if (key === "old") App.useOldUi()
        }
    }
}
