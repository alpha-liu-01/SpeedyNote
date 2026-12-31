import QtQuick
import SpeedyNote 1.0

// A place in the launcher: icon or mark, name, how many notebooks, and for folders whether what is in them is shown
Item {
    id: line
    property string icon
    property color dot: "transparent"   // of a mark, instead of the icon
    property string name
    property int count: 0
    property int depth: 0
    property bool on: false
    property bool more: false           // it can be opened to see what is in it
    property bool open: false
    property bool there: true
    property bool over: false           // something is dragged onto it
    signal picked()
    signal asked()                      // for its menu
    signal toggled()
    height: Math.max(44, Theme.target)
    opacity: there ? 1 : 0.5
    Back {
        anchors { fill: parent; topMargin: 1; bottomMargin: 1 }
        radius: Math.min(Theme.buttonRadius, height / 2); on: line.on; pressed: tap.pressed; hovered: hover.hovered
        Rectangle { visible: line.on && Theme.choiceBar; anchors.verticalCenter: parent.verticalCenter; width: 3; height: 16; radius: 1.5; color: Theme.accent }
    }
    Rectangle { visible: line.over; anchors { fill: parent; topMargin: 1; bottomMargin: 1 } radius: Math.min(Theme.buttonRadius, height / 2); color: "transparent"; border { width: 2; color: Theme.accent } }
    Icon { visible: line.icon !== ""; x: 14 + line.depth * 18; anchors.verticalCenter: parent.verticalCenter; name: line.icon; filled: line.on; size: 20; color: line.on ? Theme.chosenInk : Theme.dim }
    Rectangle { visible: line.icon === ""; x: 17; anchors.verticalCenter: parent.verticalCenter; width: 14; height: 14; radius: 7; color: line.dot }
    Label {
        x: 46 + line.depth * 18; anchors.verticalCenter: parent.verticalCenter
        width: parent.width - x - (line.more ? 44 : number.visible ? number.width + 20 : 10)
        elide: Text.ElideRight; text: line.name; color: line.on ? Theme.tabInk : Theme.text; weight: line.on ? Theme.marked : Font.Normal
    }
    Label { id: number; visible: line.count > 0 && !line.more; anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter } text: line.count; color: Theme.dim; size: Theme.small }
    HoverHandler { id: hover }
    Reach { says: line.there ? line.name : qsTr("%1, not there right now").arg(line.name); on: line.on; onPressed: line.picked(); onHeld: line.asked() }
    TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: line.picked(); onLongPressed: { App.tick(); line.asked() } }
    TapHandler { acceptedButtons: Qt.RightButton; acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad; onTapped: line.asked() }
    IconButton {
        visible: line.more; objectName: "more"
        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
        size: 44; icon: "next"; says: line.open ? qsTr("Close %1").arg(line.name) : qsTr("Open %1").arg(line.name); tint: Theme.dim; rotation: line.open ? 90 : 0
        Behavior on rotation { NumberAnimation { duration: Theme.quick } }
        onClicked: line.toggled()
    }
}
