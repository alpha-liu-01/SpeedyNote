import QtQuick
import SpeedyNote 1.0

// The colour of text, and that behind it
Column {
    id: both
    property string of                  // see QuickWords
    property var look: ({})
    property bool behind: of !== "new"
    signal picked()
    spacing: 2
    component Colors: Flow {
        id: row
        property string what
        property string none            // what it is called if there is none
        property var colors: []
        readonly property string now: both.look[what] || ""
        readonly property bool unset: now === "" || (what === "color" && both.of === "typing" && both.look.ownColor !== true)
        readonly property bool own: !unset && !colors.some(c => Qt.colorEqual(c, now))
        width: both.width
        function pick(c) { Words.change(both.of, what, c); both.picked() }
        Repeater {
            model: [""].concat(row.colors)
            Item {
                id: dot
                required property string modelData
                readonly property bool on: modelData === "" ? row.unset : !row.unset && Qt.colorEqual(row.now, modelData)
                objectName: row.what + " " + modelData
                width: 44; height: 44
                Rectangle { anchors { fill: parent; margins: 2 } radius: width / 2; color: "transparent"; border { width: 2; color: Theme.ring } visible: dot.on }
                Rectangle {
                    anchors { fill: parent; margins: 7 } radius: width / 2; color: dot.modelData === "" ? Theme.sunken : dot.modelData; border { width: 1; color: Theme.dark ? "#50ffffff" : "#30000000" }
                    Icon { visible: dot.modelData === ""; anchors.centerIn: parent; name: row.what === "color" ? "look" : "close"; size: 18; color: Theme.dim }
                }
                Reach { role: Accessible.RadioButton; says: dot.modelData === "" ? row.none : qsTr("Colour %1").arg(dot.modelData); on: dot.on; corner: 22; onPressed: row.pick(dot.modelData) }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: row.pick(dot.modelData) }
            }
        }
        Item {                          // another one
            width: 44; height: 44
            Rectangle { anchors { fill: parent; margins: 2 } radius: width / 2; color: "transparent"; border { width: 2; color: Theme.ring } visible: row.own }
            Rectangle { anchors { fill: parent; margins: 7 } radius: width / 2; visible: row.own; color: row.own ? row.now : "transparent" }
            IconButton { objectName: row.what + " other"; size: 44; icon: "add"; says: qsTr("Another colour"); tint: row.own ? (Qt.color(row.now).hslLightness > 0.6 ? "#333338" : "#ffffff") : Theme.dim; onClicked: { both.picked(); Talk.open("color", { words: both.of, what: row.what }) } }
        }
    }
    Label { text: qsTr("Text"); size: Theme.small; color: Theme.dim }
    Colors { what: "color"; none: qsTr("Automatic"); colors: [Tools.dark ? "#e8eaed" : "#232629", "#da4453", "#f67400", "#27ae60", "#1d99f3", "#8e44ad", "#7f8c8d", "#ffffff"] }
    Label { visible: both.behind; topPadding: 6; text: qsTr("Behind it"); size: Theme.small; color: Theme.dim }
    Colors { visible: both.behind; what: "background"; none: qsTr("None"); colors: Tools.dark
        ? ["#625800", "#573000", "#44071c", "#3b1841", "#042744", "#19371a", "#4a4a4a", "#000000"]    // the same, for light text
        : ["#fff59d", "#ffd8a8", "#f8bbd0", "#e1bee7", "#bbdefb", "#c8e6c9", "#e0e0e0", "#ffffff"] }
}
