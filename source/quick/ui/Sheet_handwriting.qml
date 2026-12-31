import QtQuick
import SpeedyNote 1.0

// Reading the handwriting of the notebook in use
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 600
    readonly property bool can: Ocr.available && !App.readOnly
    property bool snapped: Options.value("book/snapped") === true
    readonly property var languages: Options.handwritingLanguages(true)
    Connections { target: Options; function onChanged(key) { if (key === "book/snapped") sheet.snapped = Options.value(key) === true } }
    component Line: OptionRow {
        x: -16; width: sheet.width + 32; first: false; list: () => sheet.languages
        onAsked: o => {
            if (o.kind === "one") Talk.open("choice", { title: o.name, key: o.key, choices: sheet.languages })
            else { Talk.close(); App.run(o.key) }
        }
    }
    Label { text: qsTr("Handwriting"); size: Theme.large; weight: Theme.strong; bottomPadding: 6 }
    Label { visible: !Ocr.available; width: parent.width; wrapMode: Text.Wrap; bottomPadding: 6; color: Theme.dim; text: qsTr("There is no handwriting recognition on this device. Text that was read elsewhere can still be shown.") }
    Line { visible: sheet.can; first: true; option: ({ kind: "do", key: "ocr.scan_page", name: App.paged ? qsTr("This page") : qsTr("What can be seen"), label: qsTr("Read") }) }
    Line { visible: sheet.can; option: ({ kind: "do", key: "ocr.scan_all", name: App.paged ? qsTr("All pages") : qsTr("The whole canvas"), note: qsTr("The search finds what was read."), label: qsTr("Read") }) }
    Line { visible: sheet.can; option: ({ kind: "switch", key: "book/automatic", name: qsTr("Read by itself"), note: qsTr("Shortly after you stop writing.") }) }
    Line { visible: sheet.can; option: ({ kind: "one", key: "book/language", name: qsTr("Language"), note: Options.handwritingHint() }) }
    Line { option: ({ kind: "switch", key: "book/textShown", name: qsTr("Show the text over the ink") }) }
    Line { visible: Ocr.scores; option: ({ kind: "switch", key: "book/unsure", name: qsTr("Mark unsure words") }) }
    Line { visible: !App.readOnly; option: ({ kind: "switch", key: "book/snapped", name: qsTr("Snap the text to lines or squares") }) }
    Line { visible: !App.readOnly && sheet.snapped; option: ({ kind: "few", key: "book/cells", name: qsTr("One character in each square"), note: qsTr("For Chinese, Japanese and Korean, on paper with a grid."), choices: [[-1, qsTr("As in the app")], [1, qsTr("On")], [0, qsTr("Off")]] }) }
    Line { visible: !App.readOnly; option: ({ kind: "do", key: "ocr.lock_all", name: qsTr("Keep the text as it is now"), note: qsTr("It isn't read again, also if the ink changes."), label: qsTr("Lock all") }) }
    Button { anchors.right: parent.right; main: false; label: qsTr("Close"); onClicked: Talk.close() }
}
