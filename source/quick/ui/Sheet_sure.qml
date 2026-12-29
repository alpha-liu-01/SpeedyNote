import QtQuick
import SpeedyNote 1.0

// Before something in the settings that is hard to take back: title, text, label, danger, and what
Column {
    id: sheet
    property var values: ({})
    spacing: 12
    Label { width: parent.width; wrapMode: Text.Wrap; text: sheet.values.title || ""; size: Theme.large; weight: Theme.strong }
    Label { width: parent.width; wrapMode: Text.Wrap; text: sheet.values.text || ""; color: Theme.dim }
    Flow {
        width: parent.width; spacing: Theme.gap; layoutDirection: Qt.RightToLeft; topPadding: 4
        Button {
            objectName: "ok"; label: sheet.values.label || ""; main: !sheet.values.danger; ink: main ? Theme.accentInk : Theme.danger
            onClicked: { const what = sheet.values.what; Talk.close(); if (what === "clear") Options.clearHistory(); else Options.resetShortcuts() }
        }
        Button { objectName: "cancel"; main: false; label: qsTranslate("QPlatformTheme", "Cancel"); onClicked: Talk.close() }
    }
}
