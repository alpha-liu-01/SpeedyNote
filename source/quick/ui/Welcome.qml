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
    /// There are notebooks from before there was a notes folder
    readonly property bool updated: Shelf.oldPlaces.length > 0
    property bool details: false
    function done(move) { if (move && updated) old.go(); App.closeCover() }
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
            Label { width: parent.width; wrapMode: Text.Wrap; text: root.updated ? qsTr("SpeedyNote 2 is new from the ground up") : qsTr("Welcome to SpeedyNote"); size: 26; weight: Theme.strong }
            Small { size: Theme.normal; text: root.updated ? qsTr("Your notebooks are all still there, and nothing is moved unless you say so.") : qsTr("Two or three questions, and you can write. The settings have all of this, too.") }
            Card {
                visible: root.updated
                title: old.moving > 0 ? qsTr("%n notebook(s) can move to your notes folder", "", old.moving) : qsTr("Your notebooks can move to a notes folder")
                Small { text: Shelf.hasFiles ? qsTr("Notebooks now have a folder of their own: %1. Other programs and your backup can see them there, and they can be in folders.").arg(Shelf.roots[0].shown) : qsTr("Notebooks can be in folders now.") }
                Item {
                    objectName: "details"
                    width: parent.width; height: 44
                    Row {
                        height: 44; spacing: 4
                        Label { anchors.verticalCenter: parent.verticalCenter; text: root.details ? qsTr("Hide the list") : qsTr("Show and choose"); color: Theme.accentText; weight: Theme.marked }
                        Icon { anchors.verticalCenter: parent.verticalCenter; name: "next"; size: 18; color: Theme.accentText; rotation: root.details ? 90 : 0 }
                    }
                    Reach { says: root.details ? qsTr("Hide the list") : qsTr("Show and choose"); onPressed: root.details = !root.details }
                    TapHandler { onTapped: root.details = !root.details }
                }
                OldPlaces { id: old; visible: root.details; width: parent.width }
            }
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
                visible: Form.choosable && !root.updated
                title: qsTr("Your tools")
                LayoutTiles { width: parent.width; value: root.layout; onPicked: v => Options.set("ui/layout", v) }
            }
        }
    }
    Rectangle {
        id: foot
        anchors.bottom: parent.bottom; width: parent.width; height: 72 + Form.insetBottom; color: Theme.bar
        Rectangle { width: parent.width; height: 1; color: Theme.outline; visible: Theme.outlined }
        Row {
            anchors.horizontalCenter: parent.horizontalCenter; y: 14; spacing: Theme.gap
            Button { objectName: "notNow"; visible: root.updated && old.moving > 0; main: false; label: qsTr("Not now"); onClicked: root.done(false) }
            Button { objectName: "begin"; label: root.updated && old.moving > 0 ? qsTr("Move %1 and start").arg(old.moving) : qsTr("Start"); onClicked: root.done(true) }
        }
    }
}
