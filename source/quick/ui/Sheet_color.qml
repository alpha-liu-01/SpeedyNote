import QtQuick
import SpeedyNote 1.0

// Changes a colour, at once: one of the tool's (index), of a finished pen (pen), a setting (key), or of text
// (words: which, what: "color" or "background", see QuickWords)
Column {
    id: sheet
    objectName: "colourPicker"
    property var values: ({})
    readonly property int index: values.index === undefined ? -1 : values.index
    readonly property int pen: values.pen === undefined ? -1 : values.pen
    readonly property string key: values.key || ""
    readonly property string words: values.words || ""
    property color stored: "#000000"    // of the setting or the text
    readonly property color now: key !== "" || words !== "" ? stored : pen >= 0 ? (Tools.pens[pen] || { color: "#000000" }).color : index >= 0 && index < Tools.colors.length ? Tools.colors[index] : "#000000"
    onKeyChanged: if (key !== "") stored = Options.value(key)
    Connections { target: Options; enabled: sheet.key !== ""; function onChanged(key) { if (key === sheet.key) sheet.stored = Options.value(key) } }
    function readWords() { stored = Words.lookOf(words)[values.what] || "#ffffff" }
    onWordsChanged: if (words !== "") readWords()
    Connections { target: Words; enabled: sheet.words !== ""; function onLookChanged() { sheet.readWords() } }
    function change(c) { if (words !== "") Words.change(words, values.what, String(c)); else if (key !== "") Options.set(key, String(c)); else if (pen >= 0) Tools.changePen(pen, "color", c); else Tools.setColor(index, c) }
    property real hue: 0
    property real strong: 0
    property real light: 0
    onNowChanged: if (!Qt.colorEqual(now, mixed())) { hue = Math.max(0, now.hsvHue); strong = now.hsvSaturation; light = now.hsvValue }
    function mixed() { return Qt.hsva(hue, strong, light, 1) }
    function mix() { change(mixed()) }
    // A MouseArea relies on Android synthesising mouse events. Receive the
    // original input, and let the sheet scroll on a vertical swipe.
    component ColourSlider: Slider {
        id: track
        width: parent.width
        height: Math.max(44, Theme.target)
        mouseInput: false
        TapHandler { onTapped: point => track.seek(point.position.x) }
        DragHandler {
            target: null
            yAxis.enabled: false
            dragThreshold: 4
            onActiveChanged: if (active) track.seek(centroid.position.x)
            onCentroidChanged: if (active) track.seek(centroid.position.x)
        }
    }
    spacing: 10
    Label { text: qsTr("Colour"); size: Theme.large; weight: Theme.strong }
    Swatches {
        // Keep the whole touch target inside the sheet on a narrow phone.
        columns: Math.max(1, Math.min(8, Math.floor((sheet.width + spacing) / (44 + spacing))))
        size: Math.max(16, Math.floor((sheet.width + spacing) / columns) - spacing)
        colors: ["#000000", "#232629", "#4d5358", "#7f8c8d", "#bdc3c7", "#ffffff", "#795548", "#a1642c",
                 "#b71c1c", "#da4453", "#f67400", "#fdbc4b", "#ffee58", "#27ae60", "#7ddb8f", "#009688",
                 "#0d47a1", "#1d6fd0", "#1d99f3", "#80deea", "#4527a0", "#8e44ad", "#c2185b", "#f48fb1"]
        chosen: { const c = colors; return c.findIndex(x => Qt.colorEqual(x, sheet.now)) }
        onPicked: (i, c) => sheet.change(c)
        onHeld: (i, c) => sheet.change(c)
    }
    ColourSlider {
        objectName: "colourHue"
        value: sheet.hue; says: qsTr("Hue"); onMoved: v => { sheet.hue = Math.min(v, 0.999); if (sheet.strong < 0.05) sheet.strong = 0.8; if (sheet.light < 0.05) sheet.light = 0.8; sheet.mix() }
        colors: Gradient { orientation: Gradient.Horizontal
            GradientStop { position: 0; color: "#ff0000" } GradientStop { position: 0.167; color: "#ffff00" } GradientStop { position: 0.333; color: "#00ff00" } GradientStop { position: 0.5; color: "#00ffff" }
            GradientStop { position: 0.667; color: "#0000ff" } GradientStop { position: 0.833; color: "#ff00ff" } GradientStop { position: 1; color: "#ff0000" } }
    }
    ColourSlider {
        objectName: "colourStrength"
        value: sheet.strong; says: qsTr("Strength"); onMoved: v => { sheet.strong = v; sheet.mix() }
        colors: Gradient { orientation: Gradient.Horizontal; GradientStop { position: 0; color: Qt.hsva(sheet.hue, 0, sheet.light, 1) } GradientStop { position: 1; color: Qt.hsva(sheet.hue, 1, sheet.light, 1) } }
    }
    ColourSlider {
        objectName: "colourBrightness"
        value: sheet.light; says: qsTr("Brightness"); onMoved: v => { sheet.light = v; sheet.mix() }
        colors: Gradient { orientation: Gradient.Horizontal; GradientStop { position: 0; color: "#000000" } GradientStop { position: 1; color: Qt.hsva(sheet.hue, sheet.strong, 1, 1) } }
    }
    // Shown dark, but light on paper: ink has another colour there
    Row {
        objectName: "onPaper"
        readonly property color stored: Tools.onPaper(sheet.now)
        visible: sheet.key === "" && (Tools.dark, stored.valid) && !Qt.colorEqual(stored, sheet.now)
        spacing: Theme.gap
        Rectangle { anchors.verticalCenter: parent.verticalCenter; width: 44; height: 28; radius: 6; color: "#ffffff"; border { width: 1; color: Theme.outline }
            Rectangle { anchors.centerIn: parent; width: 28; height: 12; radius: 6; color: parent.parent.stored } }
        Label { anchors.verticalCenter: parent.verticalCenter; text: qsTr("On paper"); color: Theme.dim }
    }
    property Component footer: Flow {
        layoutDirection: Qt.RightToLeft
        spacing: Theme.gap
        Button { objectName: "colourDone"; label: qsTr("Done"); onClicked: Talk.close() }
        Button { visible: sheet.index >= 0 && Tools.colors.length > 1; main: false; ink: Theme.danger; label: qsTr("Remove"); onClicked: { const i = sheet.index; Talk.close(); Tools.removeColor(i) } }
    }
}
