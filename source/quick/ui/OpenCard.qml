import QtQuick
import SpeedyNote 1.0

// An annotation, open: next to its sign, or from below on a phone. Closed by a press on the page.
Item {
    id: root
    property real topLimit: 12
    property real leftLimit: 0
    property real rightLimit: 0
    property Item area                  // of the canvas
    readonly property bool docked: Form.narrow
    readonly property bool bare: Cards.look === "B"
    readonly property real floor: Words.on ? Words.lower : height - Form.insetBottom - Form.keyboard
    readonly property rect box: Qt.rect(body.x, body.y, body.width, body.height)
    property var card: Cards.card       // stays while it fades
    property int adding: -1             // where a new note is written
    property int asked: -1              // the menu is about this one of its things, or
    property string menuFor: ""         // "add", "card", "thing"
    readonly property var things: card.things || []
    readonly property bool changes: !App.readOnly

    Connections {
        target: Cards
        function onCardChanged() { menu.open = false; if (Cards.open) root.card = Cards.card; else root.adding = -1 }
        function onWriteNow(index) { root.writeNew(index) }
        function onWritingChanged() { if (Cards.writing < 0) root.adding = -1; else keep.restart() }
    }
    Connections {
        target: Words
        enabled: Cards.writing >= 0
        function onMoved() { keep.restart() }
        function onLookChanged() { keep.restart() }
    }
    Timer { id: keep; interval: 0; onTriggered: root.keepLine() }
    function keepLine() {               // the line one writes in can be seen
        if (Cards.writing < 0) return
        const at = inside.mapFromItem(null, Words.caret.x, Words.caret.y), high = Words.caret.height
        const to = at.y + high + 10 > scroll.contentY + scroll.height ? at.y + high + 10 - scroll.height : at.y - 6 < scroll.contentY ? at.y - 6 : scroll.contentY
        scroll.contentY = Math.max(0, Math.min(to, scroll.contentHeight - scroll.height))
    }
    function writeNew(index) {
        adding = index
        Qt.callLater(() => { const words = list.textOf(index); if (Cards.open && words) Cards.write(index, words, Qt.point(-1, -1)); else root.adding = -1 })
    }
    function ask(what, index, button) {
        if (menu.open && menuFor === what && asked === index) { menu.open = false; return }
        menuFor = what; asked = index
        const at = button.mapToItem(root, 0, 0)
        menu.at = Qt.rect(at.x, at.y, button.width, button.height)
        menu.open = true
    }

    Surface {
        id: body
        objectName: "card"
        readonly property rect sign: Qt.rect(Cards.sign.x + root.area.x, Cards.sign.y + root.area.y, Cards.sign.width, Cards.sign.height)
        readonly property real wide: root.docked ? root.width : Math.min(320, root.width - root.leftLimit - root.rightLimit - 24)
        readonly property real beyond: root.docked ? 40 : 0             // its lower corners aren't seen
        readonly property real under: root.docked && !Words.on ? Form.insetBottom : 0
        readonly property real most: root.docked ? (Words.on ? root.floor - root.topLimit : root.height * 0.6) : Math.min(520, root.floor - root.topLimit - 12)
        readonly property real tall: Math.min(most, scroll.y + scroll.contentHeight + foot.height + 12)
        readonly property bool atRight: sign.x + sign.width + 12 + wide <= root.width - root.rightLimit - 12
        readonly property bool atLeft: !atRight && sign.x - 12 - wide >= root.leftLimit + 12
        readonly property bool pinned: Cards.from.width > 0
        readonly property real wantX: pinned ? Cards.from.x + root.area.x : atRight ? sign.x + sign.width + 12 : atLeft ? sign.x - 12 - wide : sign.x + (sign.width - wide) / 2
        readonly property real wantY: pinned ? Cards.from.y + root.area.y : atRight || atLeft ? sign.y - 8 : sign.y + sign.height + 12 + tall <= root.floor - 12 ? sign.y + sign.height + 12 : sign.y - tall - 12
        property real shown: Cards.open ? 1 : 0
        property real pulled: 0
        property real slide: 0
        Connections { target: Cards; function onCardChanged() { if (Cards.open) body.pulled = 0 } }
        Behavior on shown { NumberAnimation { duration: root.docked ? Theme.calm : Theme.quick; easing.type: Easing.OutCubic } }
        visible: shown > 0
        enabled: Cards.open
        solid: Cards.open
        deep: true
        radius: Math.min(Theme.sheetRadius, 20)
        width: wide; height: tall + beyond + under
        x: root.docked ? 0 : Math.max(root.leftLimit + 12, Math.min(root.width - root.rightLimit - wide - 12, wantX))
        y: root.docked ? root.floor - tall + pulled + (1 - shown) * (tall + Form.insetBottom + 30) : Math.max(root.topLimit, Math.min(root.floor - tall - 12, wantY))
        opacity: root.docked ? 1 : shown
        scale: root.docked ? 1 : 0.95 + 0.05 * shown
        transformOrigin: atLeft ? Item.TopRight : Item.TopLeft
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: menu.open = false }      // nothing for what lies below
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("Annotation")

        // Without a head: a bar in the colour of the mark
        Rectangle { visible: root.bare; x: 0; y: 14; width: 4; height: body.tall - 28; radius: 2; color: root.card.color || "transparent" }
        Item {                          // pulled down it closes, on a phone
            objectName: "cardHead"
            width: parent.width; height: scroll.y
            Rectangle { visible: root.docked; width: 36; height: 4; radius: 2; y: 7; anchors.horizontalCenter: parent.horizontalCenter; color: Theme.outline }
            DragHandler {
                enabled: root.docked; target: null; xAxis.enabled: false
                onTranslationChanged: if (active) body.pulled = Math.max(0, activeTranslation.y)
                onActiveChanged: if (!active) { if (body.pulled > 70) Cards.close(); else body.pulled = 0 }
            }
        }
        readonly property int lead: root.docked ? 12 : 0
        Item {
            id: head
            visible: !root.bare
            y: body.lead; width: parent.width; height: 48
            Rectangle { visible: root.card.marked === true; x: 16; width: 12; height: 12; radius: 6; anchors.verticalCenter: parent.verticalCenter; color: root.card.color || "transparent"; border { width: 1; color: "#30000000" } }
            Label {
                x: root.card.marked ? 36 : 16; width: parent.width - x - buttons.width - 8; anchors.verticalCenter: parent.verticalCenter
                elide: Text.ElideRight; maximumLineCount: 1; textFormat: Text.PlainText
                text: root.card.words || qsTr("Note"); color: Theme.dim; size: Theme.small; weight: Theme.strong
            }
        }
        component Pinning: IconButton { objectName: "pin"; size: 44; visible: root.changes && root.card.isNew !== true && !root.docked; icon: "pin"; on: root.card.pinned === true; says: on ? qsTr("Take it off the side of the page") : qsTr("Keep it beside the page"); onClicked: Cards.pin(!on) }
        component More: IconButton { id: more; objectName: "cardMore"; size: 44; visible: root.card.isNew !== true; icon: "more"; says: qsTr("More"); onClicked: root.ask("card", -1, more) }
        component Closing: IconButton { objectName: "closeCard"; size: 44; icon: "close"; says: qsTr("Close"); onClicked: Cards.close() }
        Row {
            id: buttons
            anchors { right: parent.right; rightMargin: root.bare ? 6 : 4 } y: root.bare ? foot.y + 2 : body.lead + 2; z: 1
            Pinning {} More {} Closing {}
        }
        Flickable {
            id: scroll
            x: 16; y: root.bare ? body.lead + 14 : body.lead + 48
            width: parent.width - 32; height: Math.max(0, body.tall - y - foot.height - 12)
            contentHeight: inside.height; clip: true
            interactive: contentHeight > height + 1; boundsBehavior: Flickable.StopAtBounds
            Column {
                id: inside
                width: parent.width; spacing: 8
                Label { visible: root.bare && root.card.words !== ""; width: parent.width; wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight; textFormat: Text.PlainText; text: root.card.words || ""; color: Theme.dim; size: Theme.small }
                CardThings {
                    id: list
                    width: parent.width
                    card: root.card; live: true; adding: root.adding; boxes: !root.bare
                    onAsked: (index, at) => root.ask("thing", index, at)
                }
            }
        }
        Item {
            id: foot
            y: body.tall - height - 6
            width: parent.width; height: root.bare ? 48 : root.changes ? 46 : 0
            Item {
                id: attach
                objectName: "attach"
                visible: !root.bare && root.changes
                x: 12; width: chip.width + 8; height: 44; anchors.verticalCenter: parent.verticalCenter
                function go() { root.ask("add", -1, attach) }
                Rectangle {
                    id: chip
                    anchors.centerIn: parent; width: plus.width + 26; height: 36; radius: Theme.chipRadius; color: Theme.sunken
                    Row { id: plus; anchors.centerIn: parent; spacing: 6
                        Icon { name: "add"; size: 18; color: Theme.accentText; anchors.verticalCenter: parent.verticalCenter }
                        Label { text: qsTr("Attach"); color: Theme.accentText; anchors.verticalCenter: parent.verticalCenter } }
                }
                Reach { says: qsTr("Attach"); onPressed: attach.go() }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: attach.go() }
            }
            Row {
                visible: root.bare && root.changes; x: 6; y: 2
                IconButton { objectName: "addNote"; size: 44; icon: "note"; tint: Theme.dim; says: qsTr("Add a note"); onClicked: root.writeNew(root.things.length) }
                IconButton { objectName: "addLink"; size: 44; icon: "link"; tint: Theme.dim; says: qsTr("Add a link"); onClicked: Cards.addLink() }
                IconButton { objectName: "addPlace"; size: 44; icon: "paper"; tint: Theme.dim; says: qsTr("Add a place in this notebook"); onClicked: Cards.addPlace() }
            }
        }
    }
    Menu {
        id: menu
        objectName: "cardMenu"
        property rect at
        readonly property var thing: root.things[root.asked] || ({})
        readonly property bool alone: root.things.length === 1 && root.things[0].kind === "note"
        x: Math.max(8, Math.min(root.width - width - 8, root.menuFor === "add" ? at.x : at.x + at.width - width))
        y: at.y + at.height + 4 + height <= root.floor - 8 ? at.y + at.height + 4 : Math.max(8, at.y - height - 4)
        entries: {
            if (root.menuFor === "add") return [{ icon: "note", text: qsTr("Note"), key: "note" }, { icon: "link", text: qsTr("Link"), key: "link" }, { icon: "paper", text: qsTr("Place in this notebook"), key: "place" }]
            const all = []
            const one = kind => {
                if (kind === "note") all.push({ icon: "text-style", text: qsTr("Title of the note"), key: "change" })
                if (kind === "link") all.push({ icon: "rename", text: qsTr("Change the address"), key: "change" })
                all.push({ icon: "close", text: kind === "note" ? qsTr("Delete this note") : qsTr("Remove"), key: "remove", danger: kind === "note" })
            }
            if (root.menuFor === "thing") { one(thing.gone && thing.kind === "note" ? "" : thing.kind); return all }
            if (root.changes) {
                all.push({ icon: "highlighter", text: root.card.marked ? qsTr("Colour, style and size") : qsTr("Colour, move"), key: "select" })
                all.push({ icon: "rename", text: root.card.words ? qsTr("Change the heading") : qsTr("Heading"), key: "rename" })
                if (alone && root.things[0].title) all.push({ icon: "text-style", text: qsTr("Title of the note"), key: "change" })
            }
            if (root.card.words) all.push({ icon: "copy", text: root.card.marked && !root.card.named ? qsTr("Copy the marked words") : qsTr("Copy the heading"), key: "copy" })
            all.push({ icon: "look", text: root.bare ? qsTr("The other look (A)") : qsTr("The other look (B)"), key: "look" })
            if (root.changes) {
                all.push({ text: "" })
                if (alone && root.card.marked) all.push({ icon: "close", text: qsTr("Delete only the note"), key: "remove" })
                all.push({ icon: "delete", text: qsTr("Delete"), key: "erase", danger: true })
            }
            return all
        }
        onChosen: (index, key) => {
            open = false
            const which = root.menuFor === "thing" ? thing.index : alone ? root.things[0].index : -1
            if (key === "note") root.writeNew(root.things.length)
            else if (key === "link") Cards.addLink()
            else if (key === "place") Cards.addPlace()
            else if (key === "change") Cards.change(which)
            else if (key === "remove") Cards.remove(which)
            else if (key === "rename") Cards.rename()
            else if (key === "copy") Cards.copyWords()
            else if (key === "select") Cards.select()
            else if (key === "erase") Cards.erase()
            else if (key === "look") Cards.look = root.bare ? "A" : "B"
        }
    }
}
