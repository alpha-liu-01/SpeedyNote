import QtQuick
import SpeedyNote 1.0

// Reading the handwriting. It happens by itself, so there isn't much to say here
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 600
    readonly property bool can: Ocr.available && !App.readOnly
    component Line: OptionRow {
        x: -16; width: sheet.width + 32; first: false
        onAsked: o => { if (o.key === "remake") Talk.open("remake"); else if (o.kind === "go") Talk.open("reading", { book: true }); else { Talk.close(); App.run(o.key) } }
    }
    Label { text: qsTr("Handwriting"); size: Theme.large; weight: Theme.strong; bottomPadding: 6 }
    Label { visible: !Ocr.available; width: parent.width; wrapMode: Text.Wrap; bottomPadding: 6; color: Theme.dim; text: qsTr("There is no handwriting recognition on this device. Text that was read elsewhere can still be found and copied.") }
    Line { visible: Ocr.available; first: true; option: ({ kind: "switch", key: "handwriting/byItself", name: qsTr("Read by itself"), note: qsTr("In all notebooks, shortly after you stop writing. Nothing leaves this device.") }) }
    Line { visible: sheet.can; option: ({ kind: "go", key: "reading", name: qsTr("Languages"), note: [qsTr("English, Chinese, Japanese and many others"), AlsoRead.summary(true)].filter(t => t !== "").join(" · ") }) }
    Line { visible: sheet.can; option: ({ kind: "do", key: "ocr.scan_all", name: App.paged ? qsTr("All pages now") : qsTr("The whole canvas now"), note: Ocr.automatic && Ocr.left > 0 ? qsTr("%n still to be looked at. That happens when you aren't writing, unless the battery is low.", "", Ocr.left) : qsTr("The search finds what was read."), label: qsTr("Read") }) }
    Line { visible: sheet.can && Thorough.possible; option: ({ kind: "do", key: "ocr.thorough_page", name: App.paged ? qsTr("This page thoroughly") : qsTr("What can be seen, thoroughly"), note: qsTr("Reads formulas, and writing that the quick way gets wrong.") + " " + Thorough.takes(), label: qsTr("Read") }) }
    Line { visible: sheet.can && Thorough.possible; option: ({ kind: "do", key: "ocr.thorough_all", name: App.paged ? qsTr("All pages thoroughly") : qsTr("The whole canvas thoroughly"), note: qsTr("It goes on while you write, and waits for the charger when the battery is low."), label: qsTr("Read") }) }
    Line { visible: !App.readOnly; option: ({ kind: "go", key: "remake", name: qsTr("Tidy up or make text"), note: qsTr("This page or all. Your ink is kept.") }) }
    Button { anchors.right: parent.right; main: false; label: qsTr("Close"); onClicked: Talk.close() }
}
