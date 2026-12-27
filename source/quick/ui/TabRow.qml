import QtQuick
import SpeedyNote 1.0

// The open notebooks, and what isn't needed while writing
Item {
    id: row
    property bool solid: true
    clip: true
    Rectangle { anchors.fill: parent; color: Theme.bar }
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.outline; visible: Theme.outlined }
    Item {
        id: inside
        anchors { fill: parent; topMargin: App.insetTop; leftMargin: 4 + App.insetLeft; rightMargin: 4 + App.insetRight }
        IconButton { id: home; objectName: "home"; icon: "home"; says: qsTr("Notebooks"); anchors.verticalCenter: parent.verticalCenter; onClicked: App.showLauncher() }
        ListView {
            id: tabs
            readonly property real wide: Math.max(110, Math.min(190, width / Math.max(1, count)))
            anchors { left: home.right; leftMargin: 6; right: make.left; rightMargin: 4; top: parent.top; bottom: parent.bottom }
            orientation: ListView.Horizontal
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            interactive: contentWidth > width
            model: App.tabs
            currentIndex: App.tab
            highlightMoveDuration: Theme.calm
            delegate: Item {
                id: tab
                required property string modelData
                required property int index
                readonly property bool on: index === App.tab
                objectName: "tab" + index
                width: tabs.wide; height: tabs.height
                Accessible.role: Accessible.PageTab
                Accessible.name: modelData
                // Joined with what is below, or a pill in the row
                Rectangle { visible: tab.on && Theme.joinedTabs; anchors { fill: parent; topMargin: 8; bottomMargin: -8 } radius: Theme.tabRadius; color: Theme.side; border.color: Theme.outline }
                Rectangle { visible: tab.on && !Theme.joinedTabs; anchors { fill: parent; topMargin: 7; bottomMargin: 7; leftMargin: 2; rightMargin: 2 } radius: Theme.tabRadius; color: Theme.chosen }
                Rectangle { visible: !tab.on && tab.index + 1 !== App.tab; anchors { right: parent.right; verticalCenter: parent.verticalCenter } width: 1; height: 18; color: Theme.outline }
                Label {
                    anchors { left: parent.left; leftMargin: 14; right: parent.right; rightMargin: tab.on ? 40 : 14; verticalCenter: parent.verticalCenter }
                    text: tab.modelData; elide: Text.ElideRight
                    color: tab.on ? Theme.tabInk : Theme.dim
                    weight: tab.on && !Theme.joinedTabs ? Theme.marked : Font.Normal
                }
                TapHandler { onTapped: App.tab = tab.index }
                TapHandler { acceptedButtons: Qt.MiddleButton; onTapped: App.closeTab(tab.index) }
                IconButton { objectName: "close"; icon: "close"; says: qsTr("Close"); visible: tab.on; size: 40; scale: 0.8; tint: Theme.dim; anchors { right: parent.right; verticalCenter: parent.verticalCenter } onClicked: App.closeTab(tab.index) }
            }
        }
        IconButton { id: make; objectName: "new"; icon: "add"; says: qsTr("New notebook"); anchors { right: more.left; verticalCenter: parent.verticalCenter } onClicked: App.newNotebook(false) }
        IconButton { id: more; objectName: "moreButton"; icon: "more"; says: qsTr("More"); on: App.panel === "more"; anchors { right: parent.right; verticalCenter: parent.verticalCenter } onClicked: App.panel = App.panel === "more" ? "" : "more" }
    }
}
