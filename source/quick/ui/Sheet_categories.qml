import QtQuick
import SpeedyNote 1.0

// Opened from the sidebar to filter, or from the marks sheet to classify a selection.
Item {
    id: sheet
    property var values: ({})
    readonly property bool editing: !!values.paths
    readonly property bool fills: true
    readonly property int wide: 440
    implicitHeight: 56 + Math.max(144, Math.min(list.contentHeight, 480))
    Label { width: parent.width; elide: Text.ElideRight; text: qsTr("Categories"); size: Theme.large; weight: Theme.strong }
    ListView {
        id: list
        objectName: "categories"
        x: -8; y: 44; width: parent.width + 16; height: Math.max(0, parent.height - y)
        clip: true; boundsBehavior: Flickable.StopAtBounds
        model: Library.categories
        PenScroll { scroller: list }
        header: Column {
            width: list.width
            PlaceLine {
                visible: sheet.editing; objectName: "newCategory"; width: list.width
                icon: "add"; name: qsTr("New category")
                onPicked: { const paths = sheet.values.paths; Talk.close(); Shelf.newCategory(paths) }
            }
            PlaceLine {
                visible: sheet.editing; objectName: "clearCategory"; width: list.width
                icon: "close"; name: qsTr("No category")
                on: sheet.editing && !sheet.values.current.mixed && !sheet.values.current.category
                onPicked: { const paths = sheet.values.paths; Talk.close(); Shelf.setCategory(paths, "") }
            }
        }
        delegate: PlaceLine {
            required property var modelData
            objectName: modelData.id; width: list.width
            icon: "folder"; name: modelData.name; count: modelData.count
            on: sheet.editing ? sheet.values.current.category === name : Library.place === modelData.id
            onPicked: {
                const paths = sheet.values.paths, choice = modelData
                Talk.close()
                if (paths) Shelf.setCategory(paths, choice.name)
                else Library.place = choice.id
            }
        }
    }
}
