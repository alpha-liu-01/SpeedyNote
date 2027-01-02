import QtQuick
import SpeedyNote 1.0

// "Read thoroughly": the large model is fetched once. Also how far that is, or the reading; and when it is here, how it is used
Column {
    id: sheet
    property var values: ({})
    readonly property int wide: 560
    readonly property string state_: Thorough.reading ? "reads" : Thorough.state
    readonly property bool loads: state_ === "coming" || state_ === "paused"
    readonly property bool waits: state_ === "coming" || (state_ === "paused" && Options.value("handwriting/onlyWifi") === true && Thorough.trouble !== "")
    property string room: Thorough.room()
    property bool fits: Thorough.hasRoom()
    property string chip: Thorough.chip()
    Connections { target: Thorough; function onChanged() { sheet.chip = Thorough.chip() } }
    spacing: 16
    component Fact: Row {
        property string icon
        property string says
        property bool bad: false
        width: parent.width; spacing: 14
        Icon { name: parent.icon; size: 22; color: parent.bad ? Theme.danger : Theme.accentText }
        Label { width: parent.width - 36; wrapMode: Text.Wrap; text: parent.says; color: parent.bad ? Theme.danger : Theme.text }
    }
    component Line: OptionRow { x: -16; width: sheet.width + 32; first: false; onAsked: o => { if (o.key === "remove") { Thorough.remove(); Talk.close() } } }

    Label {
        objectName: "title"
        width: parent.width; wrapMode: Text.Wrap; size: Theme.large; weight: Theme.strong
        text: sheet.state_ === "coming" ? qsTr("Downloading") : sheet.state_ === "paused" ? qsTr("The download is paused") : sheet.state_ === "reads" ? Thorough.doing : qsTr("Read thoroughly")
    }

    // ----- Not here yet
    Column {
        visible: sheet.state_ === "away"; width: parent.width; spacing: 14
        Label { width: parent.width; wrapMode: Text.Wrap; bottomPadding: 2; text: qsTr("Reads formulas, and writing that the quick way gets wrong.") }
        Fact { icon: "download"; bad: !sheet.fits; says: qsTr("%1, once.").arg(Thorough.size) + " " + sheet.room }
        Fact { icon: "notebook"; says: qsTr("Then it works without a network. Your notes stay on this device.") }
        Fact { icon: "recent"; says: Thorough.takes() }
    }
    // ----- On its way
    Column {
        visible: sheet.loads; width: parent.width; spacing: 10
        Progress { objectName: "bar"; width: parent.width; height: 6; radius: 3; part: Thorough.part }
        Label { objectName: "amount"; width: parent.width; wrapMode: Text.Wrap; color: Theme.dim; size: Theme.small; text: Thorough.amount }
        Label { objectName: "trouble"; visible: text !== ""; width: parent.width; wrapMode: Text.Wrap; color: sheet.waits ? Theme.text : Theme.danger; text: Thorough.trouble }
        Label { visible: sheet.state_ === "coming" && Thorough.trouble === ""; width: parent.width; wrapMode: Text.Wrap; text: qsTr("It goes on while you write, and after a break in the network.") }
    }
    Line { visible: Thorough.mobile && (sheet.state_ === "away" || sheet.loads); first: true; option: ({ kind: "switch", key: "handwriting/onlyWifi", name: qsTr("Only over Wi-Fi") }) }
    // ----- Reading
    Column {
        visible: sheet.state_ === "reads"; width: parent.width; spacing: 10
        Progress { width: parent.width; height: 6; radius: 3; part: Thorough.progress }
        Label { width: parent.width; wrapMode: Text.Wrap; text: qsTr("You can go on writing. What was read stays, and the next time it goes on from there.") }
    }
    // ----- Here
    Label { visible: sheet.state_ === "here"; width: parent.width; wrapMode: Text.Wrap; text: qsTr("Reads formulas, and writing that the quick way gets wrong.") + " " + Thorough.takes() }
    Column {
        visible: sheet.state_ === "here"; width: parent.width
        Line { visible: Thorough.quick; first: true; option: ({ kind: "switch", key: "handwriting/thoroughByItself", name: qsTr("Read thoroughly by itself"), note: qsTr("After the quick way, if the battery allows it.") }) }
        Line { first: !Thorough.quick; option: ({ kind: "few", key: "handwriting/thoroughOn", name: qsTr("It runs on"), note: sheet.chip, choices: [["auto", qsTr("What is fastest")], ["processor", qsTr("The processor")]] }) }
        Line { option: ({ kind: "do", key: "remove", name: qsTr("%1 on this device").arg(Thorough.size), note: qsTr("What was read stays in your notebooks."), label: qsTr("Delete") }) }
    }

    Row {
        anchors.right: parent.right; spacing: 4
        Button {
            objectName: "less"; main: false
            label: sheet.state_ === "away" ? qsTr("Not now") : sheet.waits ? qsTr("Pause") : sheet.state_ === "paused" ? qsTr("Delete") : sheet.state_ === "reads" ? qsTr("Stop") : ""
            visible: label !== ""
            onClicked: {
                if (sheet.waits) Thorough.pause()
                else {
                    if (sheet.state_ === "paused") Thorough.remove()
                    else if (sheet.state_ === "reads") Thorough.stop()
                    Talk.close()
                }
            }
        }
        Button {
            objectName: "more"; available: sheet.state_ !== "away" || sheet.fits
            label: sheet.state_ === "away" ? qsTr("Download") : sheet.state_ === "paused" && !sheet.waits ? qsTr("Go on") : sheet.state_ === "here" ? qsTr("Close") : qsTr("Back to writing")
            main: sheet.state_ !== "here"
            onClicked: { if (sheet.state_ === "away" || (sheet.state_ === "paused" && !sheet.waits)) Thorough.fetch(); else Talk.close() }
        }
    }
}
