import QtQuick
import SpeedyNote 1.0

// What isn't needed while writing
Menu {
    id: more
    objectName: "more"
    property int touch: Options.value("touchGestureMode")
    Connections { target: Options; function onChanged(key) { if (key === "touchGestureMode") more.touch = Options.value(key) } }
    open: App.panel === "more"
    entries: {
        const all = []
        if (Form.choosable) all.push(Form.layout === "tray" ? { icon: "pen", text: qsTr("Pens at the edge"), key: "layout" } : { icon: "overview", text: qsTr("Tabs and tray"), key: "layout" })
        if (!App.readOnly) all.push({ icon: "rename", text: qsTr("Rename"), key: "name" })
        if (App.path !== "") all.push({ icon: "move", text: qsTr("Move to folder"), key: "move" })
        if (App.path !== "" && Shelf.hasFiles) all.push({ icon: "copy", text: qsTr("Save a copy"), key: "copy" })
        if (App.paged && !App.readOnly) all.push({ icon: "add", text: qsTr("Add a page"), key: "page" })
        if (App.canPaste) all.push({ icon: "paper", text: qsTr("Paste"), key: "paste" })
        all.push({ icon: "overview", text: qsTr("Whole width"), key: "width" })
        all.push({ icon: "hand", text: qsTr("Fingers do nothing"), key: "touch", on: touch === 0 })
        if (App.canFillScreen) all.push({ icon: "front", text: qsTr("Whole screen"), key: "screen", on: App.fillsScreen })
        all.push({ text: "" })
        all.push({ icon: "sliders", text: qsTr("Settings"), key: "settings" })
        all.push({ icon: "back", text: qsTr("Old interface"), key: "old" })
        return all
    }
    onChosen: (index, key) => {
        App.panel = ""
        if (key === "layout") App.run("view.pens_at_edge")
        else if (key === "name") App.run("file.rename")
        else if (key === "move") App.run("file.move")
        else if (key === "copy") App.run("file.save_as")
        else if (key === "page") App.run("document.add_page")
        else if (key === "paste") App.run("edit.paste")
        else if (key === "width") App.run("zoom.fit_width")
        else if (key === "touch") Options.set("touchGestureMode", touch === 0 ? 2 : 0)
        else if (key === "screen") App.run("view.fullscreen")
        else if (key === "settings") App.openSettings()
        else if (key === "old") App.useOldUi()
    }
}
