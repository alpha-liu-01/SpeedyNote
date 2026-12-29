import QtQuick
import SpeedyNote 1.0

// The notebooks: places and folders at the side, or at the bottom of a phone
Rectangle {
    id: page
    property bool solid: true
    readonly property bool narrow: width < 600
    readonly property int side: narrow ? 0 : 232 + Form.insetLeft
    readonly property string title: Library.text !== "" ? qsTr("Found") : Library.place === "recent" ? qsTr("Recent") : Library.place === "all" ? qsTr("All notebooks") : Library.place === "star" ? qsTr("Starred") : Library.place.slice(7)
    property var book: null             // whose menu is open
    property point at                   // where that is
    color: Theme.page

    function askNew(button) { const p = mapFromItem(button, 0, button.height + 6); at = p; App.panel = "new" }

    // At the side
    Item {
        visible: !page.narrow
        width: page.side; height: parent.height
        Rectangle { anchors.fill: parent; color: Theme.side }
        Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.outline; visible: Theme.outlined }
        Item {
            anchors { fill: parent; leftMargin: Form.insetLeft; topMargin: Form.insetTop; bottomMargin: Form.insetBottom }
            Button { id: make; objectName: "make"; x: 12; y: 12; width: parent.width - 24; icon: "add"; label: qsTr("New"); onClicked: page.askNew(make) }
            ListView {
                id: places
                x: 8; y: 68; width: parent.width - 16; height: parent.height - y - 60
                clip: true; boundsBehavior: Flickable.StopAtBounds
                model: [ { id: "recent", icon: "recent", text: qsTr("Recent") }, { id: "all", icon: "notebook", text: qsTr("All notebooks") }, { id: "star", icon: "star", text: qsTr("Starred") } ]
                    .concat(Library.folders.length > 0 ? [ { id: "", icon: "", text: qsTr("Folders") } ] : [])
                    .concat(Library.folders.map(name => ({ id: "folder:" + name, icon: "folder", text: name })))
                delegate: Item {
                    id: place
                    required property var modelData
                    readonly property bool on: modelData.id !== "" && Library.place === modelData.id && Library.text === ""
                    objectName: "place " + modelData.id
                    width: places.width; height: 44
                    Back {
                        anchors { fill: parent; topMargin: 1; bottomMargin: 1 }
                        visible: place.modelData.id !== ""
                        radius: Math.min(Theme.buttonRadius, height / 2); on: place.on; pressed: tap.pressed; hovered: hover.hovered
                        Rectangle { visible: place.on && Theme.choiceBar; anchors.verticalCenter: parent.verticalCenter; width: 3; height: 16; radius: 1.5; color: Theme.accent }
                    }
                    Icon { x: 14; anchors.verticalCenter: parent.verticalCenter; name: place.modelData.icon; filled: place.on; size: 20; color: place.on ? Theme.chosenInk : Theme.dim }
                    Label {
                        readonly property bool heading: place.modelData.id === ""
                        x: heading ? 14 : 46; width: parent.width - x - 10; elide: Text.ElideRight
                        anchors { verticalCenter: parent.verticalCenter; verticalCenterOffset: heading ? 6 : 0 }
                        text: place.modelData.text; size: heading ? Theme.small : Theme.normal
                        color: heading ? Theme.dim : place.on ? Theme.tabInk : Theme.text; weight: heading ? Theme.strong : place.on ? Theme.marked : Font.Normal
                    }
                    HoverHandler { id: hover }
                    Reach { visible: place.modelData.id !== ""; says: place.modelData.text; on: place.on; onPressed: Library.place = place.modelData.id }
                    TapHandler { id: tap; enabled: place.modelData.id !== ""; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: Library.place = place.modelData.id }
                }
            }
            IconButton { x: 8; anchors { bottom: parent.bottom; bottomMargin: 6 } objectName: "settingsButton"; icon: "sliders"; label: qsTr("Settings"); onClicked: App.openSettings() }
        }
    }

    // The notebooks
    Item {
        x: page.side; y: Form.insetTop
        width: parent.width - x - Form.insetRight; height: parent.height - y - (page.narrow ? 66 + Form.insetBottom : 0)
        Item {
            id: top
            readonly property bool stacked: page.narrow || width < 520        // title and search don't fit beside each other
            width: parent.width; height: stacked ? 112 : 64
            Label { x: page.narrow ? 16 : 22; y: top.stacked ? 60 : 8; height: 48; width: parent.width - x - (top.stacked ? 16 : 300); elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter; text: page.title; size: Theme.large; weight: Theme.strong }
            SearchField { x: top.stacked ? 12 : parent.width - width - 20; y: top.stacked ? 12 : 10; width: top.stacked ? parent.width - 24 : Math.min(260, parent.width * 0.4); hint: qsTr("Search notebooks"); shown: Library.text; onTyped: t => Library.text = t }
        }
        GridView {
            id: books
            readonly property int across: Math.max(2, Math.ceil(width / 176))
            objectName: "books"
            x: 12; y: top.height; width: parent.width - 24; height: parent.height - y
            clip: true; boundsBehavior: Flickable.StopAtBounds
            cacheBuffer: 600; reuseItems: true
            cellWidth: Math.floor(width / across); cellHeight: Math.round(cellWidth * 1.12) + 64
            model: Library
            footer: Item { width: 1; height: (page.narrow ? 88 : 24) + Form.insetBottom }
            delegate: Book { width: books.cellWidth; height: books.cellHeight; onAsked: (book, item) => { page.book = book; const p = page.mapFromItem(item, 0, 0); page.at = Qt.point(p.x + item.width - 200, p.y + item.height); App.panel = "book" } }
        }
        Label { visible: Library.count === 0; anchors.centerIn: parent; text: qsTr("Nothing here yet"); color: Theme.dim }
    }

    // On a phone
    Item {
        visible: page.narrow
        y: parent.height - height; width: parent.width; height: 66 + Form.insetBottom
        Rectangle { anchors.fill: parent; color: Theme.bar }
        Rectangle { width: parent.width; height: 1; color: Theme.outline; visible: Theme.outlined }
        Row {
            Repeater {
                model: [ { id: "recent", icon: "recent", text: qsTr("Recent") }, { id: "all", icon: "notebook", text: qsTr("All") }, { id: "star", icon: "star", text: qsTr("Starred") }, { id: "settings", icon: "sliders", text: qsTr("Settings") } ]
                Item {
                    id: below
                    required property var modelData
                    readonly property bool on: Library.place === modelData.id
                    width: page.width / 4; height: 66
                    Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 7; width: 56; height: 30; radius: Math.min(15, Theme.buttonRadius); color: Theme.chosen; visible: below.on }
                    Icon { anchors.horizontalCenter: parent.horizontalCenter; y: 22 - height / 2; name: below.modelData.icon; filled: below.on; color: below.on ? Theme.chosenInk : Theme.dim }
                    Label { anchors.horizontalCenter: parent.horizontalCenter; y: 41; width: Math.min(implicitWidth, parent.width - 4); elide: Text.ElideRight; text: below.modelData.text; color: below.on ? Theme.text : Theme.dim; size: 12; weight: below.on ? Theme.marked : Font.Normal }
                    Reach { says: below.modelData.text; on: below.on; onPressed: if (below.modelData.id === "settings") App.openSettings(); else Library.place = below.modelData.id }
                    TapHandler { onTapped: if (below.modelData.id === "settings") App.openSettings(); else Library.place = below.modelData.id }
                }
            }
        }
    }
    Button { id: round; visible: page.narrow; icon: "add"; says: qsTr("New"); x: parent.width - width - 16; y: parent.height - 66 - Form.insetBottom - height - 16; onClicked: page.askNew(round) }

    // Beside a menu: closes it
    Item { anchors.fill: parent; visible: App.panel === "book" || App.panel === "new"; property bool solid: true; TapHandler { onTapped: App.panel = "" } }
    Menu {
        objectName: "bookMenu"
        open: App.panel === "book"
        entries: page.book === null ? [] : [ { icon: "open", text: qsTr("Open"), key: "open" }, { icon: "star", text: page.book.star ? qsTr("Remove star") : qsTr("Star"), key: "star" } ]
        x: Math.max(8, Math.min(page.width - width - 8, page.at.x)); y: Math.max(8, Math.min(page.height - height - 8, page.at.y))
        onChosen: (index, key) => { App.panel = ""; if (key === "open") App.openNotebook(page.book.path); else Library.setStar(page.book.path, !page.book.star) }
    }
    Menu {
        objectName: "newMenu"
        open: App.panel === "new"
        entries: [ { icon: "notebook", text: qsTr("Notebook with pages"), key: "pages" }, { icon: "canvas", text: qsTr("Endless canvas"), key: "canvas" }, { icon: "pdf", text: qsTr("Write on a PDF"), key: "pdf" } ]
        x: Math.max(8, Math.min(page.width - width - 8, page.at.x)); y: Math.max(8, Math.min(page.height - height - 8, page.at.y))
        onChosen: (index, key) => { App.panel = ""; if (key === "pdf") App.openPdf(); else App.newNotebook(key === "canvas") }
    }
}
