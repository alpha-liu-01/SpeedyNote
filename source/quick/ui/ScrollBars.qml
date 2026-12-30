import QtQuick
import SpeedyNote 1.0

// Where the view is among the pages, on the side of the writing hand and below. They can be dragged, with a finger, too, while
// they are there. The pen writes through them. Marks: matches, bookmarks, notes, links.
Item {
    id: bars
    required property var pane
    required property var scroll        // ScrollModel
    property bool atRight: Form.side === "left"
    property real under: 0              // kept free below, for the pens of a phone
    property bool awake: false
    readonly property bool shown: pane.paged && (bars.scroll.stays || awake || along.busy || across.busy)
    function wake() { awake = true; sleep.restart() }
    Timer { id: sleep; interval: 1500; onTriggered: bars.awake = false }
    Connections { target: bars.scroll; function onMoved() { if (pane.paged) bars.wake() } }

    component Bar: Item {
        id: bar
        property bool letsPenThrough: true
        property bool upright: true
        property bool main: true
        property real at: 0             // 0 to 1
        property real part: 1           // of all that can be seen
        property var marks: []
        property var bands: []
        property bool atEnd: true       // its edge is the right or the lower one
        readonly property bool busy: drag.active || hover.hovered
        readonly property bool wide: busy
        readonly property real length: upright ? height : width
        readonly property real thick: wide ? 12 : 7
        readonly property real handle: Math.min(length, Math.max(44, length * part))
        readonly property real start: at * (length - handle)
        signal moved(real to)
        signal tapped(real at, bool byFinger)
        visible: opacity > 0; enabled: bars.shown && part < 0.999
        opacity: bars.shown && part < 0.999 ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.calm } }
        // Across it: from the edge, `size` wide
        function off(size) { return atEnd ? (upright ? width : height) - size - 3 : 3 }
        Rectangle {
            readonly property bool seen: bar.wide || bar.marks.length > 0 || bar.bands.length > 0
            x: bar.upright ? bar.off(bar.thick) : 0; y: bar.upright ? 0 : bar.off(bar.thick)
            width: bar.upright ? bar.thick : parent.width; height: bar.upright ? parent.height : bar.thick
            radius: bar.thick / 2; color: Theme.text; opacity: seen ? 0.12 : 0
        }
        Repeater {
            model: bar.bands
            Rectangle {
                required property var modelData
                readonly property real size: Math.max(2, (modelData.to - modelData.from) * bar.length - 2)
                x: bar.upright ? bar.off(3) + (bar.atEnd ? 3 : -3) : modelData.from * bar.length; y: bar.upright ? modelData.from * bar.length : bar.off(3) + (bar.atEnd ? 3 : -3)
                width: bar.upright ? 3 : size; height: bar.upright ? size : 3; radius: 1.5; color: Headings.colorOf(modelData.slot, Theme.dark)
            }
        }
        Rectangle {
            x: bar.upright ? bar.off(bar.thick) : bar.start; y: bar.upright ? bar.start : bar.off(bar.thick)
            width: bar.upright ? bar.thick : bar.handle; height: bar.upright ? bar.handle : bar.thick
            radius: bar.thick / 2; color: Theme.text; opacity: drag.active ? 0.7 : hover.hovered ? 0.55 : 0.38
        }
        Repeater {
            model: bar.marks
            Rectangle {
                required property var modelData
                readonly property real deep: modelData.now ? 5 : 3
                readonly property real size: bar.thick + (modelData.now ? 4 : 2)
                x: bar.upright ? bar.off(size) + 1 : modelData.at * bar.length - deep / 2; y: bar.upright ? modelData.at * bar.length - deep / 2 : bar.off(size) + 1
                width: bar.upright ? size : deep; height: bar.upright ? deep : size; radius: 1
                color: modelData.kind === "match" ? Theme.match : modelData.kind === "bookmark" ? Theme.accent : modelData.kind === "note" ? Theme.noteMark : Theme.dim
                border { width: modelData.now ? 1 : 0; color: Theme.text }
            }
        }
        HoverHandler { id: hover; acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad }
        TapHandler { acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: point => bar.tap(point.position, 6) }
        function tap(where, reach) {
            const pos = upright ? where.y : where.x
            if (pos < start || pos > start + handle) tapped(pos / length, reach / length)
        }
        Item {                          // what a finger or the mouse holds
            id: grip
            readonly property real side: 44
            objectName: "grip"
            x: bar.upright ? 0 : bar.start; y: bar.upright ? bar.start : 0
            width: bar.upright ? parent.width : bar.handle; height: bar.upright ? bar.handle : parent.height
            DragHandler {
                id: drag
                property real from: 0
                target: null; dragThreshold: 2; margin: 8
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad | PointerDevice.TouchScreen
                onActiveChanged: { if (active) from = bar.at; else bars.wake() }
                onActiveTranslationChanged: if (active) bar.moved(from + (bar.upright ? activeTranslation.y : activeTranslation.x) / Math.max(1, bar.length - bar.handle))
            }
        }
        Surface {                       // which page, next to the finger
            visible: bar.main && drag.active; deep: true
            width: number.width + 32; height: 48; radius: Theme.trayRadius
            x: bar.upright ? (bar.atEnd ? -width - 14 : bar.width + 14) : Math.max(0, Math.min(bar.width - width, bar.start + (bar.handle - width) / 2))
            y: bar.upright ? Math.max(0, Math.min(bar.height - height, bar.start + (bar.handle - height) / 2)) : -height - 14
            Label { id: number; anchors.centerIn: parent; text: bars.pane.pageNumber + " / " + bars.pane.pageCount; size: Theme.large; weight: Theme.marked }
        }
    }
    Bar {
        id: along
        objectName: "scrollAlong"
        upright: bars.scroll.down; atEnd: bars.scroll.down ? bars.atRight : true
        x: bars.scroll.down && bars.atRight ? parent.width - width : 0; y: bars.scroll.down ? 6 : parent.height - bars.under - height
        width: bars.scroll.down ? 28 : parent.width; height: bars.scroll.down ? parent.height - 12 - bars.under - (bars.scroll.acrossPart < 0.999 ? 14 : 0) : 28
        at: bars.scroll.along; part: bars.scroll.alongPart; marks: bars.scroll.marks; bands: bars.scroll.bands
        onLengthChanged: bars.scroll.length = length
        onMoved: to => bars.scroll.goAlong(to)
        onTapped: (at, reach) => bars.scroll.tapped(at, reach)
    }
    Bar {
        id: across
        objectName: "scrollAcross"
        main: false
        upright: !bars.scroll.down; atEnd: bars.scroll.down ? true : bars.atRight
        x: bars.scroll.down ? 6 : bars.atRight ? parent.width - width : 0; y: bars.scroll.down ? parent.height - bars.under - height : 6
        width: bars.scroll.down ? parent.width - 26 : 28; height: bars.scroll.down ? 28 : parent.height - 26 - bars.under
        at: bars.scroll.across; part: bars.scroll.acrossPart
        onMoved: to => bars.scroll.goAcross(to)
        onTapped: (at, reach) => bars.scroll.goAcross(at)
    }
}
