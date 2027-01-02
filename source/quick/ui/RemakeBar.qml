import QtQuick
import SpeedyNote 1.0

// Ink was tidied, or became text, on the page itself: how much, or in which letters, while one looks at it. And the way back afterwards
Item {
    id: root
    property real topLimit: 12
    property real leftLimit: 0          // a sidebar
    property real rightLimit: 0
    readonly property real room: width - leftLimit - rightLimit
    readonly property bool tidies: Remake.trying === "tidy"
    Surface {
        id: bar
        objectName: "remakeBar"
        visible: Remake.trying !== ""
        readonly property bool small: root.room < 600
        readonly property real pad: 11
        deep: true; radius: Theme.trayRadius
        readonly property real wanted: Math.max(choices.implicitWidth, root.tidies ? 340 : 230)
        width: Math.min(root.room - 16, small ? 460 : pad * 2 + wanted + 14 + buttons.width)
        height: small ? choices.height + buttons.height + 30 : Math.max(choices.height, buttons.height) + 2 * pad
        x: root.leftLimit + (root.room - width) / 2
        y: root.height - height - (Form.layout === "phone" ? 154 : Form.layout === "tray" && App.trayEdge === "bottom" ? 86 : 76) - Form.insetBottom
        Segments {
            id: choices
            objectName: "remakeChoices"
            x: bar.pad; y: bar.pad
            width: bar.small ? bar.width - 2 * bar.pad : bar.wanted
            says: root.tidies ? qsTr("Tidy up") : qsTr("Letters")
            choices: root.tidies ? [[0, qsTr("As written")], [1, qsTr("Straight")], [2, qsTr("Even")], [3, qsTr("Smooth")]] : [["hand", qsTr("Handwriting")], ["print", qsTr("Print")]]
            value: root.tidies ? Remake.strength : Remake.letters
            onPicked: v => { if (root.tidies) Remake.strength = v; else Remake.letters = v }
        }
        Row {
            id: buttons
            anchors { right: parent.right; rightMargin: bar.pad; bottom: parent.bottom; bottomMargin: bar.small ? 8 : (bar.height - height) / 2 }
            spacing: 4
            Ring { visible: Remake.waits; anchors.verticalCenter: parent.verticalCenter; value: 0.25; RotationAnimation on rotation { running: Remake.waits && bar.visible; from: 0; to: 360; duration: 900; loops: Animation.Infinite } }
            Button { objectName: "remakeCancel"; main: false; label: root.tidies || Remake.waits ? qsTr("Cancel") : qsTr("Back to my ink"); onClicked: Remake.cancel() }
            Button { objectName: "remakeDone"; label: qsTr("Done"); available: !Remake.waits; onClicked: Remake.done() }
        }
    }
    Surface {                           // as long as nothing else was done
        objectName: "remakeBack"
        visible: Remake.canGoBack && Remake.trying === ""
        width: way.width + 4; height: Math.max(50, Theme.target + 2); radius: Math.min(Theme.trayRadius, height / 2)
        x: root.width - root.rightLimit - width - 14; y: root.topLimit + 2
        IconButton { id: way; x: 2; anchors.verticalCenter: parent.verticalCenter; icon: "undo"; label: qsTr("Back to my ink"); onClicked: Remake.goBack() }
    }
}
