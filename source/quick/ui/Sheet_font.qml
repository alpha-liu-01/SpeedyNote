import QtQuick
import SpeedyNote 1.0

// Which font: of (see QuickWords). Each with a word in it, made when it comes into view.
Item {
    id: sheet
    property var values: ({})
    readonly property string now: Words.lookOf(values.of || "typing").font || ""
    readonly property bool fills: true
    property string asked: ""
    implicitHeight: 620
    function take(name) { Words.change(values.of || "typing", "font", name); Talk.close() }
    Label { id: title; y: 6; text: qsTr("Font"); size: Theme.large; weight: Theme.strong }
    SearchField { id: field; objectName: "fontSearch"; anchors { left: title.right; leftMargin: 16; right: parent.right } y: -4; hint: qsTr("Search"); onTyped: text => sheet.asked = text.toLowerCase() }
    ListView {
        id: list
        objectName: "fonts"
        x: -8; y: 54; width: parent.width + 16; height: parent.height - y
        clip: true; boundsBehavior: Flickable.StopAtBounds; reuseItems: true
        model: [""].concat(Words.fonts).filter(f => sheet.asked === "" || f.toLowerCase().includes(sheet.asked))
        Component.onCompleted: positionViewAtIndex(Math.max(0, model.indexOf(sheet.now)), ListView.Center)
        delegate: Item {
            id: line
            required property string modelData
            readonly property bool on: modelData === sheet.now
            readonly property string name: modelData || qsTr("Of the system")
            objectName: "font " + modelData
            width: list.width; height: 48
            Back { anchors.fill: parent; radius: Theme.itemRadius; pressed: tap.pressed }
            Icon { x: 8; visible: line.on; anchors.verticalCenter: parent.verticalCenter; name: "check"; color: Theme.accentText }
            Label { x: 42; width: parent.width - x - sample.width - 20; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter; text: line.name; weight: line.on ? Theme.marked : Font.Normal }
            Text { id: sample; anchors { right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter } text: "Abc"; font { family: line.modelData || Qt.application.font.family; pixelSize: 20 } color: Theme.dim }
            Reach { role: Accessible.RadioButton; says: line.name; on: line.on; corner: Theme.itemRadius; onPressed: sheet.take(line.modelData) }
            TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: sheet.take(line.modelData) }
        }
    }
}
