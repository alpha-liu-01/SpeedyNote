import QtQuick
import SpeedyNote 1.0

// Fonts and styles that the user has added, and the button for more
Item {
    id: sheet
    property var values: ({})
    readonly property int wide: 560
    readonly property bool fills: true
    property var rows: Own.rows()
    Connections { target: Own; function onChanged() { sheet.rows = Own.rows() } }
    implicitHeight: head.height + list.contentHeight + foot.height + 24
    Column {
        id: head
        width: parent.width; spacing: 8
        Label { width: parent.width; wrapMode: Text.Wrap; text: qsTr("Your fonts and styles"); size: Theme.large; weight: Theme.strong }
        Label { width: parent.width; wrapMode: Text.Wrap; color: Theme.dim; size: Theme.small; text: qsTr("Add font files (TTF, OTF), a style, or a ZIP file with any of them. Fonts are then there for text boxes, styles at the top of this page.") }
    }
    ListView {
        id: list
        objectName: "own"
        y: head.height + 8; width: parent.width; height: parent.height - y - foot.height - 32
        clip: true; boundsBehavior: Flickable.StopAtBounds; interactive: contentHeight > height
        model: sheet.rows
        delegate: Item {
            id: line
            required property var modelData
            required property int index
            objectName: "own" + index
            width: list.width; height: 60
            Rectangle { visible: line.index > 0; width: parent.width; height: 1; color: Theme.outline; opacity: 0.6 }
            Column {
                anchors.verticalCenter: parent.verticalCenter; width: parent.width - 52; spacing: 1
                Text { width: parent.width; elide: Text.ElideRight; text: line.modelData.name; color: Theme.text; font { family: line.modelData.style ? Qt.application.font.family : line.modelData.name.split(", ")[0]; pixelSize: line.modelData.style ? Theme.normal : 20 } }
                Label { width: parent.width; elide: Text.ElideRight; text: !line.modelData.style ? qsTr("Font") : line.modelData.on ? qsTr("Style, in use") : qsTr("Style"); color: Theme.dim; size: Theme.small }
            }
            IconButton { objectName: "drop"; anchors { right: parent.right; rightMargin: -8; verticalCenter: parent.verticalCenter } size: 44; icon: "delete"; says: qsTr("Remove %1").arg(line.modelData.name); tint: Theme.dim; onClicked: Own.remove(line.index) }
        }
    }
    Row {
        id: foot
        anchors { right: parent.right; bottom: parent.bottom; bottomMargin: 16 } spacing: Theme.gap
        Button { objectName: "add"; main: false; icon: "add"; available: !Own.busy; label: Own.busy ? qsTr("Adding…") : qsTr("Add"); onClicked: Own.pick() }
        Button { objectName: "done"; label: qsTranslate("QPlatformTheme", "OK"); onClicked: Talk.close() }
    }
}
