import QtQuick
import SpeedyNote 1.0

// A new shortcut for `id`: a key, a button of the mouse, and whether it is pressed, held or switches.
// Counts with "Done", as it may take them away from something else.
Column {
    id: sheet
    property var values: ({})
    property var now: ({ name: "", key: "", mouse: "", keys: [], how: 0 })
    property string key
    property string mouse
    property int how
    onValuesChanged: { now = Options.shortcut(values.id); key = now.key; mouse = now.mouse; how = now.how }
    function begin() { field.forceActiveFocus() }
    readonly property var others: Options.usedBy(values.id || "", key, mouse)
    spacing: 14
    Label { width: parent.width; wrapMode: Text.Wrap; text: sheet.now.name; size: Theme.large; weight: Theme.strong }
    Rectangle {
        id: field
        objectName: "keys"
        width: parent.width; height: Math.max(92, inside.height + 28); radius: Math.max(Theme.fieldRadius, 8); color: Theme.sunken
        border { width: activeFocus ? 2 : 1; color: activeFocus ? Theme.accent : Theme.outline }
        activeFocusOnTab: true
        Accessible.role: Accessible.EditableText
        Accessible.name: qsTr("Press the new keys")
        Keys.onShortcutOverride: event => event.accepted = true
        Keys.onPressed: event => {
            if (event.key === Qt.Key_Escape && event.modifiers === Qt.NoModifier) { event.accepted = true; Talk.close(); return }
            event.accepted = true
            const name = Options.keyName(event.key, event.modifiers)
            if (name !== "" && !event.isAutoRepeat) sheet.key = name
        }
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onPressed: e => { field.forceActiveFocus(); if (e.button !== Qt.LeftButton && e.button !== Qt.RightButton) sheet.mouse = Options.mouseName(e.button, e.modifiers) }
        }
        Column {
            id: inside
            anchors.centerIn: parent; width: parent.width - 28; spacing: 10
            Flow {
                anchors.horizontalCenter: parent.horizontalCenter; width: Math.min(parent.width, implicitWidth); spacing: 8
                Repeater {
                    model: [["key", Options.readable(sheet.key)], ["mouse", Options.readableMouse(sheet.mouse)]].filter(k => k[1] !== "")
                    Rectangle {
                        id: cap
                        required property var modelData
                        width: text.width + 14 + wipe.width; height: 44; radius: Math.min(8, Theme.buttonRadius); color: Theme.surface; border { width: 1; color: Theme.outline }
                        Label { id: text; x: 14; anchors.verticalCenter: parent.verticalCenter; text: cap.modelData[1]; weight: Theme.marked }
                        IconButton { id: wipe; objectName: "wipe " + cap.modelData[0]; anchors.right: parent.right; size: 44; icon: "close"; says: qsTr("Remove"); tint: Theme.dim; onClicked: { field.forceActiveFocus(); if (cap.modelData[0] === "key") sheet.key = ""; else sheet.mouse = "" } }
                    }
                }
            }
            Label { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; color: Theme.dim; size: Theme.small; text: qsTr("Press the new keys, or another button of the mouse here") }
        }
    }
    Segments {
        objectName: "how"
        visible: choices.length > 1 && (sheet.key !== "" || sheet.mouse !== "")
        width: parent.width; says: qsTr("How")
        choices: [[0, qsTr("Press")]].concat(sheet.now.canHold ? [[1, qsTr("While held")]] : []).concat(sheet.now.canSwitch ? [[2, qsTr("On and off")]] : [])
        value: sheet.how; onPicked: v => sheet.how = v
    }
    Label { objectName: "used"; visible: sheet.others.length > 0; width: parent.width; wrapMode: Text.Wrap; color: Theme.danger; text: qsTr("Used by: %1. It is taken away there.").arg(sheet.others.join(", ")) }
    Flow {
        width: parent.width; spacing: Theme.gap; layoutDirection: Qt.RightToLeft
        Button { objectName: "ok"; label: qsTr("Done"); onClicked: { const s = sheet; Options.setShortcut(s.values.id, s.key, s.mouse, s.how); Talk.close() } }
        Button { objectName: "cancel"; main: false; label: qsTranslate("QPlatformTheme", "Cancel"); onClicked: Talk.close() }
        Button { objectName: "reset"; visible: sheet.now.changed === true; main: false; label: qsTr("Reset"); onClicked: { Options.resetShortcut(sheet.values.id); Talk.close() } }
    }
}
