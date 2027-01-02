import QtQuick
import SpeedyNote 1.0

// Tidy up, Make text and Back to my ink: for the page one sees, and for the whole notebook
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 600
    readonly property bool paged: App.paged
    component Head: Label { topPadding: 16; bottomPadding: 2; color: Theme.dim; size: Theme.small; weight: Theme.strong }
    component Line: OptionRow { x: -16; width: sheet.width + 32; onAsked: o => { Talk.close(); App.run(o.key) } }
    readonly property string tidies: qsTr("Straight lines, even in size and distance. It stays your handwriting.")
    readonly property string texts: qsTr("In the same place, with formulas. Then you can write in it.")

    Label { text: qsTr("Tidy up or make text"); size: Theme.large; weight: Theme.strong }
    Label { width: parent.width; wrapMode: Text.Wrap; topPadding: 4; color: Theme.dim; text: qsTr("Your ink is kept with the result, so you can always go back to it. For a few words, select them with the lasso.") }
    Head { text: sheet.paged ? qsTr("This page") : qsTr("What can be seen") }
    Line { first: true; option: ({ kind: "do", key: "ink.tidy_page", name: qsTr("Tidy up"), note: sheet.tidies, label: qsTr("Tidy up") }) }
    Line { visible: Ocr.available; option: ({ kind: "do", key: "ink.text_page", name: qsTr("Make text"), note: sheet.texts, label: qsTr("Make text") }) }
    Line { visible: Remake.isRemade(1); option: ({ kind: "do", key: "ink.back_page", name: qsTr("Back to my ink"), label: qsTr("Go back") }) }
    Head { text: sheet.paged ? qsTr("All pages") : qsTr("The whole canvas") }
    Line { first: true; option: ({ kind: "do", key: "ink.tidy_all", name: qsTr("Tidy up"), label: qsTr("Tidy up") }) }
    Line { visible: Ocr.available; option: ({ kind: "do", key: "ink.text_all", name: qsTr("Make text"), label: qsTr("Make text") }) }
    Line { option: ({ kind: "do", key: "ink.back_all", name: qsTr("Back to my ink"), label: qsTr("Go back") }) }
    Button { anchors.right: parent.right; main: false; label: qsTr("Close"); onClicked: Talk.close() }
}
