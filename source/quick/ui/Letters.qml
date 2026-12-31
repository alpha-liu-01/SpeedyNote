import QtQuick
import SpeedyNote 1.0

// Font, size and colours: of what is typed, of a box, or of those that come
Column {
    id: letters
    property string of: "typing"
    property var look: ({})
    function read() { look = Words.lookOf(of) }
    Component.onCompleted: read()
    onOfChanged: read()
    Connections { target: Words; function onLookChanged() { letters.read() } }
    spacing: 10
    Item {
        id: font
        objectName: "font"
        width: parent.width; height: Math.max(48, Theme.target)
        function go() { Talk.open("font", { of: letters.of }) }
        Rectangle { anchors { fill: parent; leftMargin: -8; rightMargin: -8 } radius: Theme.itemRadius; color: Theme.text; opacity: tap.pressed ? 0.08 : 0 }
        Label { id: word; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Font") }
        Label { anchors { verticalCenter: parent.verticalCenter; left: word.right; leftMargin: 16; right: next.left; rightMargin: 6 } horizontalAlignment: Text.AlignRight; elide: Text.ElideRight; color: Theme.dim; text: letters.look.font || qsTr("Of the system") }
        Icon { id: next; anchors { right: parent.right; verticalCenter: parent.verticalCenter } name: "next"; size: 18; color: Theme.dim }
        Reach { says: word.text; corner: Theme.itemRadius; onPressed: font.go() }
        TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: font.go() }
    }
    Item {
        width: parent.width; height: size.height
        Label { id: title; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Size") }
        Slider {
            id: size
            objectName: "size"
            readonly property var all: Words.sizes
            anchors { left: title.right; leftMargin: 12; right: number.left; rightMargin: 4 }
            says: title.text; from: 0; to: all.length - 1; step: 1
            value: { const now = letters.look.size || 16; let at = 0; while (at < all.length - 1 && all[at] < now - 0.01) ++at; return at }
            onMoved: v => Words.change(letters.of, "size", all[v])
        }
        Label { id: number; width: 34; horizontalAlignment: Text.AlignRight; anchors { right: parent.right; verticalCenter: parent.verticalCenter } text: Math.round((letters.look.size || 16) * 10) / 10; color: Theme.dim }
    }
    Switch { objectName: "onLines"; visible: letters.of === "new"; width: parent.width; label: qsTr("On the lines of the paper"); on: letters.look.lines === true; onTurned: on => Words.change("new", "lines", on) }
    LetterColors { width: parent.width; of: letters.of; look: letters.look }
}
