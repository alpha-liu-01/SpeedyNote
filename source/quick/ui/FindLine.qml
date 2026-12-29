import QtQuick
import SpeedyNote 1.0

// How many were found, the way from one to the next, and how it is searched
Item {
    id: line
    property bool options: true
    signal went()                       // to a match
    readonly property string told: Find.count < 0 || Find.text.trim().length < 2 ? "" : Find.count === 0 ? (Find.busy ? qsTr("Searching…") : qsTr("Nothing found"))
                                 : Find.at > 0 ? qsTr("%1 of %2").arg(Find.at).arg(Find.count) : qsTr("%n found", "", Find.count)
    height: Theme.target
    implicitWidth: row.width + 90
    Label { objectName: "found"; anchors { left: parent.left; right: row.left; verticalCenter: parent.verticalCenter } elide: Text.ElideRight; text: line.told; size: Theme.small; color: Theme.dim; Accessible.role: Accessible.StaticText; Accessible.name: text }
    Row {
        id: row
        anchors { right: parent.right; rightMargin: -8 }
        IconButton { objectName: "exact"; visible: line.options; width: 40; label: "Aa"; says: qsTr("Large and small letters matter"); on: Find.exact; onClicked: Find.exact = !Find.exact }
        IconButton { objectName: "words"; visible: line.options; width: 40; label: "ab|"; says: qsTr("Whole words only"); on: Find.words; onClicked: Find.words = !Find.words }
        IconButton { objectName: "findPrevious"; icon: "back"; says: qsTr("The one before"); available: Find.count > 0; onClicked: { Find.previous(); line.went() } }
        IconButton { objectName: "findNext"; icon: "next"; says: qsTr("The next one"); available: Find.count > 0; onClicked: { Find.next(); line.went() } }
    }
}
