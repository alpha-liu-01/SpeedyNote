import QtQuick
import SpeedyNote 1.0

// One setting: words, and beside or below them what changes it
Item {
    id: me
    property var option: ({})
    property bool first: true
    property var value: option.key !== undefined && option.kind !== "key" ? Options.value(option.key) : undefined
    property bool allowed: !option.needs || Options.value(option.needs) === true
    property int turn: 0                // counts changes of shortcuts
    property var list: () => option.choices
    signal asked(var option, Item from)
    objectName: "option " + (option.key || option.kind)
    readonly property bool special: ["styles", "layouts", "paper", "storage", "about"].indexOf(option.kind) >= 0
    readonly property bool under: special || option.kind === "colors" || (width < 520 && ["few", "slider"].indexOf(option.kind) >= 0)
    readonly property bool tapped: ["switch", "one", "go", "key"].indexOf(option.kind) >= 0
    readonly property int named: option.name ? words.height : 0
    readonly property real wide: width - 32
    Connections {
        target: Options
        function onChanged(key) {
            if (key === me.option.key || key === me.option.raw) me.value = Options.value(me.option.key)
            if (key === me.option.needs) me.allowed = Options.value(key) === true
        }
        function onShortcutsChanged() { ++me.turn }
    }
    visible: allowed
    height: !allowed ? 0 : under ? (named > 0 ? named + 22 : 14) + control.height + 14 : Math.max(56, named + 24, control.height + 12)
    function change(v) { Options.set(option.key, v) }
    function act() { if (option.kind === "switch") change(!value); else asked(option, control) }

    Loader {                            // tapped as a whole
        active: me.tapped
        anchors { fill: parent; margins: 3 }
        sourceComponent: Rectangle {
            radius: Theme.itemRadius; color: Qt.alpha(Theme.text, tap.pressed ? 0.08 : hover.hovered ? 0.04 : 0)
            HoverHandler { id: hover; margin: 3 }
            TapHandler { id: tap; margin: 3; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: me.act() }
            Reach { role: me.option.kind === "switch" ? Accessible.CheckBox : Accessible.Button; says: me.option.name || ""; on: me.value === true; corner: Theme.itemRadius; onPressed: me.act() }
        }
    }
    Rectangle { visible: !me.first; x: 16; width: parent.width - 32; height: 1; color: Theme.outline; opacity: 0.6 }
    Column {
        id: words
        visible: me.option.name !== undefined
        x: 16; y: me.under ? 12 : (me.height - height) / 2; spacing: 2
        width: me.under ? me.wide : me.width - 48 - control.width
        Label { width: parent.width; wrapMode: Text.Wrap; text: me.option.name || "" }
        Label { visible: text !== ""; width: parent.width; wrapMode: Text.Wrap; text: me.option.note || ""; color: Theme.dim; size: Theme.small }
    }
    Loader {
        id: control
        x: me.under ? 16 : me.width - width - 16
        y: me.under ? (me.named > 0 ? me.named + 22 : 14) : (me.height - height) / 2
        sourceComponent: ({ "switch": onOff, few: few, one: one, slider: slider, colors: colors, "do": push, go: go, key: key, styles: styles, layouts: layouts, paper: paper, storage: storage, about: about })[me.option.kind] || null
    }

    Component { id: onOff; Knob { on: me.value === true } }
    Component { id: few; Segments { width: me.under ? me.wide : Math.min(implicitWidth + 24, me.width * 0.6); says: me.option.name || ""; choices: me.option.choices; value: me.value; onPicked: v => me.change(v) } }
    Component {
        id: slider
        Item {
            width: me.under ? me.wide : 320; height: move.height
            Slider { id: move; width: parent.width - 76; says: me.option.name || ""; from: me.option.from; to: me.option.to; step: me.option.step; value: Number(me.value); onMoved: v => me.change(v) }
            Label { anchors { right: parent.right; verticalCenter: parent.verticalCenter } text: Math.round(me.value) + " " + me.option.unit; color: Theme.dim }
        }
    }
    Component {
        id: one
        Row {
            spacing: 6
            Label { anchors.verticalCenter: parent.verticalCenter; width: Math.min(implicitWidth, me.width * 0.45); elide: Text.ElideRight; text: { const c = me.list().find(x => x[0] === me.value); return c ? c[1] : String(me.value) } color: Theme.dim }
            Icon { anchors.verticalCenter: parent.verticalCenter; name: "down"; size: 18; color: Theme.dim }
        }
    }
    Component {
        id: go
        Row {
            spacing: 6
            Label { anchors.verticalCenter: parent.verticalCenter; text: me.option.says || ""; color: Theme.dim }
            Icon { anchors.verticalCenter: parent.verticalCenter; name: "next"; size: 18; color: Theme.dim }
        }
    }
    Component { id: push; IconButton { objectName: "push"; label: me.option.label; tint: Theme.accentText; onClicked: me.asked(me.option, control); Rectangle { anchors { fill: parent; margins: 4 } radius: Math.min(Theme.buttonRadius, height / 2); color: "transparent"; border { width: 1; color: Theme.outline } } } }
    Component {
        id: key
        Row {
            id: keys
            spacing: 8
            readonly property var now: { me.turn; return Options.shortcut(me.option.key) }
            Label { anchors.verticalCenter: parent.verticalCenter; visible: keys.now.how > 0; text: keys.now.how === 1 ? qsTr("while held") : qsTr("on and off"); color: Theme.accentText; size: Theme.small }
            Repeater {
                model: keys.now.keys
                Rectangle {
                    required property string modelData
                    width: Math.max(30, cap.width + 16); height: 30; radius: Math.min(6, Theme.buttonRadius); color: Theme.sunken; border { width: 1; color: Theme.outline }
                    Label { id: cap; anchors.centerIn: parent; text: parent.modelData; size: Theme.small }
                }
            }
            Label { anchors.verticalCenter: parent.verticalCenter; visible: keys.now.keys.length === 0; text: "\u2013"; color: Theme.dim }
        }
    }
    Component {
        id: colors
        Flow {
            width: me.wide; spacing: 4
            readonly property string stored: { me.value; return String(me.option.raw ? Options.value(me.option.raw) : me.value) }
            readonly property bool own: stored !== "" && !me.option.choices.some(c => c !== "" && Qt.colorEqual(c, stored))
            Repeater {
                model: me.option.choices
                Item {
                    id: dot
                    required property string modelData
                    readonly property bool on: modelData === "" ? parent.stored === "" : parent.stored !== "" && Qt.colorEqual(parent.stored, modelData)
                    objectName: "color " + modelData
                    width: 44; height: 44
                    Rectangle { anchors.fill: parent; radius: 22; color: "transparent"; border { width: 2; color: Theme.ring } visible: parent.on }
                    Rectangle {
                        anchors { fill: parent; margins: 5 } radius: 17; color: dot.modelData === "" ? Theme.sunken : dot.modelData; border { width: 1; color: Theme.dark ? "#50ffffff" : "#30000000" }
                        Icon { visible: dot.modelData === ""; anchors.centerIn: parent; name: "look"; size: 18; color: Theme.dim }
                    }
                    Reach { role: Accessible.RadioButton; says: dot.modelData === "" ? qsTr("Light or dark like the app") : qsTr("Colour %1").arg(dot.modelData); on: dot.on; corner: 22; onPressed: me.change(dot.modelData) }
                    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: me.change(dot.modelData) }
                }
            }
            Item {                      // another one
                width: 44; height: 44
                Rectangle { anchors.fill: parent; radius: 22; color: "transparent"; border { width: 2; color: Theme.ring } visible: parent.parent.own }
                Rectangle { anchors { fill: parent; margins: 5 } radius: 17; visible: parent.parent.own; color: visible ? parent.parent.stored : "transparent" }
                IconButton { anchors.centerIn: parent; size: 44; icon: "add"; says: qsTr("Another colour"); tint: parent.parent.own ? (Qt.color(parent.parent.stored).hslLightness > 0.6 ? "#333338" : "#ffffff") : Theme.dim; onClicked: Talk.open("color", { key: me.option.key }) }
            }
        }
    }
    Component { id: styles; StyleTiles { width: me.wide } }
    Component {
        id: layouts
        Column {
            width: me.wide; spacing: 8
            LayoutTiles { width: parent.width; value: me.value; onPicked: v => me.change(v) }
            Label { visible: !Form.choosable; width: parent.width; wrapMode: Text.Wrap; text: qsTr("In a window as small as this one the pens are always at the edge."); color: Theme.dim; size: Theme.small }
        }
    }
    Component { id: paper; PaperPicture { width: me.wide; from: me.option.from || "paper/" } }
    Component { id: storage; StorageBar { width: me.wide } }
    Component {
        id: about
        Column {
            width: me.wide; spacing: 2
            Label { text: "SpeedyNote"; size: 24; weight: Theme.strong }
            Label { text: Options.version; color: Theme.dim }
            Label { width: parent.width; wrapMode: Text.Wrap; text: qsTr("By alpha-liu-01 and contributors"); color: Theme.dim; size: Theme.small }
        }
    }
}
