import QtQuick
import SpeedyNote 1.0

// A card beside the page. It lies on the desk, so it is as large as the page is shown. Fingers move the page here,
// too; a tap opens it.
Item {
    id: pin
    required property var modelData
    property Item area                  // of the canvas
    property Item onPage: Cards.canvas  // see QuickInput
    readonly property var card: modelData.card
    readonly property bool folded: modelData.folded === true
    readonly property bool bare: Cards.look === "B"
    readonly property int highest: 340
    readonly property real whole: things.y + things.height + (bare ? 4 : 10)
    readonly property string about: card.words || (card.things.length > 0 ? card.things[0].text : "")
    property real dx: 0                 // while it is dragged, on a canvas without edges
    property real dy: 0
    objectName: "pinned"
    x: modelData.x + dx; y: modelData.y + dy; z: dx !== 0 || dy !== 0 ? 1 : 0
    width: Cards.cardWidth; height: folded ? 38 : Math.min(highest, whole)
    opacity: Cards.open && Cards.card.id === modelData.id ? 0 : 1
    function tell() { if (things.item) Cards.setHeight(modelData.id, Math.min(highest, whole)) }
    onWholeChanged: tell()
    Component.onCompleted: tell()
    function tapAt(p) { const at = mapToItem(area, 0, 0), to = mapToItem(area, width, height); Cards.openPinned(modelData.id, Qt.rect(at.x, at.y, to.x - at.x, to.y - at.y)) }

    Rectangle { visible: !pin.bare; anchors.fill: parent; radius: Math.min(12, Theme.radius); color: Theme.surface; border { width: 1; color: Theme.outline } }
    Rectangle { visible: pin.bare; width: 3; height: parent.height; radius: 1.5; color: pin.card.color }
    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: pin.tapAt(Qt.point(0, 0)) }
    Reach { says: qsTr("Pinned: %1").arg(pin.about); corner: Theme.radius; onPressed: pin.tapAt(Qt.point(0, 0)) }
    Rectangle { visible: !pin.bare && head.visible; x: 12; y: head.y + (head.height - height) / 2; width: 9; height: 9; radius: 4.5; color: pin.card.color; border { width: 1; color: "#30000000" } }
    Label {
        id: head
        visible: pin.folded || pin.card.words !== ""
        x: pin.bare ? 12 : 28; y: pin.folded ? (38 - height) / 2 : pin.bare ? 0 : 9; width: pin.width - x - 12
        elide: Text.ElideRight; maximumLineCount: 1; textFormat: Text.PlainText
        text: pin.folded ? pin.about : pin.card.words; size: 12; weight: pin.bare ? Font.Normal : Theme.strong; color: pin.folded ? Theme.text : Theme.dim
    }
    Item {
        visible: !pin.folded
        width: pin.width; height: pin.height - 1; clip: pin.whole > pin.highest
        Loader {
            id: things
            active: !pin.folded || pin.modelData.measured
            x: 12; y: head.visible ? head.y + head.height + 4 : pin.bare ? 0 : 8; width: pin.width - (pin.bare ? 12 : 24)
            onLoaded: pin.tell()
            sourceComponent: CardThings { of: pin.modelData.id; card: pin.card; boxes: !pin.bare; letters: 13; onOpened: pin.tapAt(Qt.point(0, 0)) }
        }
        Rectangle {                     // there is more
            visible: parent.clip; width: parent.width - 2; x: 1; height: 28; y: parent.height - height
            gradient: Gradient { GradientStop { position: 0; color: "transparent" } GradientStop { position: 1; color: pin.bare ? Theme.around : Theme.surface } }
        }
    }
    Item {                              // where fingers move the card, and not the page
        property bool grip: true
        objectName: "grip"
        visible: !App.paged && !App.readOnly
        width: pin.bare ? 26 : pin.width; height: pin.bare ? pin.height : 32; x: pin.bare ? -12 : 0
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: pin.tapAt(Qt.point(0, 0)) }
        DragHandler {
            property point last
            target: null; dragThreshold: 6
            onTranslationChanged: if (active) { last = Qt.point(activeTranslation.x, activeTranslation.y); pin.dx = last.x / Cards.zoom; pin.dy = last.y / Cards.zoom }
            onActiveChanged: if (!active && (pin.dx !== 0 || pin.dy !== 0)) { Cards.movePinned(pin.modelData.id, last.x, last.y); pin.dx = 0; pin.dy = 0 }
        }
    }
}
