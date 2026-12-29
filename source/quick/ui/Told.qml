import QtQuick
import SpeedyNote 1.0

// What just happened, for a few seconds and with a way back, and above it what takes longer
Column {
    id: told
    property string last: Talk.told
    property bool undoes: false
    property string action
    readonly property bool said: Talk.told !== ""
    readonly property bool works: Talk.work.text !== undefined && Talk.sheet.name !== "work"
    spacing: 8
    width: Math.min(parent.width - 16 - Form.insetLeft - Form.insetRight, 520)
    anchors.horizontalCenter: parent.horizontalCenter
    Connections { target: Talk; function onToldChanged() { if (Talk.told !== "") { told.last = Talk.told; told.undoes = Talk.canUndo; told.action = Talk.action } } }

    Surface {                           // long work: shown only if it does take long
        id: work
        property bool late: false
        deep: true
        visible: told.works && late
        width: Math.min(parent.width, 360); height: column.height + 24
        anchors.horizontalCenter: parent.horizontalCenter
        Timer { running: told.works; interval: 500; onTriggered: work.late = true; onRunningChanged: if (!running) work.late = false }
        Column {
            id: column
            x: 16; y: 12; width: parent.width - 32 - (stop.visible ? 40 : 0); spacing: 8
            Label { width: parent.width; elide: Text.ElideMiddle; text: Talk.work.text || "" }
            Progress { width: parent.width; part: Talk.work.part === undefined ? -1 : Talk.work.part }
        }
        IconButton { id: stop; visible: Talk.work.canStop === true; icon: "close"; says: qsTr("Stop"); anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter } onClicked: Talk.stopWork() }
    }
    Surface {
        id: bubble
        objectName: "told"
        solid: told.said
        deep: true
        color: Theme.text
        width: Math.min(parent.width, words.implicitWidth + 36 + (told.undoes ? back.width + 8 : 0)); height: Math.max(50, words.height + 24)
        radius: Math.min(Theme.radius, 25)
        anchors.horizontalCenter: parent.horizontalCenter
        visible: opacity > 0
        opacity: told.said ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.calm } }
        HoverHandler { onHoveredChanged: Talk.hold(hovered) }
        TapHandler { enabled: told.said; gesturePolicy: TapHandler.ReleaseWithinBounds }  // nothing for what lies below
        Accessible.role: Accessible.AlertMessage
        Accessible.name: told.said ? told.last : ""
        Label { id: words; x: 18; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 36 - (told.undoes ? back.width + 8 : 0); wrapMode: Text.Wrap; maximumLineCount: 3; elide: Text.ElideRight; text: told.last; color: Theme.page }
        Item {
            id: back
            objectName: "undoTold"
            visible: told.undoes
            width: undo.width + 28; height: Math.max(44, parent.height); anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter }
            Label { id: undo; anchors.centerIn: parent; text: told.action; weight: Theme.strong; color: Theme.dark ? Qt.darker(Theme.accent, 1.6) : Qt.lighter(Theme.accent, 1.7) }
            Reach { says: undo.text; available: told.said; onPressed: Talk.undo() }
            TapHandler { enabled: told.said; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: Talk.undo() }
        }
    }
}
