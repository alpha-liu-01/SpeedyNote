import QtQuick
import SpeedyNote 1.0

// The settings: their pages at the side, one of them beside it. On a phone the list first, then the page.
// Everything counts at once; there is nothing to confirm.
Rectangle {
    id: view
    objectName: "settings"
    property bool solid: true
    property string text: ""            // searched for
    readonly property bool narrow: Form.narrow
    readonly property int bar: narrow ? width : (width < 800 ? 220 : 256) + Form.insetLeft
    readonly property string now: App.part !== "" ? App.part : narrow ? "" : "pen"
    readonly property bool searches: text.trim() !== ""
    property var option: ({})           // whose list is open
    property point at
    color: Theme.page
    focus: true
    Component.onCompleted: { if (Form.keys) leave.nextItemInFocusChain().forceActiveFocus(Qt.TabFocusReason); else forceActiveFocus() }
    Keys.onEscapePressed: back()
    function back() { if (searches && App.panel === "") text = ""; else App.back() }
    function ask(o, from) {
        if (o.kind === "one") {
            if (narrow) { Talk.open("choice", { title: o.name, key: o.key, choices: all.choices(o) }); return }
            option = o; at = from.mapToItem(view, from.width, from.height + 4); App.panel = "option"
        }
        else if (o.kind === "key") Talk.open("key", { id: o.key })
        else if (o.key === "tray") Talk.open("tray")
        else if (o.key === "clear") Talk.open("sure", { title: qsTr("Delete the earlier versions of all notebooks?"), text: qsTr("The notebooks themselves stay as they are. This can't be undone."), label: qsTr("Delete"), danger: true, what: "clear" })
        else if (o.key === "resetKeys") Talk.open("sure", { title: qsTr("Reset all shortcuts?"), text: qsTr("Every shortcut gets the keys it came with."), label: qsTr("Reset"), what: "resetKeys" })
        else if (o.key === "gpu") Options.tryGpuAgain()
        else if (o.key === "roots" || o.key === "oldPlaces" || o.key === "reading" || o.key === "thorough" || o.key === "own") Talk.open(o.key)
        else if (o.key === "config") Options.showSettingsFolder()
        else if (o.key === "web") Options.showWeb()
        else if (o.key === "licences") Talk.open("licences")
    }
    SettingsPages { id: all }
    TapHandler {}

    Item {
        id: side
        visible: !view.narrow || view.now === "" || view.searches
        width: view.bar; height: view.narrow && view.searches ? 122 + Form.insetTop : parent.height; clip: true
        Rectangle { anchors.fill: parent; color: view.narrow ? Theme.page : Theme.side }
        Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.outline; visible: Theme.outlined && !view.narrow }
        Item {
            anchors { fill: parent; leftMargin: Form.insetLeft; rightMargin: view.narrow ? Form.insetRight : 0; topMargin: Form.insetTop }
            IconButton { id: leave; objectName: "leave"; x: 6; y: 8; icon: "back"; says: qsTr("Back"); onClicked: view.back() }
            Label { x: 58; y: 8; width: parent.width - x - 8; height: 48; elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter; text: qsTr("Settings"); size: Theme.large; weight: Theme.strong }
            SearchField { id: search; objectName: "searchSettings"; x: 12; y: 64; width: parent.width - 24; hint: qsTr("Search settings"); shown: view.text; onTyped: t => view.text = t }
            Flickable {
                x: 8; y: 122; width: parent.width - 16; height: parent.height - y
                contentHeight: list.height + 16 + Form.insetBottom; interactive: contentHeight > height; clip: true; boundsBehavior: Flickable.StopAtBounds
                Column {
                    id: list
                    width: parent.width
                    Repeater {
                        model: all.pages
                        Item {
                            id: entry
                            required property var modelData
                            readonly property bool on: !view.narrow && !view.searches && view.now === modelData.id
                            objectName: "part " + modelData.id
                            width: list.width; height: view.narrow ? Math.max(60, words.height + 16) : 48
                            function go() { view.text = ""; App.part = modelData.id }
                            Rectangle {
                                anchors { fill: parent; topMargin: 1; bottomMargin: 1 }
                                radius: Math.min(Theme.buttonRadius, height / 2); color: entry.on ? Theme.chosen : Theme.text; opacity: entry.on ? 1 : tap.pressed ? 0.1 : hover.hovered ? 0.05 : 0
                                Rectangle { visible: entry.on && Theme.choiceBar; anchors.verticalCenter: parent.verticalCenter; width: 3; height: 16; radius: 1.5; color: Theme.accent }
                            }
                            Icon { x: 14; anchors.verticalCenter: parent.verticalCenter; name: entry.modelData.icon; filled: entry.on; size: view.narrow ? 24 : 20; color: entry.on ? Theme.chosenInk : Theme.dim }
                            Column {
                                id: words
                                x: view.narrow ? 56 : 46; width: parent.width - x - 8; anchors.verticalCenter: parent.verticalCenter; spacing: 1
                                Label { width: parent.width; elide: Text.ElideRight; text: entry.modelData.name; color: entry.on ? Theme.tabInk : Theme.text; weight: entry.on ? Theme.marked : Font.Normal }
                                Label { visible: view.narrow; width: parent.width; wrapMode: Text.Wrap; text: entry.modelData.about; color: Theme.dim; size: Theme.small }
                            }
                            HoverHandler { id: hover }
                            Reach { says: entry.modelData.name; on: entry.on; corner: Theme.buttonRadius; onPressed: entry.go() }
                            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: entry.go() }
                        }
                    }
                }
            }
        }
    }
    Item {
        id: content
        visible: !view.narrow || view.now !== "" || view.searches
        readonly property bool titled: !(view.narrow && view.searches)
        x: view.narrow ? Form.insetLeft : view.bar; width: parent.width - x - Form.insetRight; y: titled ? Form.insetTop : side.height; height: parent.height - y
        IconButton { visible: view.narrow && content.titled; objectName: "leavePart"; x: 6; y: 8; icon: "back"; says: qsTr("Back"); onClicked: view.back() }
        Label { visible: content.titled; x: view.narrow ? 58 : options.edge + 4; y: 8; width: parent.width - x - 8; height: 48; elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter; text: view.searches ? qsTr("Found") : view.now !== "" ? all.page(view.now).name : ""; size: Theme.large; weight: Theme.strong }
        OptionList {
            id: options
            y: content.titled ? 58 : 0; width: parent.width; height: parent.height - y
            pages: view.searches ? all.found(view.text) : view.now !== "" ? [all.page(view.now)] : []
            headed: view.searches; choices: row => all.choices(row)
            onAsked: (o, from) => view.ask(o, from)
        }
        Label { visible: view.searches && options.count === 0; anchors.centerIn: parent; text: qsTr("Nothing found"); color: Theme.dim }
    }
    Item { anchors.fill: parent; visible: App.panel === "option"; property bool solid: true; TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: App.panel = "" } }
    Menu {
        objectName: "optionMenu"
        readonly property var now: option.key ? Options.value(option.key) : undefined
        property alias option: view.option
        open: App.panel === "option"
        entries: (view.option.key ? all.choices(view.option) : []).map(c => ({ text: c[1], icon: c[0] === now ? "check" : "", key: c[0] }))
        x: Math.max(8, Math.min(view.width - width - 8, view.at.x - width)); y: Math.max(8, Math.min(view.height - height - 8, view.at.y))
        onChosen: (index, key) => { App.panel = ""; Options.set(view.option.key, key) }
    }
}
