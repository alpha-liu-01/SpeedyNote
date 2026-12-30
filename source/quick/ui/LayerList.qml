import QtQuick
import SpeedyNote 1.0

// The layers of the page, the topmost first. In a panel beside the page, and in a sheet on phones.
Column {
    id: layers
    property bool closes: false         // has a button for that
    property real most: 10000           // how high it may get
    signal closed()
    Item {
        width: parent.width; height: Theme.target
        Label { visible: !Layers.picking; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Layers"); size: layers.closes ? Theme.normal : Theme.large; weight: Theme.strong }
        Row {
            visible: Layers.picking; x: -8
            IconButton { icon: "close"; says: qsTr("Choose none"); onClicked: Layers.stopPicking() }
            Label { anchors.verticalCenter: parent.verticalCenter; text: qsTr("%n chosen", "", Layers.picked); weight: Theme.marked }
        }
        Row {
            anchors { right: parent.right; rightMargin: -8 }
            IconButton { objectName: "layerMerge"; visible: Layers.picking; label: qsTr("Merge"); available: Layers.picked > 1; onClicked: Layers.merge() }
            IconButton { objectName: "layerNew"; visible: !Layers.picking; icon: "add"; says: qsTr("New layer"); available: Layers.canChange; onClicked: Layers.add() }
            IconButton { visible: layers.closes && !Layers.picking; icon: "close"; says: qsTr("Close"); onClicked: layers.closed() }
        }
    }
    Label { id: own; objectName: "layersOwn"; visible: Layers.ownShown; width: parent.width; bottomPadding: 6; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignLeft; text: App.paged ? qsTr("Shown or hidden on all pages of this side") : qsTr("Shown or hidden on this side only"); color: Theme.dim; size: Theme.small }
    ListView {
        id: list
        objectName: "layers"
        x: -8; width: parent.width + 16
        height: Math.min(contentHeight, Math.max(96, layers.most - Theme.target - (own.visible ? own.height : 0) - (tools.visible ? tools.height : 0)))
        clip: true; boundsBehavior: Flickable.StopAtBounds; interactive: contentHeight > height
        model: Layers
        delegate: Item {
            id: line
            required property int index
            required property string name
            required property bool shown
            required property bool active
            required property bool picked
            objectName: "layer" + index
            width: list.width; height: 48
            function go() { if (Layers.picking) Layers.pick(index); else Layers.choose(index) }
            Back { anchors { fill: parent; topMargin: 1; bottomMargin: 1 } radius: Theme.itemRadius; on: Layers.picking ? line.picked : line.active; pressed: tap.pressed; hovered: hover.hovered }
            IconButton { z: 1; x: 2; anchors.verticalCenter: parent.verticalCenter; size: 44; objectName: "eye"; icon: line.shown ? "eye" : "eye-off"; says: line.shown ? qsTr("Hide %1").arg(line.name) : qsTr("Show %1").arg(line.name); available: Layers.canChange; tint: line.active && !Layers.picking ? Theme.chosenInk : line.shown ? Theme.text : Theme.dim; onClicked: Layers.toggleShown(line.index) }
            Label { x: 50; width: parent.width - x - 40; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter; text: line.name; textFormat: Text.PlainText; opacity: line.shown ? 1 : 0.5; color: line.active && !Layers.picking ? Theme.chosenInk : Theme.text; weight: line.active ? Theme.marked : Font.Normal }
            Icon { visible: Layers.picking ? line.picked : line.active; anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter } size: 18; name: Layers.picking ? "check" : "pen"; color: Theme.chosenInk }
            HoverHandler { id: hover }
            Reach { role: Accessible.RadioButton; says: line.name; on: line.active; corner: Theme.itemRadius; onPressed: line.go(); onHeld: Layers.pick(line.index) }
            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: line.go(); onLongPressed: { App.tick(); Layers.pick(line.index) } }
        }
    }
    Flow {                              // for the one in use
        id: tools
        visible: Layers.canChange && !Layers.picking
        x: -8; width: parent.width + 16; topPadding: 4
        IconButton { objectName: "layerUp"; size: 44; icon: "down"; rotation: 180; says: qsTr("Up"); available: Layers.now > 0; onClicked: Layers.move(Layers.now, Layers.now - 1) }
        IconButton { objectName: "layerDown"; size: 44; icon: "down"; says: qsTr("Down"); available: Layers.now >= 0 && Layers.now < Layers.count - 1; onClicked: Layers.move(Layers.now, Layers.now + 1) }
        IconButton { objectName: "layerRename"; size: 44; icon: "rename"; says: qsTr("Rename"); onClicked: Layers.rename(Layers.now) }
        IconButton { objectName: "layerCopy"; size: 44; icon: "copy"; says: qsTr("Duplicate"); onClicked: Layers.duplicate(Layers.now) }
        IconButton { objectName: "layerPick"; size: 44; icon: "select"; says: qsTr("Choose several"); available: Layers.count > 1; onClicked: Layers.startPicking() }
        IconButton { objectName: "layerDelete"; size: 44; icon: "delete"; says: qsTr("Delete"); tint: Theme.danger; available: Layers.count > 1; onClicked: Layers.remove(Layers.now) }
    }
}
