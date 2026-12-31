import QtQuick
import SpeedyNote 1.0

// Changes apply immediately to the original selection even if a filter stops showing it.
Column {
    id: sheet
    property var values: ({})
    readonly property var paths: values.paths || []
    property var current: ({})
    onPathsChanged: current = Library.classificationOf(paths)
    Connections {
        target: Library
        function onPlacesChanged() { sheet.current = Library.classificationOf(sheet.paths) }
    }
    readonly property int wide: 420
    spacing: 8
    Label { width: parent.width; wrapMode: Text.Wrap; text: qsTr("Category"); size: Theme.large; weight: Theme.strong }
    PlaceLine {
        objectName: "category"
        width: parent.width
        icon: "folder"
        name: sheet.current.mixed ? qsTr("Multiple categories") : sheet.current.category || qsTr("No category")
        more: true
        function choose() {
            if (Library.hasCategories) Talk.open("categories", { paths: sheet.paths, current: sheet.current })
            else Shelf.newCategory(sheet.paths)
        }
        onPicked: choose()
        onToggled: choose()
    }
    Label { width: parent.width; wrapMode: Text.Wrap; text: sheet.current.rating < 0 ? qsTr("Multiple ratings") : qsTr("Rating"); size: Theme.large; weight: Theme.strong }
    Row {
        id: stars
        readonly property int step: Math.min(48, Math.floor(sheet.width / 6))
        anchors.horizontalCenter: parent.horizontalCenter
        Repeater {
            model: 5
            IconButton {
                required property int index
                objectName: "rate" + (index + 1)
                icon: "star"; size: stars.step
                on: index < sheet.current.rating
                says: qsTr("%n star(s)", "", index + 1)
                onClicked: Shelf.setRating(sheet.paths, index + 1)
            }
        }
        IconButton {
            objectName: "clearRating"; icon: "close"; size: stars.step
            available: sheet.current.rating !== 0; says: qsTr("Clear rating")
            onClicked: Shelf.setRating(sheet.paths, 0)
        }
    }
    Label { width: parent.width; wrapMode: Text.Wrap; text: qsTr("Colour marks"); size: Theme.large; weight: Theme.strong }
    MarkRow { anchors.horizontalCenter: parent.horizontalCenter; size: Math.min(46, sheet.width / 7); paths: sheet.paths }
    Button { objectName: "done"; anchors.right: parent.right; label: qsTr("Done"); onClicked: Talk.close() }
}
