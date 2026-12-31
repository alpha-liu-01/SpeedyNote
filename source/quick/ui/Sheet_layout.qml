import QtQuick
import SpeedyNote 1.0

// How the pages are arranged. New notebooks get what is chosen here.
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 600
    property int flow: Options.value("book/flow")
    property int across: Options.value("book/across")
    Connections {
        target: Options
        function onChanged(key) {
            if (key === "book/flow") sheet.flow = Options.value(key)
            else if (key === "book/across") sheet.across = Options.value(key)
        }
    }
    component Line: OptionRow { x: -16; width: sheet.width + 32 }
    Label { text: qsTr("Page layout"); size: Theme.large; weight: Theme.strong; bottomPadding: 6 }
    Line { option: ({ kind: "few", key: "book/flow", name: qsTr("The pages follow each other"), choices: [[0, qsTr("Down")], [1, qsTr("Sideways")], [2, qsTr("One at a time")]] }) }
    Line { visible: sheet.flow !== 1; first: false; option: ({ kind: "few", key: "book/across", name: qsTr("Next to each other"), choices: [[0, qsTr("One")], [1, qsTr("Two")], [2, qsTr("Two if they fit")]] }) }
    Line { visible: sheet.flow !== 1 && sheet.across !== 0; first: false; option: ({ kind: "switch", key: "book/cover", name: qsTr("The first one alone"), note: qsTr("As the cover of a book.") }) }
    Line { id: zoomLock; first: false; option: ({ kind: "switch", key: "book/zoomLocked", name: qsTr("Lock zoom"), note: qsTr("Keep the current scale when rotating or resizing.") }) }
    Line { visible: !zoomLock.value; first: false; option: ({ kind: "few", key: "book/fit", name: qsTr("As large as"), choices: [[0, qsTr("I zoom")], [1, qsTr("The width")], [2, qsTr("The window")]] }) }
    Line {
        first: false
        option: ({ kind: "switch", key: "book/centerLocked", name: qsTr("Keep pages centred"),
                   note: sheet.flow === 1 ? qsTr("Scroll sideways without drifting up or down.") : qsTr("Scroll vertically without drifting sideways.") })
    }
    Line { visible: !App.readOnly; first: false; option: ({ kind: "switch", key: "book/rightToLeft", name: qsTr("Read from right to left"), note: qsTr("Saved in the notebook.") }) }
    Button { anchors.right: parent.right; label: qsTr("Done"); onClicked: Talk.close() }
}
