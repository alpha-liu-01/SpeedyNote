import QtQuick
import SpeedyNote 1.0

// What a new page looks like
Item {
    id: picture
    property int turn: 0
    property string from: "paper/"      // or "book/" for the notebook in use
    Connections { target: Options; function onChanged(key) { if (key.startsWith(picture.from) || key === picture.type) ++picture.turn } }
    readonly property string type: from === "book/" ? "book/type" : "background/type"
    function now(key) { turn; return Options.value(key) }
    readonly property var size: String(now(from + "size")).split("x").map(Number)
    readonly property int kind: now(type) || 0             // undefined while the row goes
    readonly property color line: now(from + "lines") || "transparent"
    readonly property real part: 200 / 1632                   // so that all sizes fit, and can be compared
    readonly property real gap: Number(now(from + "spacing")) * part
    implicitHeight: 216; height: 216
    Rectangle {
        id: page
        anchors.centerIn: parent; width: picture.size[0] * picture.part; height: picture.size[1] * picture.part; color: picture.now(picture.from + "color"); clip: true
        Repeater { model: picture.kind === 3 || picture.kind === 4 ? Math.floor(page.height / picture.gap) : 0; Rectangle { required property int index; y: (index + 1) * picture.gap; width: page.width; height: 1; color: picture.line } }
        Repeater { model: picture.kind === 3 ? Math.floor(page.width / picture.gap) : 0; Rectangle { required property int index; x: (index + 1) * picture.gap; width: 1; height: page.height; color: picture.line } }
        Rectangle { anchors.fill: parent; color: "transparent"; border { width: 1; color: Theme.outline } }
    }
    Label { anchors { left: page.right; leftMargin: 14; right: parent.right; bottom: page.bottom } wrapMode: Text.Wrap; text: qsTr("%1 × %2 mm").arg(Math.round(picture.size[0] / 96 * 25.4)).arg(Math.round(picture.size[1] / 96 * 25.4)); color: Theme.dim; size: Theme.small }
}
