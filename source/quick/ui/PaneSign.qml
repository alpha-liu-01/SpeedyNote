import QtQuick
import SpeedyNote 1.0

// Where there is no row of tabs: which notebook the second side shows, and the way to the others
Surface {
    id: sign
    objectName: "paneSign"
    property real most: 200
    readonly property var pane: App.panes[1]
    width: name.width + 8; height: Theme.target + 2; radius: Theme.trayRadius
    Item {
        id: name
        x: 4; y: 1
        width: Math.min(sign.most - 8, Math.max(title.implicitWidth, number.visible ? number.implicitWidth : 0) + 44); height: Theme.target
        function go() { App.side = 1; App.panel = App.panel === "tabs" ? "" : "tabs" }
        Label { id: title; x: 10; y: number.visible ? 4 : (parent.height - height) / 2; width: parent.width - 40; elide: Text.ElideRight; horizontalAlignment: Text.AlignLeft; text: (App.tab, App.tabs[App.shownOn(1)]) || ""; weight: Theme.marked }
        Label { id: number; visible: Form.layout === "phone" && sign.pane.paged; x: 10; y: parent.height - height - 5; text: sign.pane.pageNumber + " / " + sign.pane.pageCount; color: Theme.dim; size: 12 }
        Icon { anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter } name: "down"; size: 18; color: Theme.dim }
        Reach { says: qsTr("%1, open notebooks").arg(title.text); onPressed: name.go() }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: name.go() }
    }
}
