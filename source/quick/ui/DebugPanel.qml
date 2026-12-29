import QtQuick
import SpeedyNote 1.0

// F12: what the canvas does, and with F10 how fast. Like everything in the window it is drawn with the canvas, so while
// something is measured it is looked at only once a second.
Rectangle {
    id: panel
    objectName: "debug"
    property point at: Qt.point(10, 10)
    x: Math.max(0, Math.min(parent.width - width, at.x)); y: Math.max(0, Math.min(parent.height - height, at.y))
    width: Math.min(parent.width, words.implicitWidth + 20); height: words.implicitHeight + 20
    radius: 6; color: "#c0000000"
    Text { id: words; x: 10; y: 10; width: panel.parent.width - 20; wrapMode: Text.Wrap; textFormat: Text.PlainText; color: "#f0f0f0"; font { family: "monospace"; pixelSize: 12 } text: App.debugText() }
    Timer { running: panel.visible; repeat: true; interval: App.measures ? 1000 : 200; onTriggered: words.text = App.debugText() }
    DragHandler { property point from; target: null; onActiveChanged: if (active) from = Qt.point(panel.x, panel.y); onActiveTranslationChanged: if (active) panel.at = Qt.point(from.x + activeTranslation.x, from.y + activeTranslation.y) }
}
