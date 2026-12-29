import QtQuick
import SpeedyNote 1.0

// The pages, where no sidebar can stay
Item {
    id: sheet
    property var values: ({})
    readonly property int wide: 640
    readonly property bool fills: true
    implicitHeight: 2000                // as much as there is
    Label { id: head; width: parent.width; height: 40; elide: Text.ElideRight; text: App.tabs[App.tab] || ""; size: Theme.large; weight: Theme.strong }
    Contents { x: -8; y: head.height; width: parent.width + 16; height: parent.height - y; onWent: Talk.close() }
}
