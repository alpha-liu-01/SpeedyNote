import QtQuick
import SpeedyNote 1.0

// Export or share: paths, title, and maybe a range of pages. All other choices are kept for the next time.
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 560
    readonly property bool some: (values.range || "") !== ""         // pages were chosen, and only a PDF can have some
    property var about: ({ canvas: false, pages: true, count: 0 })
    property string kept: Options.value("export/kind")
    readonly property string kind: some ? "pdf" : kept
    readonly property bool good: kind !== "pdf" || !about.pages || Shelf.isRange(range.text, about.count || 0)
    property bool more: false
    readonly property var dpis: [96, 150, 300]
    property int dpi: Options.value("BatchPdfExport/dpi")
    property int layout: Options.value("BatchPdfExport/canvasLayout")
    function send(save) {
        const paths = sheet.values.paths
        const how = { kind: sheet.kind, range: sheet.kind === "pdf" && sheet.about.pages ? range.text : "", save: save }
        Talk.close()
        Shelf.give(paths, how)
    }
    onValuesChanged: { about = Shelf.about(values.paths || []); range.text = values.range || "" }
    Connections {
        target: Options
        function onChanged(key) {
            if (key === "export/kind") sheet.kept = Options.value(key)
            else if (key === "BatchPdfExport/dpi") sheet.dpi = Options.value(key)
            else if (key === "BatchPdfExport/canvasLayout") sheet.layout = Options.value(key)
        }
    }
    component Line: OptionRow { x: -16; width: sheet.width + 32; first: false }
    spacing: 14
    Label { width: parent.width; elide: Text.ElideMiddle; text: sheet.values.title || (sheet.values.paths && sheet.values.paths.length > 1 ? qsTr("%n notebook(s)", "", sheet.values.paths.length) : App.path === (sheet.values.paths || [])[0] ? App.name : qsTr("Export")); size: Theme.large; weight: Theme.strong }
    Segments { objectName: "kind"; visible: !sheet.some; width: parent.width; says: qsTr("As"); choices: [["pdf", qsTr("PDF")], ["snbx", qsTr("Notebook in one file")]]; value: sheet.kind; onPicked: v => Options.set("export/kind", v) }
    Label { width: parent.width; wrapMode: Text.Wrap; color: Theme.dim; size: Theme.small; text: sheet.kind === "pdf" ? qsTr("Everybody can read and print it.") : qsTr("For SpeedyNote on another device. Everything can still be changed there.") }

    Item {
        visible: sheet.kind === "pdf" && sheet.about.pages
        width: parent.width; height: 44
        Label { id: pagesLabel; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Pages") }
        Rectangle {
            anchors { left: pagesLabel.right; leftMargin: 16; right: parent.right }
            height: 44; radius: Theme.fieldRadius; color: Theme.sunken
            border { width: range.activeFocus ? 2 : Theme.fieldOutlined ? 1 : 0; color: !sheet.good ? Theme.danger : range.activeFocus ? Theme.accent : Theme.outline }
            TextInput {
                id: range
                objectName: "range"
                anchors { fill: parent; leftMargin: 12; rightMargin: 12 }
                verticalAlignment: TextInput.AlignVCenter; inputMethodHints: Qt.ImhPreferNumbers
                color: Theme.text; selectionColor: Theme.accent; selectedTextColor: Theme.accentInk
                font: { Theme.number; return Theme.font(Theme.normal, Font.Normal) }
                clip: true; selectByMouse: true; activeFocusOnTab: true
                Accessible.role: Accessible.EditableText
                Accessible.name: pagesLabel.text
                Label { visible: range.text === "" && range.preeditText === ""; anchors.verticalCenter: parent.verticalCenter; text: qsTr("All, or such as 3-7, 12"); color: Theme.dim }
            }
        }
    }
    Column {
        visible: sheet.kind === "pdf"; width: parent.width; spacing: 6
        Label { text: qsTr("Pictures in it") }
        Segments {
            objectName: "dpi"
            width: parent.width; says: qsTr("Pictures in it"); choices: [[96, qsTr("Small")], [150, qsTr("Good")], [300, qsTr("For printing")], [0, qsTr("Other")]]
            property bool other: sheet.dpis.indexOf(sheet.dpi) < 0
            value: other ? 0 : sheet.dpi
            onPicked: v => { other = v === 0; if (v > 0) Options.set("BatchPdfExport/dpi", v) }
        }
        Item {
            visible: parent.children[1].other; width: parent.width; height: Theme.target
            Slider { width: parent.width - 86; anchors.verticalCenter: parent.verticalCenter; says: qsTr("Dots per inch"); from: 72; to: 600; step: 1; value: sheet.dpi; onMoved: v => Options.set("BatchPdfExport/dpi", Math.round(v)) }
            Label { anchors { right: parent.right; verticalCenter: parent.verticalCenter } text: sheet.dpi + " dpi"; color: Theme.dim }
        }
    }
    Column {
        visible: sheet.kind === "pdf" && sheet.about.canvas; width: parent.width; spacing: 6
        Label { text: qsTr("A canvas becomes") }
        Segments { width: parent.width; says: qsTr("A canvas becomes"); choices: [[0, qsTr("Automatic")], [1, qsTr("One page")], [2, qsTr("Overview and sheets")]]; value: sheet.layout; onPicked: v => Options.set("BatchPdfExport/canvasLayout", v) }
        Label { width: parent.width; wrapMode: Text.Wrap; color: Theme.dim; size: Theme.small; text: sheet.layout === 0 ? qsTr("One page at full size, or sheets if it is larger than 200 x 200 inches.") : sheet.layout === 1 ? qsTr("Made smaller if it is larger than 200 x 200 inches.") : qsTr("At full size, for printing or for programs that are slow with large pages.") }
        Line { visible: sheet.layout !== 1; option: ({ kind: "one", key: "BatchPdfExport/sheetSize", name: qsTr("Size of the sheets"), choices: [[-1, qsTr("Automatic")], [4, "A4"], [3, "A3"], [2, "A2"], [1, "A1"], [0, "A0"]] }); onAsked: o => Talk.open("choice", { title: o.name, key: o.key, choices: o.choices }) }
    }
    Column {
        visible: sheet.kind === "pdf"; width: parent.width
        IconButton { objectName: "moreChoices"; x: -8; icon: sheet.more ? "down" : "next"; label: qsTr("More"); onClicked: sheet.more = !sheet.more }
        Loader {
            active: sheet.more; visible: active
            width: parent.width
            sourceComponent: Column {
                Line { option: ({ kind: "switch", key: "BatchPdfExport/annotationsOnly", name: qsTr("Only what I wrote"), note: qsTr("On white paper, without the PDF and the lines.") }) }
                Line { option: ({ kind: "switch", key: "BatchPdfExport/darkenStrokes", name: qsTr("Make light ink darker"), note: qsTr("So that it can be seen on paper.") }) }
                Line { option: ({ kind: "switch", key: "BatchPdfExport/darkModeBackground", name: qsTr("Dark pages"), note: qsTr("PDF pages look as in dark mode.") }) }
                Line { option: ({ kind: "switch", key: "BatchPdfExport/includeOutline", name: qsTr("With the headings of the PDF") }) }
                Line { option: ({ kind: "switch", key: "BatchPdfExport/includeMetadata", name: qsTr("With its title and author") }) }
            }
        }
    }
    Line { visible: sheet.kind === "snbx"; option: ({ kind: "switch", key: "BatchSnbxExport/includePdf", name: qsTr("With the PDF it was written on") }) }
    readonly property Component footer: Shelf.canSaveExports ? saveActions : null
    Component {
        id: saveActions
        Flow {
            layoutDirection: Qt.RightToLeft
            spacing: Theme.gap
            Button { objectName: "go"; height: 48; available: sheet.good; label: qsTr("Save to…"); onClicked: sheet.send(true) }
            Button { objectName: "shareExport"; height: 48; main: false; available: sheet.good; label: qsTr("Share"); onClicked: sheet.send(false) }
            Button { main: false; height: 48; label: qsTranslate("QPlatformTheme", "Cancel"); onClicked: Talk.close() }
        }
    }
    Row {
        visible: !Shelf.canSaveExports
        anchors.right: parent.right; spacing: Theme.gap
        Button { main: false; label: qsTranslate("QPlatformTheme", "Cancel"); onClicked: Talk.close() }
        Button { objectName: Shelf.canSaveExports ? "" : "go"; available: sheet.good; label: Shelf.hasFiles ? qsTr("Export") : qsTr("Share"); onClicked: sheet.send(false) }
    }
}
