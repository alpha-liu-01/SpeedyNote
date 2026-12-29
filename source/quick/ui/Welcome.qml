import QtQuick
import SpeedyNote 1.0

// The first start: a few questions on one page. All of it is in the settings, too, so it can be left at once.
Rectangle {
    id: root
    objectName: "welcome"
    property bool solid: true
    color: Theme.page
    focus: true
    Component.onCompleted: forceActiveFocus()
    Keys.onEscapePressed: App.closeCover()
    TapHandler {}
    property string hand: Options.value("ui/hand")
    property string layout: Options.value("ui/layout")
    Connections { target: Options; function onChanged(key) { if (key === "ui/hand") root.hand = Options.value(key); else if (key === "ui/layout") root.layout = Options.value(key) } }
    component Card: Rectangle {
        default property alias inside: col.data
        property string title
        width: parent.width; height: col.height + 32; radius: Theme.tileRadius; color: Theme.surface; border { width: Theme.outlined ? 1 : 0; color: Theme.outline }
        Column {
            id: col
            x: 18; y: 16; width: parent.width - 36; spacing: 10
            Label { width: parent.width; wrapMode: Text.Wrap; text: title; weight: Theme.strong }
        }
    }
    component Small: Label { width: parent.width; wrapMode: Text.Wrap; size: Theme.small; color: Theme.dim }
    Flickable {
        anchors { fill: parent; bottomMargin: foot.height; leftMargin: Form.insetLeft; rightMargin: Form.insetRight }
        contentHeight: page.y + page.height + 24; clip: true; boundsBehavior: Flickable.StopAtBounds
        Column {
            id: page
            anchors.horizontalCenter: parent.horizontalCenter
            y: Form.insetTop + (Form.narrow || Form.low ? 24 : 48); width: Math.min(parent.width - 32, 560); spacing: 14
            Label { width: parent.width; wrapMode: Text.Wrap; text: qsTr("Welcome to SpeedyNote"); size: 26; weight: Theme.strong }
            Small { size: Theme.normal; text: qsTr("Two or three questions, and you can write. The settings have all of this, too.") }
            Card {
                title: qsTr("You write with")
                Segments { objectName: "hand"; width: parent.width; says: qsTr("You write with"); choices: [["left", qsTr("Left hand")], ["right", qsTr("Right hand")]]; value: root.hand; onPicked: v => Options.set("ui/hand", v) }
                Small { text: qsTr("Pens and pages go to the other side, where your hand doesn't cover them.") }
            }
            Card {
                title: qsTr("Light or dark")
                Segments { objectName: "look"; width: parent.width; says: qsTr("Light or dark"); choices: [["system", qsTr("As the system")], ["light", qsTr("Light")], ["dark", qsTr("Dark")]]; value: Theme.look; onPicked: v => Theme.look = v }
            }
            Card {
                visible: Form.choosable
                title: qsTr("Your tools")
                LayoutTiles { width: parent.width; value: root.layout; onPicked: v => Options.set("ui/layout", v) }
            }
        }
    }
    Rectangle {
        id: foot
        anchors.bottom: parent.bottom; width: parent.width; height: 72 + Form.insetBottom; color: Theme.bar
        Rectangle { width: parent.width; height: 1; color: Theme.outline; visible: Theme.outlined }
        Button { objectName: "begin"; anchors.horizontalCenter: parent.horizontalCenter; y: (72 - height) / 2; label: qsTr("Start"); onClicked: App.closeCover() }
    }
}
