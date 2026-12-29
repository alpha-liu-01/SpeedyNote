import QtQuick
import SpeedyNote 1.0

// The way back, the name of the notebook and the way to the others that are open
Surface {
    id: sign
    property bool paged: false          // with the page below the name
    property real most: 300
    width: row.width + 8; height: Theme.target + 2; radius: Theme.trayRadius
    Row {
        id: row
        x: 4; y: 1
        IconButton { objectName: "home"; icon: "home"; says: qsTr("Notebooks"); onClicked: App.showLauncher() }
        Line { anchors.verticalCenter: parent.verticalCenter }
        Item {
            id: name
            objectName: "name"
            readonly property bool two: sign.paged && App.paged
            width: Math.min(sign.most - Theme.target - 8, Math.max(title.implicitWidth, number.visible ? number.implicitWidth : 0) + 44); height: Theme.target
            function go() { App.panel = App.panel === "tabs" ? "" : "tabs" }
            Label { id: title; x: 10; y: name.two ? 4 : (parent.height - height) / 2; width: parent.width - 40; elide: Text.ElideRight; horizontalAlignment: Text.AlignLeft; text: App.tabs[App.tab] || ""; weight: Theme.marked }
            Label { id: number; visible: name.two; x: 10; y: parent.height - height - 5; text: App.pageNumber + " / " + App.pageCount; color: Theme.dim; size: 12 }
            Icon { anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter } name: "down"; size: 18; color: Theme.dim }
            Reach { says: qsTr("%1, open notebooks").arg(title.text); onPressed: name.go() }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: name.go() }
        }
    }
}
