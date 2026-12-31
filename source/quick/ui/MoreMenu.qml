import QtQuick
import SpeedyNote 1.0

// What isn't needed while writing
Menu {
    id: more
    objectName: "more"
    property int touch: Options.value("touchGestureMode")
    property bool draws: Options.value("touch/fingerDraws")
    Connections {
        target: Options
        function onChanged(key) {
            if (key === "touchGestureMode") more.touch = Options.value(key)
            else if (key === "touch/fingerDraws") more.draws = Options.value(key)
        }
    }
    open: App.panel === "more"
    entries: {
        const all = []
        if (App.canPaste) all.push({ icon: "copy", text: qsTr("Paste"), key: "edit.paste" })
        if (App.paged) all.push({ icon: "paper", text: qsTr("Go to page"), key: "navigation.go_to_page" })
        if (!App.paged) all.push({ icon: "front", text: qsTr("Show everything"), key: "zoom.fit" })
        all.push({ icon: "layers", text: qsTr("Layers"), key: "view.layers", on: App.layersOpen })
        if (App.paged) all.push({ icon: "overview", text: qsTr("Page layout"), key: "view.page_layout" })
        all.push({ icon: "text", text: qsTr("Handwriting"), key: "ocr.show_sheet" })
        all.push({ text: "" })
        all.push({ icon: "notebook", text: qsTr("Notebook settings"), key: "document.settings" })
        if (App.path !== "") all.push({ icon: "recent", text: qsTr("History"), key: "file.history" })
        if (App.path !== "") all.push({ icon: "share", text: Shelf.hasFiles ? qsTr("Export") : qsTr("Share or export"), key: "file.export" })
        if (!App.readOnly) all.push({ icon: "rename", text: qsTr("Rename"), key: "file.rename" })
        if (App.path !== "") all.push({ icon: "move", text: qsTr("Move to folder"), key: "file.move" })
        if (App.path !== "" && Shelf.hasFiles) all.push({ icon: "copy", text: qsTr("Save a copy"), key: "file.save_as" })
        all.push({ text: "" })
        if (App.split) {
            all.push({ icon: App.stacked ? "beside" : "stacked", text: App.stacked ? qsTr("Side by side") : qsTr("On top of each other"), key: "view.turn_panes", off: !App.fits(!App.stacked) })
            all.push({ icon: "paper", text: qsTr("Only one side"), key: "view.merge_panes" })
        } else if (App.canSplit) {
            all.push({ icon: "beside", text: qsTr("Open beside"), key: "view.split_right" })
        }
        if (Form.choosable) all.push(Form.layout === "tray" ? { icon: "pen", text: qsTr("Pens at the edge"), key: "view.pens_at_edge" } : { icon: "overview", text: qsTr("Tabs and tray"), key: "view.pens_at_edge" })
        if (Form.layout === "tray") all.push(App.tabsHidden ? { icon: "eye", text: qsTr("Show tab bar"), key: "view.hide_tabs" } : { icon: "eye-off", text: qsTr("Hide tab bar"), key: "view.hide_tabs" })
        if (!App.readOnly) all.push({ icon: "pen", text: qsTr("Write with one finger"), key: "finger", on: draws && touch !== 0 })
        all.push({ icon: "hand", text: qsTr("Fingers do nothing"), key: "touch", on: touch === 0 })
        if (App.canFillScreen) all.push({ icon: "front", text: qsTr("Whole screen"), key: "view.fullscreen", on: App.fillsScreen })
        all.push({ text: "" })
        all.push({ icon: "sliders", text: qsTr("Settings"), key: "settings" })
        return all
    }
    onChosen: (index, key) => {
        App.panel = ""
        if (key === "touch") Options.set("touchGestureMode", touch === 0 ? 2 : 0)
        else if (key === "finger") {
            const on = !(draws && touch !== 0)
            if (on && touch === 0) Options.set("touchGestureMode", 2)
            Options.set("touch/fingerDraws", on)
        }
        else if (key === "settings") App.openSettings()
        else App.run(key)
    }
}
