import QtQuick
import SpeedyNote 1.0

// A button with a formula on it
Item {
    id: button
    property string shows
    property string says
    property bool on: false
    property int size: Theme.target
    signal clicked()
    width: size; height: size
    Back { anchors { fill: parent; margins: 3 } radius: Math.min(Theme.buttonRadius, height / 2); on: button.on; pressed: tap.pressed; hovered: hover.hovered }
    FormulaPicture { anchors.centerIn: parent; width: Math.min(implicitWidth, button.size - 8); height: Math.min(implicitHeight, button.size - 8); latex: button.shows; size: 18; color: button.on ? Theme.chosenInk : Theme.text }
    Reach { says: button.says; on: button.on; onPressed: button.clicked() }
    HoverHandler { id: hover }
    TapHandler { id: tap; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: button.clicked() }
}
