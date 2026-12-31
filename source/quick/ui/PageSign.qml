import QtQuick
import SpeedyNote 1.0

// On a canvas how large it is shown. Tapped: everything on it, and the next time back again.
// Which page. Tapped: all of them. Dragged sideways: it runs through them, faster the further away, up to the first and the last.
Surface {
    id: sign
    objectName: "pageSign"
    property var pane: App.pane
    property int wanted: 0              // while it is dragged
    function all() { App.side = sign.pane.side; App.run(sign.pane.paged ? "view.overview" : "zoom.fit") }
    visible: (sign.pane.paged || sign.pane.shows) && sign.pane.area.width > 0
    width: Math.max(44, number.width + 28); height: Math.max(38, Theme.target - 6); radius: Theme.trayRadius
    scale: run.active ? 1.25 : 1
    transformOrigin: Form.side === "left" ? Item.BottomLeft : Item.BottomRight
    Behavior on scale { NumberAnimation { duration: Theme.quick } }
    Label { id: number; anchors.centerIn: parent; text: !sign.pane.paged ? qsTr("%1 %").arg(sign.pane.zoom) : (sign.wanted > 0 ? sign.wanted : sign.pane.pageNumber) + " / " + sign.pane.pageCount; size: Theme.small; weight: Theme.marked }
    Reach { says: !sign.pane.paged ? qsTr("Show everything") : qsTr("Page %1 of %2").arg(sign.pane.pageNumber).arg(sign.pane.pageCount); corner: sign.corner; onPressed: sign.all() }
    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; margin: 3; onTapped: sign.all() }
    DragHandler {
        id: run
        enabled: sign.pane.paged
        property int from: 1
        property real room: 1
        target: null; margin: 3; yAxis.enabled: false; dragThreshold: 6
        onActiveChanged: {
            if (active) { App.side = sign.pane.side; from = sign.pane.pageNumber }
            else { App.goToPage(sign.wanted > 0 ? sign.wanted : sign.pane.pageNumber); sign.wanted = 0 }
        }
        onActiveTranslationChanged: {
            if (!active) return
            // A page for each 14 pixels at first. The last one is at the edge of the window.
            const by = activeTranslation.x, start = centroid.scenePressPosition.x
            const way = Math.max(60, (by > 0 ? sign.Window.width - start : start) - 24)
            const left = by > 0 ? sign.pane.pageCount - from : from - 1
            const part = Math.min(1, Math.abs(by) / way), slow = Math.min(left, way / 14)
            const pages = Math.round(slow * part + (left - slow) * part * part * part)
            sign.wanted = from + (by > 0 ? pages : -pages)
        }
    }
    Timer { running: run.active; repeat: true; interval: 50; onTriggered: if (sign.wanted > 0 && sign.wanted !== sign.pane.pageNumber) App.goToPage(sign.wanted) }
}
