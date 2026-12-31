import QtQuick
import SpeedyNote 1.0

// Something that has to be done before anything else, and how far it is
Column {
    property var values: ({})
    spacing: 14
    Label { width: parent.width; wrapMode: Text.Wrap; text: Talk.work.text || ""; size: Theme.large; weight: Theme.strong }
    Progress { width: parent.width; part: Talk.work.part === undefined ? -1 : Talk.work.part }
    Button { visible: !values.stays; anchors.right: parent.right; main: false; label: qsTranslate("QPlatformTheme", "Cancel"); onClicked: Talk.close() }
}
