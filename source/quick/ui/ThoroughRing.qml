import QtQuick
import SpeedyNote 1.0

// What takes long with the large model, its download or the reading, while one goes on writing
Surface {
    id: me
    readonly property bool loads: Thorough.state === "coming" || (Thorough.state === "paused" && Thorough.trouble !== "")
    readonly property real part: Thorough.reading ? Thorough.progress : Thorough.part
    readonly property string words: Math.round(Math.max(0, part) * 100) + "\u00a0%"
    objectName: "thoroughRing"
    visible: (Thorough.reading || loads) && Talk.sheet.name !== "thorough"
    width: row.width + 30; height: 50; radius: Math.min(Theme.trayRadius, 25)
    Rectangle { anchors.fill: parent; radius: parent.radius; color: Theme.text; opacity: tap.pressed ? 0.1 : hover.hovered ? 0.05 : 0 }
    Row {
        id: row
        x: 14; height: parent.height; spacing: 10
        Ring { anchors.verticalCenter: parent.verticalCenter; value: me.part }
        Label { anchors.verticalCenter: parent.verticalCenter; text: me.words }
    }
    HoverHandler { id: hover }
    TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: Talk.open("thorough") }
    Reach { says: (Thorough.reading ? Thorough.doing : qsTr("Downloading")) + ", " + me.words; corner: me.radius; onPressed: Talk.open("thorough") }
}
