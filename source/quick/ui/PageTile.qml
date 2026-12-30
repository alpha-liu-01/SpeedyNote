import QtQuick
import SpeedyNote 1.0

// A page in the sidebar or the overview: its picture, and below it the number. Dragging moves it: with the mouse at once,
// with a finger after holding it, so that the list can be scrolled.
Item {
    id: cell
    required property int index
    required property string uuid
    required property string picture    // its address, another one after each change
    required property real shape        // height by width
    required property bool picked
    required property bool notes        // there are some on it
    required property string bookmark   // its name, or nothing
    readonly property int number: index + 1
    readonly property bool on: number === App.pageNumber
    readonly property int corner: Math.min(8, Theme.tileRadius)
    property bool lifted: false
    property bool carried: false        // by the mouse or a finger
    property bool hovered: false
    property bool later: false          // what is in it is made in the next frames: with an overview full of them, one would wait for that
    property real tall: 1.3             // of the tallest one: all rows are as high
    property bool lastInRow: false
    readonly property bool between: Pages.canChange && !Pages.picking && !cell.lifted && (cell.on || cell.hovered)
    z: between ? 2 - index % 100 / 100 : 0     // its sign lies over the next one
    signal went()
    signal asked(int after, Item at)    // for a page there
    signal dragged(bool on)
    signal movedTo(point at)            // in the window
    // While the grid is moved they are used again for other pages. Without the picture of the one before.
    property bool pooled: false
    GridView.onPooled: { pooled = true; lifted = false }
    GridView.onReused: pooled = false
    GridView.delayRemove: carried         // it goes on when the grid has scrolled far away
    objectName: "page" + number
    function go() { if (Pages.picking) Pages.pick(number); else { App.goToPage(number); went() } }
    component Carried: DragHandler {
        target: null
        enabled: Pages.canChange
        onActiveChanged: { cell.carried = active; cell.dragged(active) }
        onCentroidChanged: if (active) cell.movedTo(cell.mapToItem(null, centroid.position))
    }
    component Between: Item {
        id: gap
        property int after
        property real middle: 22        // of the sign: at the edges of the list it stands further in, or it would be cut off
        width: 44; height: 44; y: 6 + (Math.round((cell.width - 16) * cell.tall) - height) / 2
        Rectangle {
            x: gap.middle - 12; anchors.verticalCenter: parent.verticalCenter; width: 24; height: 24; radius: 12; color: Theme.surface; border { width: 1; color: Theme.outline }
            Icon { anchors.centerIn: parent; name: "add"; size: 16; color: Theme.accentText }
        }
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Add a page here")
        Accessible.onPressAction: cell.asked(after, gap)
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: cell.asked(gap.after, gap) }
    }
    Loader { anchors.fill: parent; asynchronous: cell.later; sourceComponent: inside }
    Component {
        id: inside
        Item {
            Item {
                id: place                       // as wide as all others, and as high as the tallest
                x: 8; y: 6; width: parent.width - 16; height: Math.round(width * cell.tall)
                Rectangle {
                    id: paper
                    anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom }
                    width: Math.round(Math.min(place.width, place.height / cell.shape)); height: Math.round(width * cell.shape)
                    radius: cell.corner; color: Theme.surface
                    scale: tap.pressed ? 0.97 : 1
                    Behavior on scale { NumberAnimation { duration: Theme.quick } }
                    Label { anchors.centerIn: parent; visible: shot.status !== Image.Ready; text: cell.number; color: Theme.dim; size: Theme.large }
                    Image {
                        id: shot
                        anchors.fill: parent
                        asynchronous: true
                        retainWhileLoading: true
                        sourceSize: Qt.size(width, height)
                        source: width > 0 && !cell.pooled ? "image://page/" + cell.picture + "/" + Math.round(1000 * paper.radius / paper.width) : ""
                    }
                    Rectangle { anchors.fill: parent; radius: paper.radius; color: "transparent"; border { width: cell.on || cell.picked ? 2 : 1; color: cell.on || cell.picked ? Theme.accent : Theme.outline } }
                    Rectangle { anchors.fill: parent; radius: paper.radius; color: cell.picked ? Theme.accent : "#000000"; opacity: cell.picked ? 0.12 : hover.hovered ? 0.05 : 0 }
                    Loader {
                        active: Pages.picking
                        anchors { right: parent.right; top: parent.top; margins: 6 }
                        sourceComponent: Rectangle {
                            width: 26; height: 26; radius: 13; color: cell.picked ? Theme.accent : Theme.surface; border { width: cell.picked ? 0 : 2; color: Theme.dim }
                            Icon { visible: cell.picked; anchors.centerIn: parent; name: "check"; size: 16; color: Theme.accentInk }
                        }
                    }
                    Loader { active: cell.bookmark !== ""; x: 6; y: -2; sourceComponent: Icon { name: "bookmark"; filled: true; size: 20; color: Theme.accent } }
                }
            }
            Row {
                anchors { top: place.bottom; topMargin: 3; horizontalCenter: place.horizontalCenter }
                spacing: 4
                Label { text: cell.number; color: cell.on ? Theme.accentText : Theme.dim; size: Theme.small; weight: cell.on ? Theme.marked : Font.Normal }
                Loader { active: cell.notes; visible: active; anchors.verticalCenter: parent.verticalCenter; sourceComponent: Icon { objectName: "noteSign"; name: "note"; size: 14; color: Theme.dim } }
            }
            Reach {
                says: qsTr("Page %1").arg(cell.number) + (cell.bookmark !== "" ? ", " + cell.bookmark : "") + (cell.notes ? ", " + qsTr("with notes") : "")
                role: Pages.picking ? Accessible.CheckBox : Accessible.Button
                on: Pages.picking ? cell.picked : cell.on; corner: cell.corner + 4
                onPressed: cell.go(); onHeld: Pages.pick(cell.number)
                onActiveFocusChanged: if (activeFocus && Form.keys) cell.GridView.view.positionViewAtIndex(cell.index, GridView.Contain)
            }
            HoverHandler { id: hover; onHoveredChanged: cell.hovered = hovered }
            TapHandler {
                id: tap
                gesturePolicy: TapHandler.ReleaseWithinBounds
                acceptedModifiers: Qt.NoModifier
                onTapped: cell.go()
                onLongPressed: { App.tick(); if (!cell.picked) Pages.pick(cell.number); cell.lifted = Pages.canChange }
            }
            TapHandler { acceptedModifiers: Qt.ControlModifier; onTapped: Pages.pick(cell.number) }
            TapHandler { acceptedModifiers: Qt.ShiftModifier; onTapped: Pages.pickUpTo(cell.number) }
            PointHandler { id: held; onActiveChanged: if (!active) cell.lifted = false }
            Carried { id: mouse; acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad; dragThreshold: 8 }
            Carried { id: finger; acceptedDevices: PointerDevice.TouchScreen | PointerDevice.Stylus; dragThreshold: cell.lifted ? 6 : 30000 }

            // Where another page can come, around the one in use or under the mouse. The footer and the shortcuts do it, too.
            Loader {
                active: cell.between
                x: cell.width - (cell.lastInRow ? 44 : 22)
                sourceComponent: Between { objectName: "between"; after: cell.number; middle: cell.lastInRow ? 31 : 22 }
            }
            Loader { active: cell.between && cell.index === 0; sourceComponent: Between { objectName: "before"; after: 0; middle: 13 } }
        }
    }
}
