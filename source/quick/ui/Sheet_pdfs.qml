import QtQuick
import SpeedyNote 1.0

// The PDFs of the notebook: where they are, and what to do if one isn't
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 620
    spacing: 6
    Label { width: parent.width; elide: Text.ElideRight; text: qsTr("PDFs of this notebook"); size: Theme.large; weight: Theme.strong }
    Label { width: parent.width; wrapMode: Text.Wrap; bottomPadding: 6; color: Theme.dim; text: Pdfs.missing > 0 ? qsTr("Your writing is all there. Only the pages under it can't be shown until the file is found.") : qsTr("The pages come from these files. What you write is saved in the notebook, not in them.") }
    Repeater {
        model: Pdfs.list
        Item {
            id: line
            required property var modelData
            required property int index
            objectName: "pdf" + index
            width: sheet.width; height: words.height + (buttons.visible ? buttons.height : 8) + 18
            Rectangle { visible: line.index > 0; width: parent.width; height: 1; color: Theme.outline }
            Icon { y: 12; name: "pdf"; color: line.modelData.ok ? Theme.dim : Theme.danger }
            Column {
                id: words
                x: 38; y: 10; width: parent.width - x; spacing: 2
                Label { width: parent.width; wrapMode: Text.Wrap; text: line.modelData.name; textFormat: Text.PlainText; weight: Theme.marked }
                Label { width: parent.width; wrapMode: Text.Wrap; text: line.modelData.state + " \u00b7 " + line.modelData.pages; color: line.modelData.ok ? Theme.dim : Theme.danger; size: Theme.small }
                Label { visible: text !== ""; width: parent.width; elide: Text.ElideMiddle; text: line.modelData.place; textFormat: Text.PlainText; color: Theme.dim; size: Theme.small }
            }
            Flow {
                id: buttons
                visible: !App.readOnly || line.modelData.there
                x: 26; y: words.y + words.height + 2; width: parent.width - x
                IconButton { objectName: "locate"; visible: !App.readOnly; label: line.modelData.ok ? qsTr("Use another file") : qsTr("Show where it is"); tint: Theme.accentText; onClicked: Pdfs.locate(line.modelData.id) }
                IconButton { objectName: "retry"; visible: !line.modelData.ok; label: qsTr("Try again"); tint: Theme.accentText; onClicked: Pdfs.retry(line.modelData.id) }
                IconButton { visible: line.modelData.there && Options.showsFolders; label: qsTr("Show in folder"); tint: Theme.accentText; onClicked: Pdfs.showFile(line.modelData.id) }
            }
        }
    }
    Flow {
        width: parent.width; layoutDirection: Qt.RightToLeft; spacing: Theme.gap
        Button { label: qsTr("Done"); onClicked: Talk.close() }
        Button { objectName: "lookInFolder"; visible: Pdfs.missing > 0 && Shelf.hasFiles && !App.readOnly; main: false; label: qsTr("Look through a folder"); onClicked: Pdfs.locateInFolder() }
    }
}
