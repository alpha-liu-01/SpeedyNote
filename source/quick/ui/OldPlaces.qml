import QtQuick
import SpeedyNote 1.0

// Where notebooks are that are in no notes folder, and what is to happen with each place
Column {
    id: all
    // Chosen by the user; nothing for those that are as they came
    property var chosen: ({})
    readonly property var places: Shelf.oldPlaces.map(p => Object.assign({}, p, chosen[p.id] || {}, { can: p.stays, stays: !!(chosen[p.id] && chosen[p.id].stays) }))
    readonly property int moving: places.reduce((sum, p) => sum + (p.on ? p.count : 0), 0)
    readonly property var stay: places.filter(p => p.stays).map(p => p.id)
    function go() { Shelf.settle(places.filter(p => p.on).map(p => p.id), stay) }
    function flip(place, what) { const now = Object.assign({}, chosen); now[place.id] = { on: what === "on" ? !place.on : false, stays: what === "stays" ? !place.stays : false }; chosen = now }
    component Tick: Item {
        id: tick
        property bool on
        property string says
        signal clicked()
        width: 44; height: 44
        Rectangle {
            anchors.centerIn: parent; width: 22; height: 22; radius: Math.min(5, Theme.buttonRadius); color: tick.on ? Theme.accent : "transparent"; border { width: tick.on ? 0 : 2; color: Theme.dim }
            Icon { visible: tick.on; anchors.centerIn: parent; name: "check"; size: 16; color: Theme.accentInk }
        }
        Reach { role: Accessible.CheckBox; says: tick.says; on: tick.on; onPressed: tick.clicked() }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: tick.clicked() }
    }
    component Small: Label { width: parent.width; size: Theme.small; color: Theme.dim }
    spacing: 4
    Repeater {
        model: all.places
        Column {
            id: place
            required property var modelData
            required property int index
            objectName: "place" + index
            width: all.width
            Item {
                width: parent.width; height: Math.max(48, names.height + 10)
                Tick { objectName: "move"; x: -10; says: qsTr("Move the notebooks from %1").arg(place.modelData.name); on: place.modelData.on; onClicked: all.flip(place.modelData, "on") }
                Column {
                    id: names
                    x: 40; y: 10; width: parent.width - 40; spacing: 1
                    Label { width: parent.width; elide: Text.ElideRight; text: place.modelData.name + "  \u00b7  " + place.modelData.count; weight: Theme.marked }
                    Small { text: place.modelData.about; elide: Text.ElideMiddle }
                    Small { text: place.modelData.books; wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight }
                }
            }
            Item {
                visible: place.modelData.can; width: parent.width; height: Math.max(44, words.height + 8)
                Tick { objectName: "stay"; x: 30; anchors.verticalCenter: parent.verticalCenter; says: words.text; on: place.modelData.stays; onClicked: all.flip(place.modelData, "stays") }
                Label { id: words; x: 80; width: parent.width - 80; wrapMode: Text.Wrap; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Leave them there and use this folder as well"); size: Theme.small }
            }
        }
    }
}
