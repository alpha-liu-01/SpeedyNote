import QtQuick
import SpeedyNote 1.0

// The marks of a notebook, as small dots that overlap a little
Row {
    id: dots
    property var marks: []
    property int size: 11
    spacing: -3
    Repeater {
        model: dots.marks
        Rectangle { required property int modelData; width: dots.size; height: width; radius: width / 2; color: Theme.marks[modelData - 1]; border { width: 1; color: Theme.page } }
    }
}
