import QtQuick
import SpeedyNote 1.0

// Which notebook gets copies of the chosen pages, and where in it
Item {
    id: sheet
    property var values: ({})
    readonly property bool fills: true
    readonly property var all: Pages.targets
    property string hint: ""
    property string target: ""          // its id
    readonly property var chosen: all.find(t => t.id === target)
    readonly property var shown: all.filter(t => hint === "" || t.name.toLowerCase().indexOf(hint.toLowerCase()) >= 0)
    implicitHeight: 72 + (all.length > 8 ? 52 : 0) + Math.max(100, 48 * all.length) + (target !== "" ? 160 : 0) + 20
    function done(after) { const to = target; Talk.close(); Pages.copyTo(to, after) }
    Label { id: title; text: Pages.picked > 0 ? qsTr("Copy %n page(s) to…", "", Pages.picked) : qsTr("Copy page %1 to…").arg(App.pageNumber); size: Theme.large; weight: Theme.strong }
    SearchField { id: field; visible: sheet.all.length > 8; y: 38; width: parent.width; hint: qsTr("Search"); shown: sheet.hint; onTyped: text => sheet.hint = text }
    ListView {
        id: list
        y: field.visible ? 90 : 38; width: parent.width; height: parent.height - y - (where.visible ? where.height : 0)
        clip: true; boundsBehavior: Flickable.StopAtBounds
        model: sheet.shown
        delegate: Item {
            id: line
            required property var modelData
            required property int index
            readonly property bool on: modelData.id === sheet.target
            objectName: "target" + index
            width: list.width; height: 48
            function go() { sheet.target = modelData.id }
            Back { anchors { fill: parent; topMargin: 1; bottomMargin: 1 } radius: Theme.itemRadius; on: line.on; pressed: tap.pressed; hovered: hover.hovered }
            Icon { x: 10; anchors.verticalCenter: parent.verticalCenter; name: line.modelData.open ? "notebook" : "recent"; color: line.on ? Theme.chosenInk : Theme.dim }
            Label { x: 44; width: parent.width - x - 90; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter; text: line.modelData.name; textFormat: Text.PlainText; color: line.on ? Theme.chosenInk : Theme.text }
            Label { visible: line.modelData.pages > 0; anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter } text: qsTr("%n page(s)", "", line.modelData.pages); size: Theme.small; color: line.on ? Theme.chosenInk : Theme.dim }
            HoverHandler { id: hover }
            Reach { role: Accessible.RadioButton; says: line.modelData.name; on: line.on; corner: Theme.itemRadius; onPressed: line.go(); onActiveFocusChanged: if (activeFocus && Form.keys) list.positionViewAtIndex(line.index, ListView.Contain) }
            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: line.go() }
        }
        Label { visible: list.count === 0; width: parent.width; topPadding: 20; wrapMode: Text.Wrap; color: Theme.dim; text: qsTr("No other notebook with pages was used lately. Open the one you want first.") }
    }
    Column {
        id: where
        visible: sheet.target !== ""
        anchors.bottom: parent.bottom; width: parent.width; topPadding: 12; bottomPadding: 12; spacing: 12
        PageAfter { id: place; visible: sheet.chosen !== undefined && sheet.chosen.pages > 0; width: parent.width; count: sheet.chosen ? sheet.chosen.pages : 0; onEntered: sheet.done(page) }
        Row {
            anchors.right: parent.right; spacing: Theme.gap
            Button { objectName: "first"; main: false; label: qsTr("At the beginning"); onClicked: sheet.done(0) }
            Button { objectName: "ok"; label: place.page > 0 ? qsTr("After page %1").arg(place.page) : qsTr("At the end"); onClicked: sheet.done(place.page > 0 ? place.page : -1) }
        }
    }
}
