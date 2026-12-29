import QtQuick
import SpeedyNote 1.0

// The overview: the pages over the whole window, and headings and search with them
Item {
    id: sheet
    property var values: ({})
    readonly property int wide: 1400
    readonly property bool fills: true
    implicitHeight: 4000                // as much as there is
    Contents { x: -20; width: parent.width + 40; height: parent.height; large: true; onWent: Talk.close() }
}
