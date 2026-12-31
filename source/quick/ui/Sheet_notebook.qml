import QtQuick
import SpeedyNote 1.0

// The settings of the notebook in use
Item {
    id: sheet
    property var values: ({})
    readonly property int wide: 680
    readonly property bool fills: true
    implicitHeight: 900
    readonly property var asApp: [[-1, qsTr("As in the app")], [1, qsTr("On")], [0, qsTr("Off")]]
    // Not in `groups` itself, which would be made anew with every change
    readonly property bool readOnly: App.readOnly
    readonly property bool paged: App.paged
    readonly property bool pdfs: Pdfs.any
    readonly property var groups: {
        const all = []
        if (!paged) all.push({ name: "", rows: [{ kind: "switch", key: "book/zoomLocked", name: qsTr("Lock zoom") }] })
        if (readOnly) return all.concat([{ name: "", rows: [{ kind: "say", name: qsTr("This notebook can only be read."), note: qsTr("What it looks like can't be changed here.") }] }])
        const paper = [
            { kind: "paper", from: "book/" },
            { kind: "few", key: "book/type", name: qsTr("On it"), choices: [[0, qsTr("Nothing")], [4, qsTr("Lines")], [3, qsTr("Grid")]] },
            { kind: "slider", key: "book/spacing", name: qsTr("Distance between them"), from: 16, to: 64, step: 4, unit: "px" },
            { kind: "colors", key: "book/color", name: qsTr("Paper"), choices: ["#ffffff", "#fdf8ea", "#eef4ea", "#2b2d31"] },
            { kind: "colors", key: "book/lines", name: qsTr("Lines"), choices: ["#c8c8c8", "#c8d3e0", "#d9d2c3", "#e3b7b7"] }]
        if (paged) {
            paper.splice(1, 0, { kind: "one", key: "book/size", name: qsTr("Page size"), choices: Options.paperSizes() })
            paper.push({ kind: "do", key: "paperForAll", name: qsTr("Lines and colours for all pages"), note: qsTr("Pages of a PDF stay as they are."), label: qsTr("Change them") })
        }
        all.push({ name: paged ? qsTr("New pages") : qsTr("Paper"), rows: paper })
        all.push({ name: qsTr("Dark mode"), rows: [{ kind: "switch", key: "book/asOnPaper", name: qsTr("Always as on paper"), note: qsTr("Light paper stays light. Otherwise it is only shown dark: the file and what is printed stay as they are.") }] })
        all.push({ name: "", rows: [{ kind: "go", key: "handwriting", name: qsTr("Handwriting"), note: qsTr("Reading it, language, text over the ink") }] })
        if (pdfs) all.push({ name: qsTr("PDF pages"), rows: [
            { kind: "few", key: "book/pdfDark", name: qsTr("Darken them in dark mode"), note: Theme.dark ? "" : qsTr("Seen only while the app is dark."), choices: asApp },
            { kind: "few", key: "book/pdfPictures", name: qsTr("Pictures in them too"), choices: asApp },
            { kind: "go", key: "pdfs", name: qsTr("Where the PDFs are") }] })
        return all
    }
    IconButton { objectName: "closeSheet"; anchors { right: parent.right; rightMargin: -8 } y: (title.height - height) / 2; icon: "close"; says: qsTr("Close"); onClicked: Talk.close() }
    Label { id: title; x: 4; width: parent.width - 52; elide: Text.ElideRight; text: App.name; size: Theme.large; weight: Theme.strong }
    OptionList {
        x: -20; width: parent.width + 40
        y: title.height + 8; height: parent.height - y
        pages: [{ groups: sheet.groups }]
        onAsked: o => {
            if (o.kind === "one") Talk.open("choice", { title: o.name, key: o.key, choices: o.choices })
            else if (o.key === "paperForAll") App.usePaperForAll()
            else { Talk.close(); Talk.open(o.key) }
        }
    }
}
