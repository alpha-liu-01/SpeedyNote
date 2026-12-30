import QtQuick
import SpeedyNote 1.0

// The way back, the name of the notebook and the way to the others that are open
Surface {
    id: sign
    property bool paged: false          // with the page below the name
    property bool first: false          // of the first side, as the other one has its own; else of the one in use
    readonly property var pane: first ? App.panes[0] : App.pane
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
            readonly property bool two: sign.paged && sign.pane.paged
            width: Math.min(sign.most - Theme.target - 8, Math.max(title.implicitWidth, number.visible ? number.implicitWidth : 0) + 44); height: Theme.target
            function go() { if (sign.first) App.side = 0; App.panel = App.panel === "tabs" ? "" : "tabs" }
            Label { id: title; x: 10; y: name.two ? 4 : (parent.height - height) / 2; width: parent.width - 40; elide: Text.ElideRight; horizontalAlignment: Text.AlignLeft; text: (App.tab, App.tabs[sign.first ? App.shownOn(0) : App.tab]) || ""; weight: Theme.marked }
            Label { id: number; visible: name.two; x: 10; y: parent.height - height - 5; text: sign.pane.pageNumber + " / " + sign.pane.pageCount; color: Theme.dim; size: 12 }
            Icon { anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter } name: "down"; size: 18; color: Theme.dim }
            Reach { says: qsTr("%1, open notebooks").arg(title.text); onPressed: name.go() }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: name.go() }
        }
    }
}
