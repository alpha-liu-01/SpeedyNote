import QtQuick
import SpeedyNote 1.0

// What is in the notebook: pages, headings, and what the search has found. In the sidebar, and in a sheet as the overview.
Item {
    id: contents
    property bool large: false          // the overview: as many next to each other as there is room for
    readonly property bool finding: Find.open && Find.text.trim().length > 1
    readonly property bool headings: Headings.chosen && !finding && !Pages.picking
    signal went()

    // ===== Above =====
    SearchField {
        id: field
        x: 12; y: 8; width: parent.width - (contents.large ? 64 : 24)
        hint: qsTr("Handwriting, notes and PDF")
        shown: Find.open ? Find.text : ""
        onTyped: text => { Find.open = text !== ""; Find.text = text }
        onEntered: back => { if (back) Find.previous(); else Find.next(); if (Find.count > 0) contents.went() }
        Connections { target: App; function onFindRequested() { if (contents.visible) field.edit() } }
    }
    IconButton { objectName: "closeOverview"; visible: contents.large; anchors { right: parent.right; rightMargin: 8 } y: 8 + (field.height - height) / 2; icon: "close"; says: qsTr("Close"); onClicked: Talk.close() }
    FindLine { id: line; visible: contents.finding; x: 12; y: 54; width: parent.width - 24; onWent: contents.went() }
    Item {
        id: head
        visible: !contents.finding
        x: 12; y: 60; width: parent.width - 24; height: 48
        Segments {
            visible: !Pages.picking
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(parent.width - choose.width - 4, 320); says: qsTr("Contents")
            choices: [["pages", qsTr("Pages")], ["headings", qsTr("Headings")]]
            value: Headings.chosen ? "headings" : "pages"
            onPicked: v => Headings.chosen = v === "headings"
        }
        IconButton { id: choose; objectName: "choose"; visible: !Pages.picking && !contents.headings; anchors { right: parent.right; rightMargin: -8; verticalCenter: parent.verticalCenter } icon: "select"; says: qsTr("Choose pages"); onClicked: Pages.startPicking() }
        Loader {                        // made when it is needed, as the bar below: the overview opens sooner
            active: Pages.picking
            x: -8; width: parent.width + 16; height: parent.height
            sourceComponent: Item {
                Row {
                    anchors.verticalCenter: parent.verticalCenter
                    IconButton { objectName: "stopPicking"; icon: "close"; says: qsTr("Choose none"); onClicked: Pages.stopPicking() }
                    Label { anchors.verticalCenter: parent.verticalCenter; text: qsTr("%n page(s)", "", Pages.picked); weight: Theme.marked }
                }
                Row {
                    anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                    IconButton { objectName: "pickAll"; label: qsTr("All"); onClicked: Pages.pickAll() }
                    IconButton { objectName: "pickRange"; label: "3-7"; says: qsTr("Type which pages"); onClicked: Pages.pickRange() }
                }
            }
        }
    }

    // ===== Pages =====
    GridView {
        id: grid
        objectName: "pages"
        readonly property int across: contents.large ? Math.max(3, Math.floor((width - 12) / (width < 500 ? 108 : 176))) : 2
        property var carried: 0         // the page that is dragged, or 0
        property int drop: -1           // behind this many pages
        property var away: null         // or in the other notebook
        visible: !contents.headings && !contents.finding
        x: 6; width: parent.width - 12; y: 112; height: parent.height - y - (bar.visible ? bar.height : 0)
        clip: true; boundsBehavior: Flickable.StopAtBounds
        interactive: carried === 0
        cellWidth: Math.floor(width / across); cellHeight: Math.round((cellWidth - 16) * Pages.tallest) + 34
        cacheBuffer: 0; reuseItems: true
        // Pictures come before they are seen, but not while the overview opens
        property bool fresh: true
        Timer { running: true; interval: 500; onTriggered: { grid.fresh = false; grid.cacheBuffer = Qt.binding(() => grid.cellHeight) } }
        model: Pages
        function look() { if (carried === 0 && !moving) positionViewAtIndex(App.pageNumber - 1, GridView.Contain) }
        Component.onCompleted: positionViewAtIndex(App.pageNumber - 1, GridView.Center)
        readonly property int here: App.pageNumber
        onHereChanged: look()
        Component.onDestruction: carried = 0
        onVisibleChanged: if (visible) look()
        delegate: PageTile {
            width: grid.cellWidth; height: grid.cellHeight
            tall: Pages.tallest
            later: grid.fresh
            lastInRow: index % grid.across === grid.across - 1
            opacity: grid.carried > 0 && (picked || number === grid.carried) ? 0.4 : 1
            onWent: contents.went()
            onAsked: (after, at) => add.ask(after, at)
            onDragged: on => {
                if (on) { grid.carried = number; return }
                const from = grid.carried, to = grid.drop, there = grid.away
                grid.carried = 0; grid.drop = -1; grid.away = null; App.showDrop(null)
                if (from > 0 && there) Pages.dragTo(from, there.target, there.after)
                else if (from > 0 && to >= 0) Pages.drag(from, to)
            }
            onMovedTo: at => grid.over(at)
        }
        footer: Item {
            width: grid.width; height: Pages.canChange && !Pages.picking ? 64 : 12
            Row {
                visible: Pages.canChange && !Pages.picking
                anchors.centerIn: parent
                IconButton { objectName: "addPage"; icon: "add"; label: qsTr("Page"); says: qsTr("Add a page at the end"); onClicked: { Pages.add(Pages.count); contents.went() } }
                IconButton { objectName: "addPdf"; icon: "pdf"; label: qsTr("From a PDF"); onClicked: Pages.addFromPdf(Pages.count) }
            }
        }
        // While a page is dragged: where it would go, and the grid moves on at its edges
        property point finger
        function over(at) {
            finger = mapFromItem(null, at)
            const x = Math.max(1, Math.min(width - 2, finger.x)), y = Math.max(0, Math.min(height - 1, finger.y)) + contentY
            const row = Math.max(0, Math.floor((y - originY) / cellHeight)), column = Math.min(across - 1, Math.floor(x / cellWidth))
            drop = Math.max(0, Math.min(Pages.count, row * across + column + (x - column * cellWidth > cellWidth / 2 ? 1 : 0)))
            const inside = finger.x > -40 && finger.x < width + 40
            if (!inside) drop = -1
            // Over the other notebook, if there are two beside each other
            away = contents.large || inside ? null : App.dropFor(at)
            App.showDrop(away)
            mark.row = Math.floor(Math.max(0, drop - (column === across - 1 && drop % across === 0 && drop > 0 ? 1 : 0)) / across)
            mark.column = drop - mark.row * across
        }
        Timer {
            running: grid.carried > 0; repeat: true; interval: 16
            onTriggered: {
                const edge = 50, by = grid.finger.y < edge ? grid.finger.y - edge : grid.finger.y > grid.height - edge ? grid.finger.y - grid.height + edge : 0
                if (by === 0) return
                const most = Math.max(grid.originY, grid.originY + grid.contentHeight - grid.height)
                grid.contentY = Math.max(grid.originY, Math.min(most, grid.contentY + Math.max(-24, Math.min(24, by / 3))))
                grid.over(grid.mapToItem(null, grid.finger))
            }
        }
        Rectangle {
            id: mark
            property int row: 0
            property int column: 0
            parent: grid.contentItem
            visible: grid.carried > 0 && grid.drop >= 0
            z: 2; width: 4; radius: 2; color: Theme.accent
            x: Math.max(0, Math.min(grid.width - 4, column * grid.cellWidth - 2)); y: grid.originY + row * grid.cellHeight + 6; height: grid.cellHeight - 34
        }
    }

    // ===== Headings and bookmarks =====
    Loader {
        active: contents.headings
        x: 4; width: parent.width - 8; y: 112; height: parent.height - y
        sourceComponent: HeadingList { onWent: contents.went() }
    }

    // ===== What was found =====
    Loader {
        active: contents.finding
        x: 4; width: parent.width - 8; y: line.y + line.height + 4; height: parent.height - y
        sourceComponent: FoundList { onWent: contents.went() }
    }

    // ===== What is done with the chosen ones =====
    Loader {
        id: bar
        objectName: "pickBar"
        active: Pages.picking
        visible: active && !contents.finding
        y: parent.height - height; width: parent.width; height: Theme.target + 12
        sourceComponent: Item {
          Rectangle { width: parent.width; height: 1; color: Theme.outline }
          Row {
            anchors.centerIn: parent
            readonly property bool any: Pages.picked > 0
            readonly property bool change: any && Pages.canChange
            IconButton { objectName: "move"; icon: "move"; says: qsTr("Move"); available: parent.change; onClicked: Talk.open("movePages") }
            IconButton { objectName: "duplicate"; icon: "add"; says: qsTr("Duplicate"); available: parent.change; onClicked: Pages.duplicate() }
            IconButton { objectName: "copyTo"; icon: "copy"; says: qsTr("Copy to another notebook"); available: parent.any; onClicked: Talk.open("copyPages") }
            IconButton { objectName: "bookmark"; icon: "bookmark"; says: qsTr("Bookmark"); available: parent.change; onClicked: Pages.toggleBookmark() }
            IconButton { objectName: "give"; icon: "share"; says: qsTr("Export"); available: parent.any; onClicked: Pages.give() }
            IconButton { objectName: "delete"; icon: "delete"; says: qsTr("Delete"); tint: Theme.danger; available: parent.change; onClicked: Pages.remove() }
          }
        }
    }
    // A page between two others. Beside its menu: closes it, whatever is there.
    Item {
        anchors.fill: parent; visible: add.open
        property bool solid: true
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: App.panel = "" }
        WheelHandler {}
    }
    Menu {
        id: add
        objectName: "between menu"
        made: false                     // the overview opens sooner
        property bool asked: false      // here, not in the other one of sidebar and overview
        property int after: 0
        open: asked && App.panel === "between"
        Connections { target: App; function onPanelChanged() { if (App.panel !== "between") add.asked = false } }
        function ask(where, at) {
            make()
            after = where
            const place = at.mapToItem(contents, 0, 0)
            x = Math.max(8, Math.min(contents.width - width - 8, place.x + 22 - width / 2)); y = Math.max(8, Math.min(contents.height - height - 8, place.y + 44))
            asked = true
            App.panel = "between"
        }
        entries: [{ icon: "paper", text: qsTr("Empty page"), key: "page" }, { icon: "pdf", text: qsTr("Pages from a PDF"), key: "pdf" }]
        onChosen: (index, key) => { App.panel = ""; if (key === "page") Pages.add(after); else Pages.addFromPdf(after) }
    }
    onVisibleChanged: if (!visible && add.open) App.panel = ""
    Component.onDestruction: if (add.asked) App.panel = ""
}
