import QtQuick
import SpeedyNote 1.0

// Where the chosen pages go. Dragging them does the same.
Column {
    id: sheet
    property var values: ({})
    property int after: Pages.count
    spacing: 14
    function done(to) { Talk.close(); Pages.move(to) }
    Label { text: Pages.picked > 0 ? qsTr("Move %n page(s)", "", Pages.picked) : qsTr("Move page %1").arg(App.pageNumber); size: Theme.large; weight: Theme.strong }
    Rows {
        width: parent.width
        entries: [{ icon: "back", text: qsTr("To the beginning"), key: "first" }, { icon: "next", text: qsTr("To the end"), key: "last" }]
        onChosen: key => sheet.done(key === "first" ? 0 : Pages.count)
    }
    PageAfter { id: place; width: parent.width; count: Pages.count; onEntered: sheet.done(place.page) }
    Button { objectName: "ok"; anchors.right: parent.right; label: qsTr("Move"); available: place.page > 0; onClicked: sheet.done(place.page) }
}
