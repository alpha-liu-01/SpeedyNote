import QtQuick
import SpeedyNote 1.0

// Which page, and the way to the others
Surface {
    id: sign
    objectName: "pageSign"
    signal clicked()
    visible: App.paged
    width: Math.max(44, number.width + 28); height: Math.max(38, Theme.target - 6); radius: Theme.trayRadius
    Label { id: number; anchors.centerIn: parent; text: App.pageNumber + " / " + App.pageCount; size: Theme.small; weight: Theme.marked }
    Reach { says: qsTr("Page %1 of %2").arg(App.pageNumber).arg(App.pageCount); corner: sign.corner; onPressed: sign.clicked() }
    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; margin: 3; onTapped: sign.clicked() }
}
