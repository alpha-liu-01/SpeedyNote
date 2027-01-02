import QtQuick
import SpeedyNote 1.0

// Next to what is selected: strokes, pictures and texts, or words of a PDF
Item {
    id: root
    property real topLimit: 12
    property real leftLimit: 0          // a sidebar
    property real rightLimit: 0
    readonly property rect at: App.selection
    readonly property string kind: App.selected.kind || ""
    readonly property string type: App.selected.type || ""      // of a single object
    readonly property bool changes: !App.readOnly && kind !== "text"
    readonly property bool link: type === "link"                // a sign or highlight
    readonly property bool marked: link && App.selected.marked === true
    readonly property bool ink: kind === "text" && App.selected.ink === true      // words in handwriting
    readonly property var thorough: Thorough.possible && !App.readOnly ? [{ icon: "formula", text: qsTr("Read thoroughly"), key: "ocr.thorough_selection" }] : []
    readonly property var remake: App.readOnly ? [] : [{ icon: "tidy", text: qsTr("Tidy up"), key: "ink.tidy_selection" }]
        .concat(Ocr.available ? [{ icon: "text", text: qsTr("Make text"), key: "ink.text_selection" }] : [])
        .concat(back)
    readonly property var back: !App.readOnly && (ink || kind === "strokes" || type === "textbox") && Remake.isRemade(0) ? [{ icon: "undo", text: qsTr("Back to my ink"), key: "ink.back_selection" }] : []
    readonly property var others: {     // what isn't in the row
        const all = []
        if (ink && !App.readOnly) return [{ icon: "highlighter", text: qsTr("Highlight"), key: "annotation.highlight" }, { icon: "note", text: qsTr("Note"), key: "annotation.note" }, { icon: "lasso", text: qsTr("Select the ink"), key: "ink.select" }].concat(thorough, [{ text: "" }], remake)
        if (!changes) return all
        if (type === "textbox") all.push({ icon: "text-style", text: qsTr("Font and colours"), key: "letters" }, ...back)
        if (type === "image") all.push({ icon: "image", text: qsTr("Keep the shape"), key: "object.keep_shape", on: App.selected.keepsShape === true })
        if (marked) {
            all.push({ icon: "select", text: qsTr("Larger or smaller"), key: "annotation.adjust", on: App.selected.adjusting === true }, { text: "" })
            const names = [qsTr("As colour"), qsTr("As a line"), qsTr("As dots")]
            for (let i = 1; i <= 3; ++i) all.push({ icon: i === 1 ? "highlighter" : i === 2 ? "underline" : "more", text: names[i - 1], key: "annotation.style_" + i, on: App.selected.style === i })
        }
        if (link) {
            if (all.length > 0) all.push({ text: "" })
            all.push({ icon: "link", text: qsTr("Copy a link to this"), key: "place" })
        } else if (kind === "objects") {
            if (all.length > 0) all.push({ text: "" })
            all.push({ icon: "front", text: qsTr("To the front"), key: "object.bring_front" })
            all.push({ text: qsTr("Forward"), key: "object.bring_forward" })
            all.push({ text: qsTr("Backward"), key: "object.send_backward" })
            all.push({ text: qsTr("To the back"), key: "object.send_back" })
            all.push({ icon: "link", text: qsTr("Copy a link to this"), key: "place" })
        }
        if (kind === "strokes") all.push(...remake, ...thorough)
        if (Layers.count > 1) {
            if (all.length > 0) all.push({ text: "" })
            const names = Layers.names
            for (let i = 0; i < names.length; ++i) if (i !== Layers.now) all.push({ icon: "layers", text: qsTr("To \"%1\"").arg(names[i]), key: "layer " + i })
        }
        return all
    }

    Surface {
        id: menu
        objectName: "selection"
        property bool recolor: false
        property bool rewidth: false
        readonly property bool below: root.at.y + root.at.height + 34 + height < root.height - 60
        visible: root.at.width > 0 && !App.writing && !Ink.open && !Ink.pulling
        onVisibleChanged: { recolor = false; rewidth = false; more.open = false }
        deep: true
        radius: Theme.trayRadius
        width: (recolor ? colors.width : rewidth ? widths.width : actions.width) + 12; height: Theme.target + 6
        x: Math.max(12 + root.leftLimit, Math.min(root.width - root.rightLimit - width - 12, root.at.x + root.at.width / 2 - width / 2))
        y: Math.max(root.topLimit, below ? root.at.y + root.at.height + 30 : root.at.y - height - 44)
        Row {
            id: actions
            x: 6; y: 3; visible: !menu.recolor && !menu.rewidth
            IconButton { objectName: "edit"; visible: root.changes && root.type === "textbox"; icon: "rename"; label: root.width < 600 ? "" : qsTr("Edit"); says: qsTr("Edit"); onClicked: App.run("object.edit_text") }
            IconButton { objectName: "highlight"; visible: !App.readOnly && root.kind === "text" && !root.ink; icon: "highlighter"; label: root.width < 600 ? "" : qsTr("Highlight"); says: qsTr("Highlight"); onClicked: App.run("annotation.highlight") }
            IconButton { objectName: "note"; visible: !App.readOnly && ((root.kind === "text" && !root.ink) || (root.link && App.selected.things === 0)); icon: "note"; label: root.width < 600 ? "" : qsTr("Note"); says: qsTr("Note"); onClicked: App.run("annotation.note") }
            IconButton { objectName: "openCard"; visible: root.link && App.selected.things > 0; icon: "note"; label: root.width < 600 ? "" : qsTr("Open"); says: qsTr("Open"); onClicked: App.run("annotation.open") }
            IconButton { objectName: "copyMarked"; visible: root.link && App.selected.words === true; icon: "copy"; says: qsTr("Copy the words"); onClicked: App.cards.copyWords() }
            IconButton { objectName: "copy"; visible: !root.link; icon: "copy"; label: root.width < 600 ? "" : qsTr("Copy"); says: qsTr("Copy"); onClicked: App.run("edit.copy") }
            IconButton { objectName: "find"; visible: root.ink; icon: "search"; label: root.width < 480 ? "" : qsTr("Search"); says: qsTr("Search"); onClicked: App.run("edit.find_selected") }
            IconButton { objectName: "correct"; visible: root.ink && !App.readOnly; icon: "rename"; label: root.width < 560 ? "" : qsTr("Correct"); says: qsTr("Correct"); onClicked: App.run("ink.correct") }
            IconButton { objectName: "cut"; visible: root.changes && !root.link; icon: "cut"; says: qsTr("Cut"); onClicked: App.run("edit.cut") }
            IconButton { objectName: "delete"; visible: root.changes; icon: "delete"; says: qsTr("Delete"); tint: Theme.danger; onClicked: App.run("edit.delete") }
            Line { visible: root.changes; anchors.verticalCenter: parent.verticalCenter }
            Item {
                visible: (root.kind === "strokes" || root.link) && root.changes
                width: Theme.target; height: width
                Rectangle {
                    anchors.centerIn: parent; width: 24; height: 24; radius: 12; border.color: Theme.outline
                    gradient: Gradient { orientation: Gradient.Horizontal; GradientStop { position: 0; color: "#da4453" } GradientStop { position: 0.5; color: "#fdbc4b" } GradientStop { position: 1; color: "#1d99f3" } }
                }
                Reach { objectName: "recolor"; says: qsTr("Colour"); onPressed: menu.recolor = true }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: menu.recolor = true }
            }
            Item {
                visible: root.changes && App.selected.shape !== undefined
                width: Theme.target; height: width
                Column { anchors.centerIn: parent; spacing: 4; Repeater { model: [1.5, 3, 5]; Rectangle { required property real modelData; width: 22; height: modelData; radius: height / 2; color: Theme.text } } }
                Reach { objectName: "rewidth"; says: qsTr("Width"); onPressed: menu.rewidth = true }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: menu.rewidth = true }
            }
            IconButton { objectName: "others"; visible: root.others.length > 0; icon: "more"; says: qsTr("More"); on: more.open; onClicked: more.open = !more.open }
            IconButton { icon: "close"; says: qsTr("Close"); onClicked: App.clearSelection() }
        }
        Row {
            id: widths
            objectName: "widthsOfShape"
            x: 6; y: 3; visible: menu.rewidth
            readonly property var all: Tools.widthsFor("pen")
            IconButton { icon: "back"; says: qsTr("Back"); onClicked: menu.rewidth = false }
            Widths { anchors.verticalCenter: parent.verticalCenter; columns: 9; size: Math.min(44, Math.floor((root.width - 90) / Math.max(1, widths.all.length))); widths: parent.all
                chosen: parent.all.findIndex(w => Math.abs(w - App.selected.width) < 0.05)
                onPicked: i => App.setShapeWidth(parent.all[i]) }
        }
        Row {
            id: colors
            x: 6; y: 3; visible: menu.recolor
            IconButton { icon: "back"; says: qsTr("Back"); onClicked: menu.recolor = false }
            Swatches { anchors.verticalCenter: parent.verticalCenter; columns: 8; size: Math.min(44, Math.floor((root.width - 90) / 8)); spacing: 0
                colors: [Tools.dark ? "#e8eaed" : "#232629", "#da4453", "#f67400", "#fdbc4b", "#27ae60", "#1d99f3", "#8e44ad", "#7f8c8d"]
                onPicked: (i, c) => { App.recolorSelection(c); menu.recolor = false } }
        }
    }
    Menu {
        id: more
        objectName: "selectionMore"
        readonly property real under: menu.y + menu.height + 8
        entries: root.others
        x: Math.max(8, Math.min(root.width - width - 8, menu.x + menu.width - width))
        y: under + height < root.height - 8 ? under : Math.max(8, menu.y - height - 8)
        onChosen: (index, key) => { open = false; if (key === "letters") Talk.open("letters", { of: "box" }); else if (key === "place") Words.copyPlace(); else if (key.startsWith("layer ")) Layers.takeSelection(Number(key.slice(6))); else App.run(key) }
    }
}
