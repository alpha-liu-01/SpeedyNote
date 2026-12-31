import QtQuick
import SpeedyNote 1.0

// The one window: the launcher slides over the notebook, the settings over both, and sheets lie on everything.
// What isn't in front can't be used, not with keys either. Only the canvas stays as it is.
Item {
    id: root
    focus: true
    readonly property bool asked: Talk.sheet.name !== undefined
    // Otherwise it is a shortcut like others (navigation.escape)
    Keys.onEscapePressed: event => { if (asked || App.cover !== "") App.back(); else event.accepted = false }

    NotebookPage {
        id: notebook
        anchors.fill: parent
        visible: launcher.away > 0       // under the launcher, the canvas needn't paint
        used: App.page === "notebook" && App.cover === "" && !root.asked
        wanted: App.page === "notebook" || root.settled
        stage: root.stage
    }
    Loader {
        id: launcher
        width: parent.width; height: parent.height
        property real away: App.page === "launcher" ? 0 : 1    // not x, which changes with the window too
        x: -width * away
        visible: away < 1
        enabled: App.page === "launcher" && App.cover === "" && !root.asked
        Behavior on away { enabled: root.width > 0 && App.tabs.length > 0; NumberAnimation { duration: 280; easing.type: Easing.OutCubic } }
        active: visible || root.settled
        sourceComponent: LauncherPage {}
    }
    // What isn't seen at the start is made a little later, so that the first picture comes sooner
    // (In whole parts, one after another. Not with `asynchronous`: what measures its entries would do that too soon.)
    property int stage: 0
    readonly property bool settled: stage > 0
    Timer { running: root.stage < 3; repeat: true; interval: root.stage === 0 ? 600 : 60; onTriggered: ++root.stage }

    // What the canvas asks for, such as cut and copy
    Menu {
        id: menu
        objectName: "menu"
        open: App.panel === "canvas"
        onOpenChanged: if (!open) App.chooseFromMenu(-1)    // nothing, if one was chosen before
        onChosen: index => { App.chooseFromMenu(index); App.panel = "" }
        Connections {
            target: App
            function onMenuRequested(entries, at) {
                menu.entries = entries.map(e => ({ text: e.text, off: !e.enabled }))
                menu.x = Qt.binding(() => Math.max(8, Math.min(at.x, root.width - menu.width - 8)))
                menu.y = Qt.binding(() => Math.max(8, Math.min(at.y, root.height - menu.height - 8)))
                App.panel = "canvas"
            }
        }
    }
    // Over everything: loaded when they are needed, and kept until they have slid away
    Loader {
        id: settings
        property real shown: App.cover === "settings" ? 1 : 0
        Behavior on shown { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        active: shown > 0
        width: parent.width; height: parent.height; x: width * (1 - shown)
        enabled: App.cover === "settings" && !root.asked
        sourceComponent: SettingsPage {}
    }
    Loader {
        active: App.cover === "welcome"
        anchors.fill: parent
        enabled: !root.asked
        sourceComponent: Welcome {}
    }
    Told {
        id: told
        // A recent message can cover the buttons of these sheets on short screens.
        z: ["book", "give", "color"].includes(Talk.sheet.name) ? 1 : 3
        // Above the buttons that stand at the lower edge
        readonly property int low: App.page !== "notebook" || App.cover !== "" ? Form.narrow && App.cover === "" ? 88 + 56 : 20
                                 : Form.layout === "phone" ? 110 + Theme.target : Form.layout === "tray" && App.trayEdge === "bottom" ? 86 : 20
        readonly property int picking: App.page === "launcher" && App.cover === "" && launcher.item ? launcher.item.selectionHeight : 0
        y: parent.height - height - Math.max(low, picking + 8) - Math.max(Form.insetBottom, Form.keyboard)
    }
    Sheets { z: 2; anchors.fill: parent }
}
