import QtQuick
import SpeedyNote 1.0

// What can be made or brought in
Column {
    id: sheet
    property var values: ({})
    ShelfMenus { id: menus }
    Rows { width: parent.width; entries: menus.ofNew; onChosen: key => { Talk.close(); menus.doNew(key) } }
}
