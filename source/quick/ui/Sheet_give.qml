import QtQuick
import SpeedyNote 1.0

// Export or share: paths, title
Column {
    id: sheet
    property var values: ({})
    property string kind: "pdf"
    property int dpi: 150
    property bool withPdf: true
    spacing: 14
    Label { width: parent.width; elide: Text.ElideMiddle; text: sheet.values.title || (sheet.values.paths ? qsTr("%n notebook(s)", "", sheet.values.paths.length) : ""); size: Theme.large; weight: Theme.strong }
    Segments { objectName: "kind"; width: parent.width; says: qsTr("As"); choices: [["pdf", qsTr("PDF")], ["snbx", qsTr("Notebook in one file")]]; value: sheet.kind; onPicked: v => sheet.kind = v }
    Label { width: parent.width; wrapMode: Text.Wrap; color: Theme.dim; size: Theme.small; text: sheet.kind === "pdf" ? qsTr("Everybody can read and print it.") : qsTr("For SpeedyNote on another device. Everything can still be changed there.") }
    Column {
        visible: sheet.kind === "pdf"; width: parent.width; spacing: 6
        Label { text: qsTr("Pictures in it") }
        Segments { width: parent.width; says: qsTr("Pictures in it"); choices: [[96, qsTr("Small")], [150, qsTr("Good")], [300, qsTr("For printing")]]; value: sheet.dpi; onPicked: v => sheet.dpi = v }
    }
    Switch { visible: sheet.kind === "snbx"; width: parent.width; label: qsTr("With the PDF it was written on"); on: sheet.withPdf; onTurned: v => sheet.withPdf = v }
    Row {
        anchors.right: parent.right; spacing: Theme.gap
        Button { main: false; label: qsTranslate("QPlatformTheme", "Cancel"); onClicked: Talk.close() }
        Button { objectName: "go"; label: Shelf.hasFiles ? qsTr("Export") : qsTr("Share"); onClicked: { const paths = sheet.values.paths; const how = { kind: sheet.kind, dpi: sheet.dpi, withPdf: sheet.withPdf }; Talk.close(); Shelf.give(paths, how) } }
    }
}
