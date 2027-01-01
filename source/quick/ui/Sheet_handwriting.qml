import QtQuick
import SpeedyNote 1.0

// Reading the handwriting of the notebook in use
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 600
    readonly property bool can: Ocr.available && !App.readOnly
    readonly property var languages: Options.handwritingLanguages(true)
    component Line: OptionRow {
        x: -16; width: sheet.width + 32; first: false; list: () => sheet.languages
        onAsked: o => {
            if (o.kind === "one") Talk.open("choice", { title: o.name, key: o.key, choices: sheet.languages })
            else { Talk.close(); App.run(o.key) }
        }
    }
    Label { text: qsTr("Handwriting"); size: Theme.large; weight: Theme.strong; bottomPadding: 6 }
    Label { visible: !Ocr.available; width: parent.width; wrapMode: Text.Wrap; bottomPadding: 6; color: Theme.dim; text: qsTr("There is no handwriting recognition on this device. Text that was read elsewhere can still be found and copied.") }
    Line { visible: sheet.can; first: true; option: ({ kind: "do", key: "ocr.scan_page", name: App.paged ? qsTr("This page") : qsTr("What can be seen"), label: qsTr("Read") }) }
    Line { visible: sheet.can; option: ({ kind: "do", key: "ocr.scan_all", name: App.paged ? qsTr("All pages") : qsTr("The whole canvas"), note: qsTr("The search finds what was read."), label: qsTr("Read") }) }
    Line { visible: sheet.can; option: ({ kind: "switch", key: "book/automatic", name: qsTr("Read by itself"), note: qsTr("Shortly after you stop writing.") }) }
    Line { visible: sheet.can && Ocr.languages.length > 0; option: ({ kind: "one", key: "book/language", name: qsTr("Language"), note: Options.handwritingHint() }) }
    Button { anchors.right: parent.right; main: false; label: qsTr("Close"); onClicked: Talk.close() }
}
