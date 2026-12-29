import QtQuick
import SpeedyNote 1.0

// The pages of the notebook, in the sidebar or in a sheet. Only what is seen is made, however many there are.
GridView {
    id: grid
    objectName: "pages"
    property int across: Math.max(3, Math.floor(width / 84))
    signal went()
    clip: true; boundsBehavior: Flickable.StopAtBounds
    leftMargin: 6; rightMargin: 6; topMargin: 8; bottomMargin: 8
    cellWidth: Math.floor((width - 12) / across); cellHeight: Math.round(cellWidth * 1.2)
    model: App.pageCount
    Component.onCompleted: positionViewAtIndex(App.pageNumber - 1, GridView.Center)
    delegate: Item {
        id: cell
        required property int index
        readonly property bool on: index + 1 === App.pageNumber
        objectName: "page" + (index + 1)
        width: grid.cellWidth; height: grid.cellHeight
        Rectangle {
            anchors { fill: parent; margins: 6 }
            radius: Math.min(8, Theme.tileRadius); color: cell.on ? Theme.chosen : Theme.surface
            border { width: cell.on ? 2 : 1; color: cell.on ? Theme.accent : Theme.outline }
            Label { anchors.centerIn: parent; text: cell.index + 1; weight: cell.on ? Theme.marked : Font.Normal; color: cell.on ? Theme.chosenInk : Theme.text }
        }
        function go() { App.goToPage(index + 1); grid.went() }
        Reach { says: qsTr("Page %1").arg(cell.index + 1); on: cell.on; corner: 8; onPressed: cell.go(); onActiveFocusChanged: if (activeFocus) grid.positionViewAtIndex(cell.index, GridView.Contain) }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: cell.go() }
    }
}
