import QtQuick
import SpeedyNote 1.0

// Which folder this is. Those it is in can be tapped.
Row {
    id: way
    property int most: 3                // so many of them, the last ones
    readonly property var parts: [{ id: "all", name: qsTr("All notebooks") }].concat(Library.way).slice(-most)
    property real room: 400
    clip: true
    Repeater {
        model: way.parts
        Row {
            id: part
            required property var modelData
            required property int index
            readonly property bool last: index === way.parts.length - 1
            Icon { visible: part.index > 0; name: "next"; size: 16; color: Theme.dim; anchors.verticalCenter: parent.verticalCenter }
            Item {
                width: name.width + 16; height: 44
                Back { visible: !part.last; anchors { fill: parent; topMargin: 4; bottomMargin: 4 } radius: Math.min(Theme.buttonRadius, height / 2); pressed: tap.pressed; hovered: hover.hovered }
                Label { id: name; anchors.centerIn: parent; width: Math.min(implicitWidth, way.room * (part.last ? 0.5 : 0.44 / (way.parts.length - 1))); elide: Text.ElideRight; text: part.modelData.name; color: part.last ? Theme.text : Theme.dim; size: part.last ? Theme.large : Theme.normal; weight: part.last ? Theme.strong : Font.Normal }
                HoverHandler { id: hover; enabled: !part.last }
                Reach { visible: !part.last; says: part.modelData.name; onPressed: Library.place = part.modelData.id }
                TapHandler { id: tap; enabled: !part.last; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: Library.place = part.modelData.id }
            }
        }
    }
}
