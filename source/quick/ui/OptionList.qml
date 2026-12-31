import QtQuick
import SpeedyNote 1.0

// One page of settings, or what was found on several. Only the rows that are seen are made: there are a hundred shortcuts.
ListView {
    id: view
    objectName: "options"
    property var pages: []
    property bool headed: false         // with the name of each page
    readonly property real most: 720
    readonly property real wide: Math.min(width - 32, most)
    readonly property real edge: Math.max(16, (width - wide) / 2)
    property var choices: row => row.choices
    signal asked(var option, Item from)
    // One more in each frame, from the top, while it opens: all at once would hold up a slow device
    property int made: 1
    FrameAnimation { running: view.made < view.count; onTriggered: view.made = view.made > view.height / 56 ? 100000 : view.made + 1 }
    clip: true; boundsBehavior: Flickable.StopAtBounds
    cacheBuffer: 400
    footer: Item { width: 1; height: 40 + Form.insetBottom + Form.keyboard }
    model: {
        const all = []
        for (const page of pages) {
            if (headed) all.push({ page: page.name })
            for (const group of page.groups) {
                all.push({ group: group.name })
                // `tail`: only rows follow that are there while this one is on
                group.rows.forEach((row, i) => {
                    const rest = group.rows.slice(i + 1), needs = rest.length > 0 ? rest[0].needs : undefined
                    all.push({ option: row, first: i === 0, last: rest.length === 0, tail: needs && rest.every(r => r.needs === needs) ? needs : "" })
                })
            }
        }
        return all
    }
    delegate: Loader {
        id: line
        required property var modelData
        required property int index
        width: view.width; height: item ? item.implicitHeight : 56  // not its height: the Loader sets that one, and a row that grew later kept the old one
        active: index < view.made
        sourceComponent: modelData.option ? row : modelData.page ? page : group
        Component { id: page; Item { implicitHeight: name.height; Label { id: name; text: line.modelData.page; size: Theme.large; weight: Theme.strong; topPadding: 14; leftPadding: view.edge } } }
        Component { id: group; Item { implicitHeight: name.text === "" ? 10 : name.height; Label { id: name; text: line.modelData.group || ""; color: Theme.dim; size: Theme.small; weight: Theme.strong; topPadding: 14; bottomPadding: 8; leftPadding: view.edge + 4 } } }
        Component { id: row
            Item {
                id: part
                property bool more: line.modelData.tail !== "" && Options.value(line.modelData.tail) === true
                readonly property bool last: line.modelData.last || (line.modelData.tail !== "" && !more)
                Connections { target: Options; enabled: line.modelData.tail !== ""; function onChanged(key) { if (key === line.modelData.tail) part.more = Options.value(key) === true } }
                implicitHeight: option.height
                Item {                  // its part of a card around the whole group
                    x: view.edge; width: view.wide; height: parent.height; clip: true
                    Rectangle {
                        anchors { fill: parent; topMargin: line.modelData.first ? 0 : -30; bottomMargin: part.last ? 0 : -30 }
                        radius: Math.min(16, Theme.radius); color: Theme.surface; border { width: Theme.outlined ? 1 : 0; color: Theme.outline }
                    }
                }
                OptionRow { id: option; list: () => view.choices(option.option); x: view.edge; width: view.wide; option: line.modelData.option; first: line.modelData.first; onAsked: (o, from) => view.asked(o, from) }
            }
        }
    }
}
