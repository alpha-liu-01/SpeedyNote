import QtQuick
import SpeedyNote 1.0

// Earlier versions, of the page or of the whole notebook, and what they looked like
Item {
    id: sheet
    property var values: ({})
    readonly property int wide: 880
    readonly property bool fills: true
    readonly property bool upright: width < 560         // the picture below the list
    implicitHeight: 900
    Component.onCompleted: History.begin()
    Component.onDestruction: History.end()
    Label { id: title; width: parent.width; elide: Text.ElideRight; text: qsTr("History"); size: Theme.large; weight: Theme.strong }
    Segments {
        id: scope
        objectName: "scope"
        visible: History.paged
        y: title.height + 10; width: Math.min(parent.width, 420); says: qsTr("Versions of")
        choices: [["page", qsTr("This page")], ["all", qsTr("The notebook")]]
        value: History.ofPage ? "page" : "all"
        onPicked: v => History.ofPage = v === "page"
    }
    readonly property real upper: History.paged ? scope.y + scope.height + 12 : title.height + 12
    ListView {
        id: list
        objectName: "versions"
        x: -8; y: sheet.upper
        width: sheet.upright ? parent.width + 16 : 268; height: sheet.upright ? Math.min(contentHeight, sheet.height * 0.3) : buttons.y - y - 8
        clip: true; boundsBehavior: Flickable.StopAtBounds
        model: History.points
        currentIndex: History.at
        delegate: Item {
            id: line
            required property var modelData
            required property int index
            readonly property bool on: index === History.at
            objectName: "version" + index
            width: list.width; height: words.height + 16
            Back { anchors { fill: parent; topMargin: 1; bottomMargin: 1 } radius: Theme.itemRadius; on: line.on; pressed: tap.pressed; hovered: hover.hovered }
            Column {
                id: words
                x: 12; y: 8; width: parent.width - 24
                Label { width: parent.width; elide: Text.ElideRight; text: line.modelData.when; color: line.on ? Theme.chosenInk : Theme.text; weight: line.on ? Theme.marked : Font.Normal; height: line.modelData.why === "" ? 28 : implicitHeight; verticalAlignment: Text.AlignVCenter }
                Label { visible: text !== ""; width: parent.width; wrapMode: Text.Wrap; text: line.modelData.why; color: line.on ? Theme.chosenInk : Theme.dim; size: Theme.small }
            }
            HoverHandler { id: hover }
            Reach { says: line.modelData.when + (line.modelData.why !== "" ? ", " + line.modelData.why : ""); on: line.on; corner: Theme.itemRadius; onPressed: History.at = line.index }
            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: History.at = line.index }
        }
    }
    Item {
        id: view
        x: sheet.upright ? 0 : 276; width: parent.width - x
        y: sheet.upright ? list.y + list.height + 10 : sheet.upper; height: buttons.y - y - 8
        Rectangle { anchors.fill: parent; radius: Theme.itemRadius; color: Theme.around }
        Image {
            id: shot
            anchors { fill: parent; margins: 10; bottomMargin: pager.visible ? 54 : 10 }
            fillMode: Image.PreserveAspectFit; mipmap: true; cache: false
            source: History.picture
            opacity: History.loading ? 0.5 : 1
        }
        Label {
            anchors.centerIn: parent; width: parent.width - 40; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; color: Theme.dim
            visible: History.at < 0 || (!History.loading && History.picture === "")
            text: History.at >= 0 ? qsTr("This version can't be shown.") : History.ofPage ? qsTr("There are no earlier versions of this page yet.") : qsTr("There are no earlier versions yet. They are made while you write.")
        }
        Row {
            id: pager
            visible: History.paged && !History.ofPage && History.pageCount > 0
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 4 }
            IconButton { objectName: "before"; icon: "back"; says: qsTr("Previous page"); available: History.page > 1; onClicked: History.turn(-1) }
            Label { anchors.verticalCenter: parent.verticalCenter; text: qsTr("Page %1 of %2").arg(History.page).arg(History.pageCount) }
            IconButton { objectName: "after"; icon: "next"; says: qsTr("Next page"); available: History.page < History.pageCount; onClicked: History.turn(1) }
        }
    }
    Flow {
        id: buttons
        layoutDirection: Qt.RightToLeft; spacing: Theme.gap
        width: parent.width; y: parent.height - height - 16
        Button { objectName: "restoreNotebook"; visible: !History.ofPage; available: History.mayRestore && History.at >= 0; label: qsTr("Restore the notebook"); onClicked: History.restoreNotebook() }
        Button { objectName: "restorePage"; visible: History.paged; main: History.ofPage; available: History.mayRestore && History.at >= 0 && History.page > 0; label: qsTr("Restore this page"); onClicked: History.restorePage() }
        Button { main: false; label: qsTr("Close"); onClicked: Talk.close() }
    }
}
