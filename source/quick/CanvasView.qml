// A canvas with what belongs on top of it: menus, questions, the button for a new
// page. Plain ones; the new UI brings its own (beta1).
import QtQuick
import SpeedyNote 1.0

CanvasItem {
    id: canvas

    readonly property bool menuOpen: menu.visible
    readonly property bool questionOpen: question.visible

    component Choice: Rectangle {
        id: choice
        property alias text: label.text
        property bool dark: false
        signal chosen()
        implicitWidth: label.implicitWidth + 32
        implicitHeight: 40
        radius: 6
        color: tap.pressed || hover.hovered ? (dark ? "#4a4f55" : "#dfe3e7") : "transparent"
        opacity: enabled ? 1 : 0.45
        Text {
            id: label
            anchors { left: parent.left; leftMargin: 16; verticalCenter: parent.verticalCenter }
            color: choice.dark ? "#fcfcfc" : "#232629"
            font.pixelSize: 15
        }
        HoverHandler { id: hover }
        TapHandler { id: tap; onTapped: choice.chosen() }
    }

    onMenuRequested: (entries, at, dark) => menu.open(entries, at, dark)
    onTextRequested: (title, label) => question.open(title, label)
    onPressed: menu.close()

    // ----- New page -----
    Rectangle {
        objectName: "addPage"
        visible: canvas.addPagePlace.width > 0
        x: canvas.addPagePlace.x
        y: canvas.addPagePlace.y
        width: canvas.addPagePlace.width
        height: canvas.addPagePlace.height
        radius: width / 2
        color: canvas.addPageDark ? (add.pressed ? "#5a6067" : "#3b4045") : (add.pressed ? "#d0d5da" : "#f7f8f9")
        border.color: canvas.addPageDark ? "#5a6067" : "#c8ccd0"
        Rectangle { anchors.centerIn: parent; width: 16; height: 2; color: canvas.addPageDark ? "white" : "#232629" }
        Rectangle { anchors.centerIn: parent; width: 2; height: 16; color: canvas.addPageDark ? "white" : "#232629" }
        TapHandler { id: add; onTapped: canvas.addPage() }
    }

    // ----- Menus -----
    Rectangle {
        id: menu
        objectName: "menu"
        property bool dark: false
        property bool solid: true

        function open(entries, at, dark) {
            menu.dark = dark
            rows.model = entries
            x = Math.max(0, Math.min(at.x, canvas.width - width))
            y = Math.max(0, Math.min(at.y, canvas.height - height))
            visible = true
        }
        function close() {
            if (visible) choose(-1)
        }
        function choose(index) {
            visible = false
            canvas.chooseFromMenu(index)
        }

        visible: false
        z: 10
        width: list.implicitWidth + 12
        height: list.implicitHeight + 12
        radius: 10
        color: dark ? "#31363b" : "#fcfcfc"
        border.color: dark ? "#5a6067" : "#c8ccd0"
        Column {
            id: list
            x: 6; y: 6
            Repeater {
                id: rows
                Loader {
                    id: row
                    required property int index
                    required property var modelData
                    width: Math.max(180, item ? item.implicitWidth : 0)
                    sourceComponent: modelData.text === "" ? line : entry
                    Component {
                        id: line
                        Item {
                            implicitHeight: 9
                            Rectangle { y: 4; width: parent.width; height: 1; color: menu.dark ? "#5a6067" : "#dfe3e7" }
                        }
                    }
                    Component {
                        id: entry
                        Choice {
                            objectName: "entry" + row.index
                            text: row.modelData.text
                            dark: menu.dark
                            enabled: row.modelData.enabled
                            onChosen: menu.choose(row.index)
                        }
                    }
                }
            }
        }
    }

    // ----- Questions -----
    Rectangle {
        id: question
        objectName: "question"
        property bool solid: true

        function open(title, label) {
            heading.text = title
            what.text = label
            field.text = ""
            visible = true
            field.forceActiveFocus()
        }
        function answer(text) {
            visible = false
            canvas.forceActiveFocus()
            canvas.answerText(text)
        }

        visible: false
        z: 11
        anchors.fill: parent
        color: "#60000000"
        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width - 32, 420)
            height: form.implicitHeight + 40
            radius: 12
            color: "#fcfcfc"
            Column {
                id: form
                x: 20; y: 20
                width: parent.width - 40
                spacing: 12
                Text { id: heading; font.pixelSize: 18; font.weight: Font.DemiBold; color: "#232629" }
                Text { id: what; width: parent.width; wrapMode: Text.Wrap; font.pixelSize: 14; color: "#4d5358" }
                Rectangle {
                    width: parent.width; height: 40; radius: 6
                    color: "white"; border.color: "#3daee9"
                    TextInput {
                        id: field
                        objectName: "answer"
                        anchors { fill: parent; leftMargin: 10; rightMargin: 10 }
                        verticalAlignment: TextInput.AlignVCenter
                        font.pixelSize: 15; color: "#232629"
                        clip: true; selectByMouse: true
                        onAccepted: question.answer(text)
                        Keys.onEscapePressed: question.answer("")
                    }
                }
                Row {
                    anchors.right: parent.right
                    spacing: 8
                    Choice { text: qsTranslate("QPlatformTheme", "Cancel"); onChosen: question.answer("") }
                    Choice { text: qsTranslate("QPlatformTheme", "OK"); onChosen: question.answer(field.text) }
                }
            }
        }
    }
}
