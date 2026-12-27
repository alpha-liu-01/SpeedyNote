import QtQuick
import SpeedyNote 1.0

// Light or dark, and the style. The settings page of beta1 will have it.
Column {
    id: sheet
    property var values: ({})
    spacing: 12
    Label { text: qsTr("Look"); size: Theme.large; weight: Theme.strong }
    Segments {
        objectName: "look"
        width: parent.width
        choices: [["system", qsTr("As the system")], ["light", qsTr("Light")], ["dark", qsTr("Dark")]]
        value: Theme.look; onPicked: v => Theme.look = v
    }
    Label { text: qsTr("Style"); size: Theme.small; color: Theme.dim; weight: Theme.strong }
    Flow {
        width: parent.width; spacing: Theme.gap
        Repeater {
            model: Theme.styles()
            Item {
                id: chip
                required property var modelData
                readonly property bool on: Theme.style === modelData.id
                objectName: "style " + modelData.id
                width: name.implicitWidth + 32; height: Math.max(36, Theme.target - 8)
                Rectangle { anchors.fill: parent; radius: Math.min(Theme.chipRadius, height / 2); color: chip.on ? Theme.chosen : "transparent"; border { width: chip.on ? 0 : 1; color: Theme.outline } }
                Label { id: name; anchors.centerIn: parent; text: chip.modelData.name; color: chip.on ? Theme.tabInk : Theme.text; weight: chip.on ? Theme.marked : Font.Normal }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: Theme.useStyle(chip.modelData.id) }
            }
        }
    }
    Switch { width: parent.width; label: qsTr("The tray gets small while writing"); on: App.trayFolds; onTurned: v => App.trayFolds = v }
}
