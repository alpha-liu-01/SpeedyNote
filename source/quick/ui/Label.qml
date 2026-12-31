import QtQuick
import SpeedyNote 1.0

// All text. `size` and `weight`, never `font`: some systems have a family of its own for each weight and for large text.
Text {
    id: label
    property int size: Theme.normal
    property int weight: Font.Normal
    color: Theme.text
    textFormat: Text.PlainText          // names and links come from other people's notebooks, too
    font: { Theme.number; return Theme.font(label.size, label.weight) }
}
