import QtQuick
import SpeedyNote 1.0

// Next to what the lasso has selected
Surface {
    id: menu
    objectName: "selection"
    property real topLimit: 12
    property real leftLimit: 0          // a sidebar
    property real rightLimit: 0
    property bool recolor: false
    readonly property rect at: App.selection
    readonly property bool below: at.y + at.height + 34 + height < parent.height - 60
    visible: at.width > 0 && !App.writing
    onVisibleChanged: recolor = false
    deep: true
    radius: Theme.trayRadius
    width: (recolor ? colors.width : actions.width) + 12; height: Theme.target + 6
    x: Math.max(12 + leftLimit, Math.min(parent.width - rightLimit - width - 12, at.x + at.width / 2 - width / 2))
    y: Math.max(topLimit, below ? at.y + at.height + 30 : at.y - height - 44)
    Row {
        id: actions
        x: 6; y: 3; visible: !menu.recolor
        IconButton { objectName: "copy"; icon: "copy"; label: menu.parent.width < 600 ? "" : qsTr("Copy"); says: qsTr("Copy"); onClicked: App.run("edit.copy") }
        IconButton { objectName: "cut"; icon: "cut"; says: qsTr("Cut"); onClicked: App.run("edit.cut") }
        IconButton { objectName: "delete"; icon: "delete"; says: qsTr("Delete"); tint: Theme.danger; onClicked: App.run("edit.delete") }
        Line { anchors.verticalCenter: parent.verticalCenter }
        Item {
            width: Theme.target; height: width
            Rectangle {
                anchors.centerIn: parent; width: 24; height: 24; radius: 12; border.color: Theme.outline
                gradient: Gradient { orientation: Gradient.Horizontal; GradientStop { position: 0; color: "#da4453" } GradientStop { position: 0.5; color: "#fdbc4b" } GradientStop { position: 1; color: "#1d99f3" } }
            }
            Reach { objectName: "recolor"; says: qsTr("Colour"); onPressed: menu.recolor = true }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: menu.recolor = true }
        }
        IconButton { icon: "close"; says: qsTr("Close"); onClicked: App.clearSelection() }
    }
    Row {
        id: colors
        x: 6; y: 3; visible: menu.recolor
        IconButton { icon: "back"; says: qsTr("Back"); onClicked: menu.recolor = false }
        Swatches { anchors.verticalCenter: parent.verticalCenter; columns: 8; size: Math.min(44, Math.floor((menu.parent.width - 90) / 8)); spacing: 0
            colors: ["#232629", "#da4453", "#f67400", "#fdbc4b", "#27ae60", "#1d99f3", "#8e44ad", "#7f8c8d"]
            onPicked: (i, c) => { App.recolorSelection(c); menu.recolor = false } }
    }
}
