import QtQuick
import SpeedyNote 1.0

// A notebook's menu where there is little room: book
Column {
    id: sheet
    property var values: ({})
    readonly property var book: values.book || ({ path: "", name: "", left: -1 })
    spacing: 6
    ShelfMenus { id: menus }
    Label { width: parent.width; elide: Text.ElideMiddle; text: sheet.book.name; size: Theme.large; weight: Theme.strong }
    MarkRow { visible: !(sheet.book.left >= 0); anchors.horizontalCenter: parent.horizontalCenter; size: Math.min(46, sheet.width / 7); paths: sheet.book.path ? [sheet.book.path] : [] }
    Rows { width: parent.width; entries: sheet.book.path ? menus.ofBook(sheet.book) : []; onChosen: key => { const book = sheet.book; Talk.close(); menus.doBook(key, book) } }
}
