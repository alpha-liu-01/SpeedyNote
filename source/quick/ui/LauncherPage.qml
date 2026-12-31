import QtQuick
import SpeedyNote 1.0

// The notebooks. Places, folders and marks at the side; on a phone in a bar at the bottom, with pages of their own.
Rectangle {
    id: page
    objectName: "launcherPage"
    property bool solid: true
    readonly property bool narrow: Form.narrow
    // Pages of their own only where the list of folders isn't at the side
    onNarrowChanged: if (!narrow && (Library.place === "folders" || Library.place === "marks")) Library.place = "recent"
    readonly property bool stacked: width < 800     // title and search below each other
    readonly property int side: narrow ? 0 : (width < 800 ? 220 : 256) + Form.insetLeft
    readonly property bool folderPage: narrow && Library.place === "folders" && Library.text === ""
    readonly property bool markPage: narrow && Library.place === "marks" && Library.text === ""
    readonly property bool listPage: folderPage || markPage
    readonly property bool deletedPage: Library.place === "deleted" && Library.text === ""
    property var book: null             // whose menu is open
    property var folder: null
    property point at                   // where that is
    // While something is dragged
    property var carried: []
    property Item lifted: null          // the pen has been held long enough to move this notebook
    property string over: ""            // the folder below it
    color: Theme.page

    ShelfMenus { id: menus }
    function menuAt(name, item, right) { const p = mapFromItem(item, 0, 0); at = Qt.point(right ? p.x + item.width - 220 : p.x, p.y + item.height + 4); App.panel = name }
    function askNew(button) { if (narrow) Talk.open("new"); else menuAt("new", button, false) }
    function askBook(info, item) { if (narrow || Form.low) Talk.open("book", { book: info }); else { book = info; menuAt("book", item, true) } }
    function askFolder(info, item) { if (narrow || Form.low) Talk.open("folder", { folder: info }); else { folder = info; menuAt("folder", item, false) } }
    function carry(on, info) {
        if (on) { carried = Library.picked.indexOf(info.path) >= 0 ? Library.picked : [info.path]; return }
        const paths = carried, to = over
        carried = []; over = ""
        if (to !== "") Shelf.moveTo(paths, to)
    }
    function carryTo(point) {
        ghost.at = point
        const line = tree.visible ? tree.itemAtPoint(point) : null
        const tile = line ? null : books.tileAt(point)
        over = line ? line : tile ? tile : ""
    }

    // Folders as a tree, with something above and below that scrolls along
    component Tree: ListView {
        id: folders
        clip: true; boundsBehavior: Flickable.StopAtBounds
        PenScroll { scroller: folders }
        model: Library.tree
        function itemAtPoint(point) { const p = mapFromItem(null, point.x, point.y); if (!contains(p)) return ""; const line = itemAt(p.x, p.y + contentY); return line && line.modelData && line.there ? line.modelData.id : "" }
        delegate: PlaceLine {
            required property var modelData
            objectName: modelData.id
            width: folders.width
            icon: "folder"; name: modelData.name; depth: modelData.depth; count: modelData.count; more: modelData.more; open: modelData.open; there: modelData.there
            on: Library.place === modelData.id && Library.text === ""; over: page.over === modelData.id
            onPicked: { if (there) Library.place = modelData.id; else Talk.say(qsTr("The folder \"%1\" is not there right now. Its drive may not be connected.").arg(name)) }
            onAsked: page.askFolder(modelData, this)
            onToggled: Library.toggleFolder(modelData.id)
        }
    }
    component Heading: Item {
        id: heading
        property string text
        property string icon
        property string says
        signal clicked()
        height: 44
        Label { x: 14; anchors { verticalCenter: parent.verticalCenter; verticalCenterOffset: 4 } text: heading.text; color: Theme.dim; size: Theme.small; weight: Theme.strong }
        IconButton { visible: heading.icon !== ""; objectName: "head " + heading.icon; anchors { right: parent.right; verticalCenter: parent.verticalCenter; verticalCenterOffset: 2 } size: 44; icon: heading.icon; says: heading.says; tint: Theme.dim; onClicked: heading.clicked() }
    }
    component Place: PlaceLine {
        property string place
        objectName: "place " + place
        width: parent ? parent.width : 0
        on: Library.place === place && Library.text === ""
        onPicked: Library.place = place
    }
    component MarkLines: Column {
        id: lines
        Repeater {
            model: Library.marks
            Place { required property var modelData; width: lines.width; place: modelData.id; dot: Theme.marks[modelData.mark - 1]; name: modelData.name; count: modelData.count; onAsked: Shelf.nameMark(modelData.mark) }
        }
        PlaceLine {
            objectName: "showCategories"
            width: lines.width; visible: Library.hasCategories
            icon: "folder"; name: qsTr("Categories")
            on: Library.place.startsWith("category:") && Library.text === ""
            onPicked: Talk.open("categories")
        }
        Heading { visible: Library.hasRatings; width: lines.width; text: qsTr("Rating") }
        Repeater {
            model: Library.ratings
            Place { required property var modelData; width: lines.width; place: modelData.id; icon: "star"; name: modelData.name; count: modelData.count }
        }
    }

    // At the side
    Item {
        visible: !page.narrow
        width: page.side; height: parent.height
        Rectangle { anchors.fill: parent; color: Theme.side }
        Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.outline; visible: Theme.outlined }
        Item {
            anchors { fill: parent; leftMargin: Form.insetLeft; topMargin: Form.insetTop; bottomMargin: Form.insetBottom }
            Button { id: make; objectName: "make"; x: 12; y: 12; width: parent.width - 24; icon: "add"; label: qsTr("New"); onClicked: page.askNew(make) }
            Tree {
                id: tree
                objectName: "tree"
                x: 8; y: 66; width: parent.width - 16; height: parent.height - y - 56
                header: Column {
                    width: tree.width
                    Place { place: "recent"; icon: "recent"; name: qsTr("Recent") }
                    Place { place: "all"; icon: "notebook"; name: qsTr("All notebooks") }
                    Heading { width: parent.width; text: qsTr("Folders"); icon: "folder-add"; says: qsTr("New folder"); onClicked: Shelf.newFolder("") }
                }
                footer: Column {
                    width: tree.width
                    Heading { visible: Library.hasMarks; width: parent.width; text: qsTr("Marks") }
                    MarkLines { width: parent.width }
                    Item { width: 1; height: 8; visible: Library.others > 0 || !Shelf.hasBin }
                    Place { visible: Library.others > 0; place: "other"; icon: "open"; name: qsTr("Other places"); count: Library.others }
                    Place { visible: !Shelf.hasBin; place: "deleted"; icon: "delete"; name: qsTr("Deleted"); count: Library.deleted }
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
            readonly property bool one: !page.stacked || Form.low           // everything in one line
            readonly property int titleY: one ? 8 : 60
            // With little room only the folder itself is named, and one goes back with a button
            readonly property bool tight: page.narrow || width - buttons.width - 32 - (one ? search.width + 8 : 0) < 300
            width: parent.width; height: one ? 64 : 112
            IconButton { id: up; objectName: "up"; visible: (page.narrow || top.tight && Library.inFolder) && Library.text === "" && ["recent", "all", "folders", "marks"].indexOf(Library.place) < 0; x: 4; y: top.titleY + (48 - height) / 2; icon: "back"; says: qsTr("Back"); onClicked: Library.up(page.narrow) }
            Item {
                x: up.visible ? up.x + up.width : page.narrow ? 16 : 22; y: top.titleY; height: 48; clip: true
                width: parent.width - x - buttons.width - 10 - (top.one ? search.width + 8 : 0)
                Way { visible: Library.inFolder && !top.tight && Library.text === ""; x: -8; y: 2; room: parent.width; most: parent.width < 420 ? 2 : 3 }
                Label { visible: !Library.inFolder || top.tight || Library.text !== ""; width: parent.width; height: 48; elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter; text: Library.title; size: Theme.large; weight: Theme.strong }
            }
            SearchField { id: search; x: top.one ? parent.width - buttons.width - width - 14 : 12; y: top.one ? 10 : 12; width: top.one ? Math.min(260, parent.width * 0.32) : parent.width - 24; hint: qsTr("Search notebooks"); shown: Library.text; onTyped: t => Library.text = t }
            Row {
                id: buttons
                anchors { right: parent.right; rightMargin: 8 } y: top.titleY + (48 - Theme.target) / 2
                IconButton { objectName: "sort"; visible: !page.listPage && !page.deletedPage && Library.place !== "recent" && Library.text === ""; icon: "sort"; label: page.width < 700 && Library.inFolder ? "" : Library.sort === "date" ? qsTr("Newest") : qsTr("Name"); says: Library.sort === "date" ? qsTr("Newest first") : qsTr("By name"); onClicked: Library.sort = Library.sort === "date" ? "name" : "date" }
                IconButton { objectName: "asList"; visible: !page.listPage; icon: Library.asList ? "overview" : "list"; says: Library.asList ? qsTr("Show covers") : qsTr("Show a list"); onClicked: Library.asList = !Library.asList }
                IconButton { id: ofFolder; objectName: "folderMore"; visible: Library.inFolder && Library.text === ""; icon: "more"; says: qsTr("More"); onClicked: page.askFolder({ id: Library.place, name: Library.title, there: true, root: Shelf.roots.some(r => "folder:" + r.path === Library.place) }, ofFolder) }
                IconButton { objectName: "nameMark"; visible: Library.place.startsWith("mark:") && Library.text === ""; icon: "rename"; says: qsTr("Name of this mark"); onClicked: Shelf.nameMark(Number(Library.place.slice(5))) }
            }
        }
        GridView {
            id: books
            readonly property bool rows: Library.asList
            readonly property int across: rows ? Math.max(1, Math.floor(width / 420)) : Math.max(2, Math.round(width / 176))
            objectName: "books"
            visible: !page.listPage
            x: 12; y: top.height; width: parent.width - 24; height: parent.height - y
            clip: true; boundsBehavior: Flickable.StopAtBounds
            interactive: page.carried.length === 0
            cacheBuffer: 600; reuseItems: true
            cellWidth: Math.floor(width / across); cellHeight: rows ? 66 : Math.round(cellWidth * 1.12) + 64
            model: Library
            function tileAt(point) { const grid = headerItem ? headerItem.grid : null; if (!grid) return ""; const p = grid.mapFromItem(null, point.x, point.y); const tile = grid.childAt(p.x, p.y); return tile && tile.folder && tile.folder.there && tile.folder.id.startsWith("folder:") ? tile.folder.id : "" }
            // What is above gets its height only later: at the top until somebody scrolls
            property bool atTop: true
            onMovementStarted: atTop = false
            PenScroll { scroller: books; blocked: page.lifted !== null; onStarted: books.atTop = false }
            function toTop() { atTop = true; Qt.callLater(positionViewAtBeginning) }
            Connections { target: Library; function onWentElsewhere() { books.toTop() } }
            Connections { target: books.headerItem; function onHeightChanged() { if (books.atTop) Qt.callLater(books.positionViewAtBeginning) } }
            header: Column {
                id: above
                property alias grid: tiles
                width: books.width
                Item {
                    visible: page.deletedPage; width: parent.width; height: visible ? Math.max(52, kept.height + 12) : 0
                    Label { id: kept; x: 8; width: parent.width - 16 - (empty.visible ? empty.width + 12 : 0); anchors.verticalCenter: parent.verticalCenter; wrapMode: Text.Wrap; text: qsTr("Kept here for 30 days, then they go for good."); color: Theme.dim; size: Theme.small }
                    Button { id: empty; objectName: "empty"; visible: Library.deleted > 0; main: false; anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter } label: qsTr("Empty"); onClicked: Shelf.removeForGood([]) }
                }
                Item {
                    visible: Library.place === "other" && Library.text === "" && Library.others > 0; width: parent.width; height: visible ? Math.max(52, elsewhere.height + 12) : 0
                    Label { id: elsewhere; x: 8; width: parent.width - 28 - bring.width; anchors.verticalCenter: parent.verticalCenter; wrapMode: Text.Wrap; text: qsTr("These are not in your notes folder. They work as always."); color: Theme.dim; size: Theme.small }
                    Button { id: bring; objectName: "bring"; main: false; anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter } label: qsTr("Move them"); onClicked: Talk.open("oldPlaces") }
                }
                Grid {
                    id: tiles
                    visible: Library.insideCount > 0; x: 8; spacing: 10; bottomPadding: 12
                    columns: Math.max(1, Math.floor(books.width / 220))
                    Repeater {
                        model: Library.inside
                        FolderTile {
                            required property var modelData
                            objectName: "tile " + modelData.name
                            folder: modelData; over: page.over === modelData.id
                            width: (books.width - 16 - (tiles.columns - 1) * 10) / tiles.columns
                            onOpened: Library.place = modelData.id
                            onAsked: if (modelData.id.startsWith("folder:")) page.askFolder(modelData, this)
                        }
                    }
                }
            }
            footer: Item { width: 1; height: (page.narrow ? 88 : 24) + (Library.picking ? 60 : 0) + (page.narrow ? 0 : Form.insetBottom) }
            delegate: Book {
                width: books.cellWidth; height: books.cellHeight; row: books.rows
                onLiftedChanged: { if (lifted) page.lifted = this; else if (page.lifted === this) page.lifted = null }
                onAsked: (book, item) => page.askBook(book, item)
                onDragged: on => page.carry(on, info())
                onMovedTo: point => page.carryTo(point)
            }
        }
        // On a phone, where the side has no room
        Tree {
            id: phoneTree
            objectName: "phoneTree"
            visible: page.folderPage
            x: 8; y: top.height; width: parent.width - 16; height: parent.height - y
            model: page.folderPage ? Library.tree : null
            header: Column { width: phoneTree.width; Place { place: "all"; icon: "notebook"; name: qsTr("All notebooks") } }
            footer: Column {
                width: phoneTree.width
                Place { visible: Library.others > 0; place: "other"; icon: "open"; name: qsTr("Other places"); count: Library.others }
                Place { visible: !Shelf.hasBin; place: "deleted"; icon: "delete"; name: qsTr("Deleted"); count: Library.deleted }
                PlaceLine { objectName: "newFolderLine"; width: parent.width; icon: "folder-add"; name: qsTr("New folder"); onPicked: Shelf.newFolder("") }
                Item { width: 1; height: 90 }
            }
        }
        Flickable {
            id: markList
            objectName: "markPage"
            PenScroll { scroller: markList }
            visible: page.markPage
            x: 8; y: top.height; width: parent.width - 16; height: parent.height - y
            contentHeight: marksThere.height + 90; clip: true; boundsBehavior: Flickable.StopAtBounds
            Column {
                id: marksThere
                width: parent.width; spacing: 8
                MarkLines { width: parent.width }
                Label { x: 14; width: parent.width - 28; wrapMode: Text.Wrap; color: Theme.dim; size: Theme.small; text: Library.hasMarks ? qsTr("Hold a mark to give it a name.") : qsTr("Notebooks can have coloured marks. They are in the menu of each notebook.") }
            }
        }
        Label { visible: !page.listPage && Library.count === 0 && Library.insideCount === 0; anchors.centerIn: parent; text: page.deletedPage ? qsTr("Nothing was deleted") : Library.text !== "" ? qsTr("Nothing found") : qsTr("Nothing here yet"); color: Theme.dim }
    }

    // On a phone
    Item {
        visible: page.narrow
        y: parent.height - height; width: parent.width; height: 66 + Form.insetBottom
        Rectangle { anchors.fill: parent; color: Theme.bar }
        Rectangle { width: parent.width; height: 1; color: Theme.outline; visible: Theme.outlined }
        Row {
            Repeater {
                model: [ { id: "recent", icon: "recent", text: qsTr("Recent") }, { id: "folders", icon: "folder", text: qsTr("Folders") }, { id: "marks", icon: "star", text: qsTr("Marks") }, { id: "settings", icon: "sliders", text: qsTr("Settings") } ]
                Item {
                    id: below
                    required property var modelData
                    readonly property string group: Library.place === "recent" ? "recent"
                        : ["mark", "label:", "category:", "rating:"].some(prefix => Library.place.startsWith(prefix)) ? "marks" : "folders"
                    readonly property bool on: group === modelData.id
                    objectName: "bar " + modelData.id
                    width: page.width / 4; height: 66
                    function go() { if (modelData.id === "settings") App.openSettings(); else Library.place = modelData.id }
                    Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 7; width: 56; height: 30; radius: Math.min(15, Theme.buttonRadius); color: Theme.chosen; visible: below.on }
                    Icon { anchors.horizontalCenter: parent.horizontalCenter; y: 22 - height / 2; name: below.modelData.icon; filled: below.on; color: below.on ? Theme.chosenInk : Theme.dim }
                    Label { anchors.horizontalCenter: parent.horizontalCenter; y: 41; width: Math.min(implicitWidth, parent.width - 4); elide: Text.ElideRight; text: below.modelData.text; color: below.on ? Theme.text : Theme.dim; size: 12; weight: below.on ? Theme.marked : Font.Normal }
                    Reach { says: below.modelData.text; on: below.on; onPressed: below.go() }
                    TapHandler { onTapped: below.go() }
                }
            }
        }
    }
    // Something to write on at once; everything else is behind the small one
    readonly property bool makes: narrow && !Library.picking && !deletedPage
    Button { id: round; objectName: "round"; visible: page.makes; icon: "add"; says: qsTr("New canvas"); x: parent.width - width - 16; y: parent.height - 66 - Form.insetBottom - height - 16; onClicked: App.newNotebook(true) }
    Surface {
        visible: page.makes
        width: 44; height: 44; radius: Math.min(22, Theme.buttonRadius)
        x: round.x + (round.width - width) / 2; y: round.y - height - 12
        IconButton { objectName: "otherNew"; size: 44; icon: "more"; says: qsTr("Something else that is new"); onClicked: page.askNew(null) }
    }

    // Several at once
    readonly property int selectionHeight: several.shown ? several.height + (narrow ? 78 : 20) : 0
    Surface {
        id: several
        objectName: "several"
        readonly property bool shown: Library.picking
        deep: true; solid: shown
        readonly property int leftEdge: Math.max(page.side, Form.insetLeft)
        readonly property int room: page.width - leftEdge - Form.insetRight
        width: bar.width + 12; height: bar.height + 8; radius: Theme.trayRadius
        x: leftEdge + (room - width) / 2
        y: shown ? parent.height - page.selectionHeight - Form.insetBottom : parent.height + 60
        visible: y < parent.height
        Behavior on y { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
        Flow {
            id: bar
            x: 6; y: 4
            width: Math.min(several.room - 28, countRow.width + actionsRow.width)
            readonly property bool brief: page.width < 700
            Row {
                id: countRow
                IconButton { objectName: "stopPicking"; icon: "close"; says: qsTr("Stop choosing"); onClicked: Library.stopPicking() }
                Label { width: Math.max(bar.brief ? 26 : 0, implicitWidth); horizontalAlignment: Text.AlignHCenter; anchors.verticalCenter: parent.verticalCenter; text: bar.brief ? Library.picked.length : qsTr("%n chosen", "", Library.picked.length); weight: Theme.marked }
                IconButton { objectName: "pickAll"; visible: page.width > 380; icon: "select"; says: qsTr("Choose all"); onClicked: Library.pickAll() }
                Line { anchors.verticalCenter: parent.verticalCenter }
            }
            Row {
                id: actionsRow
                IconButton { visible: !page.deletedPage; objectName: "marksOfPicked"; icon: "star"; says: qsTr("Category, rating and colour marks"); onClicked: Talk.open("marks", { paths: Library.picked }) }
                IconButton { visible: !page.deletedPage; objectName: "movePicked"; icon: "move"; says: qsTr("Move to folder"); onClicked: Talk.open("moveTo", { paths: Library.picked }) }
                IconButton { visible: !page.deletedPage; objectName: "givePicked"; icon: "share"; says: qsTr("Export"); onClicked: Talk.open("give", { paths: Library.picked }) }
                IconButton { visible: page.deletedPage; icon: "undo"; says: qsTr("Put back"); onClicked: Shelf.putBack(Library.picked) }
                IconButton { objectName: "deletePicked"; icon: "delete"; says: qsTr("Delete"); tint: Theme.danger; onClicked: if (page.deletedPage) Shelf.removeForGood(Library.picked); else Shelf.remove(Library.picked) }
            }
        }
    }

    // What is dragged
    Surface {
        id: ghost
        property point at
        readonly property point here: page.mapFromItem(null, at.x, at.y)
        visible: page.carried.length > 0
        solid: false; deep: true; z: 2
        x: here.x + 12; y: here.y + 12; width: Math.min(260, what.implicitWidth + 52); height: 44; radius: Theme.itemRadius
        Icon { x: 12; anchors.verticalCenter: parent.verticalCenter; name: page.over !== "" ? "folder" : "notebook"; size: 20; color: Theme.dim }
        Label { id: what; x: 40; width: parent.width - 52; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter; text: qsTr("%n notebook(s)", "", page.carried.length) }
    }

    // Beside a menu: closes it
    Item { anchors.fill: parent; visible: ["book", "new", "folder"].indexOf(App.panel) >= 0; property bool solid: true; TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: App.panel = "" } WheelHandler {} }
    component Popup: Menu { x: Math.max(8, Math.min(page.width - width - 8, page.at.x)); y: Math.max(8, Math.min(page.height - height - 8, page.at.y)) }
    Popup {
        objectName: "bookMenu"
        open: App.panel === "book"
        marked: page.book !== null && page.book.left < 0 ? [page.book.path] : []
        entries: menus.ofBook(page.book)
        onChosen: (index, key) => { App.panel = ""; menus.doBook(key, page.book) }
    }
    Popup {
        objectName: "folderMenu"
        open: App.panel === "folder"
        entries: menus.ofFolder(page.folder)
        onChosen: (index, key) => { App.panel = ""; menus.doFolder(key, page.folder) }
    }
    Popup {
        objectName: "newMenu"
        open: App.panel === "new"
        entries: menus.ofNew
        onChosen: (index, key) => { App.panel = ""; menus.doNew(key) }
    }
}
