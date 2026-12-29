import QtQuick
import SpeedyNote 1.0

// The search on the page, where no sidebar has it
Surface {
    id: bar
    objectName: "findBar"
    readonly property bool wideEnough: width > 520
    deep: true; radius: Theme.trayRadius
    height: wideEnough ? 56 : 56 + line.height
    Connections { target: App; function onFindRequested() { if (bar.visible) field.edit() } }
    SearchField {
        id: field
        x: 8; y: 6; width: (bar.wideEnough ? parent.width - line.width - 24 : parent.width - 16) - ends.width
        hint: App.paged ? qsTr("Handwriting, notes and PDF") : qsTr("Handwriting and notes")
        shown: Find.text
        onTyped: text => Find.text = text
        onEntered: back => { if (back) Find.previous(); else Find.next() }
    }
    Row {
        id: ends
        x: field.x + field.width + (bar.wideEnough ? line.width + 8 : 4); y: (56 - Theme.target) / 2
        IconButton { objectName: "results"; visible: App.paged; icon: "list"; says: qsTr("All pages with it"); available: Find.count > 0; onClicked: Talk.open("pages") }
        IconButton { objectName: "stopFinding"; icon: "close"; says: qsTr("Close"); onClicked: { Find.open = false; App.focusCanvas() } }
    }
    FindLine {
        id: line
        options: !bar.wideEnough || bar.width > 640
        x: bar.wideEnough ? field.x + field.width + 12 : 16; y: bar.wideEnough ? (56 - height) / 2 : 52
        width: bar.wideEnough ? implicitWidth : parent.width - 32
    }
}
