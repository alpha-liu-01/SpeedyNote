import QtQuick
import SpeedyNote 1.0

// A folder's menu where there is little room: folder, as in Library.tree
Column {
    id: sheet
    property var values: ({})
    spacing: 6
    ShelfMenus { id: menus }
    Label { width: parent.width; elide: Text.ElideMiddle; text: sheet.values.folder ? sheet.values.folder.name : ""; size: Theme.large; weight: Theme.strong }
    Rows { width: parent.width; entries: menus.ofFolder(sheet.values.folder); onChosen: key => { const folder = sheet.values.folder; Talk.close(); menus.doFolder(key, folder) } }
}
