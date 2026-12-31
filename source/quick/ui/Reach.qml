import QtQuick
import SpeedyNote 1.0

// Makes what it lies in reachable with keys, and tells people who don't see it what it is.
// Tab goes there, Space and Enter press it. The ring is seen only by those who use keys.
Item {
    id: reach
    property string says
    property int role: Accessible.Button
    property bool on: false
    property bool available: true
    property real corner: Theme.buttonRadius
    signal pressed()
    signal held()
    anchors.fill: parent
    activeFocusOnTab: available
    Accessible.role: role
    Accessible.name: says
    Accessible.focusable: true
    Accessible.checkable: role === Accessible.CheckBox || role === Accessible.RadioButton
    Accessible.checked: on
    Accessible.selected: on
    Accessible.onPressAction: if (available) pressed()
    Accessible.onToggleAction: if (available) pressed()
    function presses(event) { return event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Select }
    Keys.onShortcutOverride: event => event.accepted = presses(event) || event.key === Qt.Key_Menu     // all others may be shortcuts
    Keys.onPressed: event => {
        const press = presses(event)
        if (!press && event.key !== Qt.Key_Menu) return
        event.accepted = true
        if (event.isAutoRepeat) return
        if (press) pressed(); else held()
    }
    Loader {
        active: reach.activeFocus && Form.keys
        anchors.fill: parent
        sourceComponent: Rectangle { radius: Math.min(reach.corner, height / 2); color: "transparent"; border { width: 2; color: Theme.accentText } }
    }
}
