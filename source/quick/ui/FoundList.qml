import QtQuick
import SpeedyNote 1.0

// Pages with something the search has found
ListView {
    id: list
    objectName: "found"
    signal went()
    clip: true; boundsBehavior: Flickable.StopAtBounds
    model: Find
    delegate: Item {
        id: line
        required property int index
        required property int number    // of the page, or 0 on a canvas
        required property int found
        required property string around
        required property bool now
        objectName: "result" + index
        width: list.width; height: 60
        function go() { Find.go(index); list.went() }
        Back { anchors { fill: parent; leftMargin: 4; rightMargin: 4; topMargin: 1; bottomMargin: 1 } radius: Theme.itemRadius; on: line.now; pressed: tap.pressed; hovered: hover.hovered }
        Label { x: 14; y: 9; text: line.number > 0 ? qsTr("Page %1").arg(line.number) : qsTr("On the canvas"); weight: Theme.marked; color: line.now ? Theme.chosenInk : Theme.text }
        Label { anchors { right: parent.right; rightMargin: 14 } y: 11; visible: line.found > 1; text: line.found; size: Theme.small; color: line.now ? Theme.chosenInk : Theme.dim }
        Label { x: 14; y: 32; width: parent.width - 28; elide: Text.ElideRight; maximumLineCount: 1; text: line.around; textFormat: Text.PlainText; size: Theme.small; color: line.now ? Theme.chosenInk : Theme.dim }
        HoverHandler { id: hover }
        Reach { says: qsTr("Page %1").arg(line.number) + ", " + line.around; on: line.now; corner: Theme.itemRadius; onPressed: line.go(); onActiveFocusChanged: if (activeFocus && Form.keys) list.positionViewAtIndex(line.index, ListView.Contain) }
        TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: line.go() }
    }
}
