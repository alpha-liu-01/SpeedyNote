import QtQuick
import SpeedyNote 1.0

// Which languages the handwriting may be in. Most need nothing; the others have a tick, and a file that is fetched once.
// `book`: for the notebook in use, which can have ticks of its own
Item {
    id: sheet
    property var values: ({})
    readonly property int wide: 640
    readonly property bool fills: true
    implicitHeight: title.height + 4 + column.height + 24
    readonly property bool book: values.book === true
    property var rows: AlsoRead.rows(book)
    Connections { target: AlsoRead; function onChanged() { sheet.rows = AlsoRead.rows(sheet.book) } }
    component Head: Label { leftPadding: 4; topPadding: 14; bottomPadding: 6; color: Theme.dim; size: Theme.small; weight: Theme.strong }
    component Card: Rectangle { width: parent.width; radius: Math.min(16, Theme.radius); color: Theme.surface; border { width: Theme.outlined ? 1 : 0; color: Theme.outline } }

    IconButton { objectName: "closeSheet"; anchors { right: parent.right; rightMargin: -8 } y: (title.height - height) / 2; icon: "close"; says: qsTr("Close"); onClicked: Talk.close() }
    Label { id: title; x: 4; width: parent.width - 52; wrapMode: Text.Wrap; text: qsTr("Languages of the handwriting"); size: Theme.large; weight: Theme.strong }
    Flickable {
        objectName: "languages"
        y: title.height + 4; width: parent.width; height: parent.height - y
        contentHeight: column.height + 24; clip: true; boundsBehavior: Flickable.StopAtBounds
        Column {
            id: column
            width: parent.width
            Head { text: qsTr("Always there") }
            Card {
                height: always.height + 32
                Column {
                    id: always
                    x: 16; y: 16; width: parent.width - 32; spacing: 8
                    Label { width: parent.width; wrapMode: Text.Wrap; lineHeight: 1.3; text: "English  ·  Deutsch  ·  Français  ·  Español  ·  Português  ·  Italiano  ·  Polski  ·  Türkçe  ·  中\u2060文\u00a0 ·  日\u2060本\u2060語" }
                    Label { width: parent.width; wrapMode: Text.Wrap; color: Theme.dim; size: Theme.small; text: qsTr("And others with Latin letters. There is nothing to set, also if you mix them in one line.") }
                }
            }
            Head { text: qsTr("Others that you write") }
            Segments {
                visible: sheet.book; width: parent.width; says: qsTr("Others that you write")
                choices: [[false, qsTr("In all notebooks")], [true, qsTr("Only in this one")]]; value: AlsoRead.ownTicks
                onPicked: own => AlsoRead.ownTicks = own
            }
            Item { visible: sheet.book; width: 1; height: 10 }
            Card {
                height: list.height
                Column {
                    id: list
                    width: parent.width
                    Repeater {
                        model: sheet.rows.length            // not the rows, or each step of a download would make them anew
                        Item {
                            id: row
                            required property int index
                            readonly property var script: sheet.rows[index]
                            readonly property bool lost: script.on && script.state === "away"
                            objectName: "script " + script.id
                            width: list.width; height: Math.max(66, words.height + 20)
                            function turn() { AlsoRead.set(script.id, !script.on, sheet.book) }
                            Back { anchors { fill: parent; margins: 3 } radius: Theme.itemRadius; pressed: tap.pressed; hovered: hover.hovered }
                            Rectangle { visible: row.index > 0; x: 16; width: parent.width - 32; height: 1; color: Theme.outline; opacity: 0.6 }
                            Rectangle {
                                x: 18; anchors.verticalCenter: parent.verticalCenter; width: 24; height: 24; radius: 6
                                color: row.script.on ? Theme.accent : "transparent"; border { width: row.script.on ? 0 : 2; color: Theme.dim }
                                Icon { anchors.centerIn: parent; visible: row.script.on; name: "check"; size: 20; color: Theme.accentInk }
                            }
                            Column {
                                id: words
                                x: 58; anchors.verticalCenter: parent.verticalCenter; width: parent.width - x - side.width - 28; spacing: 1
                                Label { width: parent.width; wrapMode: Text.Wrap; text: row.script.name }
                                Label { width: parent.width; wrapMode: Text.Wrap; text: row.script.own; color: Theme.dim; size: Theme.small }
                                Label { objectName: "trouble"; visible: text !== ""; width: parent.width; wrapMode: Text.Wrap; text: row.script.on ? row.script.trouble : ""; color: Theme.danger; size: Theme.small }
                            }
                            HoverHandler { id: hover }
                            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: row.turn() }
                            Reach { role: Accessible.CheckBox; says: row.script.name; on: row.script.on; corner: Theme.itemRadius; onPressed: row.turn() }
                            Item {
                                id: side
                                anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                                width: row.lost ? again.width : row.script.state === "coming" ? 28 : says.width; height: parent.height
                                Label { id: says; visible: !row.lost && row.script.state !== "coming"; anchors.verticalCenter: parent.verticalCenter; color: Theme.dim; size: Theme.small; text: row.script.state === "here" ? qsTr("On this device") : row.script.size }
                                Ring { objectName: "ring"; visible: row.script.state === "coming"; anchors.verticalCenter: parent.verticalCenter; value: row.script.part }
                                IconButton { id: again; objectName: "fetch"; visible: row.lost; anchors.verticalCenter: parent.verticalCenter; label: qsTr("Get it, %1").arg(row.script.size); tint: Theme.accentText; onClicked: AlsoRead.fetch(row.script.id) }
                            }
                        }
                    }
                }
            }
            Label { x: 4; width: parent.width - 8; wrapMode: Text.Wrap; topPadding: 10; color: Theme.dim; size: Theme.small; text: qsTr("Each one is fetched once and then works without the internet. Reading takes longer with each. Untick what you no longer write; that also frees the space.") }
        }
    }
}
