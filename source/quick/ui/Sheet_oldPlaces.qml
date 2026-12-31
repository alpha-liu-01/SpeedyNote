import QtQuick
import SpeedyNote 1.0

// Notebooks from before there was a notes folder
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 560
    spacing: 12
    Label { width: parent.width; wrapMode: Text.Wrap; text: qsTr("Notebooks in other places"); size: Theme.large; weight: Theme.strong }
    Label { width: parent.width; wrapMode: Text.Wrap; color: Theme.dim; text: Shelf.hasFiles ? qsTr("In your notes folder, other programs and your backup see them, and they can be in folders. PDFs next to them go along.") : qsTr("In the notes folder they can be in folders.") }
    OldPlaces { id: places; width: parent.width }
    Row {
        anchors.right: parent.right; spacing: Theme.gap
        Button { main: false; label: qsTranslate("QPlatformTheme", "Cancel"); onClicked: Talk.close() }
        Button { objectName: "go"; available: places.moving > 0 || places.stay.length > 0; label: places.moving > 0 ? qsTr("Move %1").arg(places.moving) : qsTranslate("QPlatformTheme", "OK"); onClicked: { places.go(); Talk.close() } }
    }
}
