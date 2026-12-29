import QtQuick
import SpeedyNote 1.0

// What the app asks or shows in front of everything else. One can open over another; only the one on top can be used.
Item {
    id: host
    objectName: "sheets"
    property var frames: []             // the first one opened first
    Component { id: frame; SheetFrame {} }
    Connections {
        target: Talk
        function onSheetOpened(number, values) {
            host.frames = host.frames.concat([frame.createObject(host, { number: number, values: values, z: number })])
        }
        function onSheetClosed(number) {
            const it = host.frames.find(f => f.number === number)
            host.frames = host.frames.filter(f => f !== it)
            if (it) it.leave()
        }
    }
}
