import QtQuick
import SpeedyNote 1.0

// What an annotation has: notes, links and places, one below the other
Column {
    id: list
    property string of: ""              // a pinned one; empty: the one that is open
    property var card: ({})
    property bool live: false           // it can be changed here
    property int adding: -1             // a new note is written there
    property bool boxes: true           // behind links and places
    property int letters: Theme.normal
    property color ink: Theme.text
    readonly property var things: card.things || []
    signal opened()                     // a pinned one was tapped
    signal asked(int index, Item at)    // what can be done with it?
    function textOf(index) { const line = lines.itemAt(index); return line ? line.words : null }
    spacing: 6
    Repeater {
        id: lines
        model: Math.max(list.things.length, list.adding + 1)
        Item {
            id: line
            required property int index
            readonly property var thing: list.things[index] || ({ kind: "note", text: "", index: -1 })
            readonly property bool isNote: thing.kind === "note" && thing.gone !== true
            readonly property bool writes: list.live && Cards.writing === index
            readonly property bool asks: list.live && !App.readOnly && thing.index >= 0 && (list.things.length > 1 || !isNote)
            readonly property Item words: note
            objectName: "thing" + index
            width: list.width
            height: isNote ? Math.max(asks || list.live ? 44 : 0, note.y + note.implicitHeight + 2) : list.live ? 44 : 36
            function tapAt(p) {
                if (writes) return
                if (isNote) {
                    const at = Qt.point(p.x - note.x, p.y - note.y)
                    if (Cards.touch(list.of, thing.index, note, at)) return
                    if (list.live) Cards.write(index, note, at); else list.opened()
                } else if (thing.kind === "link" || thing.kind === "place") Cards.go(list.of, thing.index)
                else if (!list.live) list.opened()
            }
            Label { id: title; visible: line.isNote && !!line.thing.title; width: note.width; elide: Text.ElideRight; text: line.thing.title || ""; size: Theme.small; weight: Theme.strong; color: Theme.dim }
            NoteText {
                id: note
                objectName: "noteText"
                visible: line.isNote
                y: title.visible ? title.height + 2 : 2
                width: line.width - (line.asks ? 44 : 0); height: implicitHeight
                text: line.isNote ? line.thing.text : ""; size: list.letters; color: list.ink
            }
            Label { visible: line.isNote && list.live && !line.writes && note.text === ""; y: 8; text: qsTr("Nothing is in it yet"); color: Theme.dim }
            Rectangle {
                visible: !line.isNote
                width: Math.min(name.x + name.implicitWidth + 14, note.width); height: 36; anchors.verticalCenter: parent.verticalCenter
                radius: Theme.chipRadius; color: list.boxes ? Theme.sunken : "transparent"
                Icon { id: sign; x: list.boxes ? 10 : 0; anchors.verticalCenter: parent.verticalCenter; size: 18; name: line.thing.kind === "place" ? "paper" : line.thing.kind === "link" ? "link" : "info"; color: name.color }
                Label { id: name; x: sign.x + 26; width: Math.min(implicitWidth, note.width - x - (list.boxes ? 14 : 0)); anchors.verticalCenter: parent.verticalCenter; elide: Text.ElideRight; size: list.of === "" ? Theme.normal : list.letters
                    text: line.thing.kind === "note" ? qsTr("The file of this note is missing") : line.thing.text || ""; color: line.thing.gone || line.thing.kind === "other" ? Theme.dim : Theme.accentText }
            }
            Reach { width: note.width; anchors.fill: undefined; height: parent.height; visible: !line.writes; corner: 6
                available: !line.writes && line.thing.gone !== true && line.thing.kind !== "other"; says: line.isNote ? qsTr("Note: %1").arg(note.text) : name.text
                onPressed: line.isNote && list.live ? Cards.write(line.index, note, Qt.point(-1, -1)) : line.isNote ? list.opened() : line.tapAt(Qt.point(0, 0)) }
            TapHandler { enabled: !line.writes; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: point => line.tapAt(point.position) }
            IconButton { id: more; objectName: "thingMore"; visible: line.asks; icon: "more"; says: qsTr("More"); size: 44; tint: Theme.dim; x: line.width - 40; onClicked: list.asked(line.index, more) }
        }
    }
}
