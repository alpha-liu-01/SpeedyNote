import QtQuick
import SpeedyNote 1.0

// Every setting: where it is, its words, and what changes it. The values are in Options, by key.
//
// kind: switch, few (next to each other), one (from a list), slider, colors, do (a button), go (leads somewhere), say
// (only words), key (a shortcut), or a part of its own.  needs: only there while that one is on.
// words: found by these, too.
QtObject {
    id: all
    readonly property var kept: ({})
    /// Of a row that has a list. Languages are read from files, so only when somebody looks.
    function choices(row) {
        if (row.key !== "app/language") return row.choices || []
        if (!kept.languages) kept.languages = Options.languages()
        return kept.languages
    }
    // What the pages depend on, each by itself: these only change with their value. Asked for in `pages`, every signal
    // would make all rows anew, also those of a list that a finger is just moving (handwriting is read meanwhile).
    readonly property bool thorough: Thorough.possible
    readonly property int others: Library.others
    readonly property string roots: Shelf.roots.map(r => r.shown).join("\n")
    readonly property string handFonts: JSON.stringify(Words.handFonts)
    readonly property bool gpuGivenUp: Options.gpuGivenUp
    readonly property string drawing: Options.drawing
    readonly property var pages: [
        { id: "pen", icon: "pen", name: qsTr("Pen and touch"), about: qsTr("Hand, eraser, fingers, mouse"), groups: [
            { name: qsTr("Pen"), rows: [
                { kind: "few", key: "ui/hand", name: qsTr("I write with"), note: qsTr("Pens and pages stand on the other side."), choices: [["left", qsTr("Left hand")], ["right", qsTr("Right hand")]] },
                { kind: "switch", key: "pen/softStart", name: qsTr("Soft start"), note: qsTr("Every line begins thin and gets its width within a few pixels."), words: "pressure taper" },
                { kind: "switch", key: "pen/holdMakesShapes", name: qsTr("Hold still to make a shape"), note: qsTr("Draw a line, a circle, a box or an arrow, and keep the pen where it is for a moment."), words: "rectangle ellipse triangle polygon straight" },
                { kind: "few", key: "tools/eraserUndoGrouping", name: qsTr("Undo after erasing strokes"), choices: [[0, qsTr("All at once")], [1, qsTr("One by one")]] },
                { kind: "switch", key: "ui/trayFolds", name: qsTr("The tray gets small while writing"), words: "toolbar" } ] },
            { name: qsTr("Fingers"), rows: [
                { kind: "few", key: "touchGestureMode", name: qsTr("Fingers can"), choices: [[2, qsTr("Move, zoom")], [1, qsTr("Up, down")], [0, qsTr("Nothing")]], words: "touch gestures pinch" },
                { kind: "switch", key: "touch/fingerDraws", name: qsTr("Write with one finger"), note: qsTr("Two fingers move the page. When a pen comes near, one finger moves it again."), words: "draw touch" },
                { kind: "switch", key: "palmRejection/enabled", name: qsTr("Ignore the palm"), note: qsTr("Fingers do nothing while the pen is near."), words: "palm rejection touch" },
                { kind: "slider", key: "palmRejection/delayMs", name: qsTr("And for this long afterwards"), from: 0, to: 2000, step: 100, unit: "ms", needs: "palmRejection/enabled", words: "palm delay" } ] },
            { name: qsTr("Mouse"), rows: [
                { kind: "slider", key: "tools/wheelScrollSpeed", name: qsTr("Speed of the wheel"), from: 10, to: 200, step: 10, unit: "px", words: "scroll" },
                { kind: "switch", key: "tools/panOutsidePages", name: qsTr("Drag next to the page to move it"), note: qsTr("Works with a pen too."), words: "pan empty space" } ] } ] },
        { id: "look", icon: "look", name: qsTr("Appearance"), about: qsTr("Style, dark mode, layout"), groups: [
            { name: qsTr("Style"), rows: [
                { kind: "styles", key: "theme/style", words: "style theme look adwaita winui material plasma breeze" },
                { kind: "go", key: "own", name: qsTr("Your fonts and styles"), note: qsTr("Add some, or remove them again."), words: "add import install font style theme ttf otf zip" },
                { kind: "few", key: "theme/look", name: qsTr("Light or dark"), choices: [["system", qsTr("System")], ["light", qsTr("Light")], ["dark", qsTr("Dark")]], words: "mode theme" },
                { kind: "few", key: "useCustomAccentColor", name: qsTr("Accent colour"), choices: [[false, qsTr("The system's")], [true, qsTr("My own")]], words: "color" },
                { kind: "colors", key: "customAccentColor", name: qsTr("My own"), needs: "useCustomAccentColor", choices: ["#3584e4", "#21a0a0", "#3a944a", "#c88800", "#ed5b00", "#e62d42", "#d56199", "#9141ac"], words: "accent color" },
                { kind: "few", key: "theme/controlSize", name: qsTr("Size of buttons"), choices: [["auto", qsTr("Automatic")], ["touch", qsTr("For fingers")], ["dense", qsTr("For a mouse")]], words: "touch dense compact" } ] },
            { name: qsTr("While writing"), rows: [
                { kind: "layouts", key: "ui/layout", words: "layout tray tabs pens toolbar edge" },
                { kind: "go", key: "tray", name: qsTr("Tools in the tray"), words: "toolbar order hide" },
                { kind: "switch", key: "text/onLines", name: qsTr("Text stands on the lines of the paper"), note: qsTr("It also moves from one to the next."), words: "snap grid align text box" },
                { kind: "switch", key: "app/scrollBars", name: qsTr("Scroll bars are always there"), note: qsTr("Otherwise only while the page moves."), words: "scrollbar pin" }  ]
                .concat(App.canKeepAwake ? [ { kind: "switch", key: "ui/keepAwake", name: qsTr("The screen stays on"), note: qsTr("Until a notebook hasn't been touched for 5 minutes."), words: "awake sleep dark timeout" } ] : []) },
            { name: qsTr("PDFs"), rows: [
                { kind: "switch", key: "display/pdfDarkMode", name: qsTr("Darken PDF pages in dark mode"), words: "invert" },
                { kind: "switch", key: "display/skipImageMasking", name: qsTr("Pictures in them too"), needs: "display/pdfDarkMode", words: "invert images pdf" } ] } ] },
        { id: "language", icon: "language", name: qsTr("Language"), about: qsTr("Of the app, and of the handwriting"), groups: [
            { name: "", rows: [
                { kind: "one", key: "app/language", name: qsTr("Language of the app"), note: qsTr("After the next start."), words: "language system english translation" } ] },
            { name: qsTr("Handwriting"), rows: [
                { kind: "switch", key: "handwriting/byItself", name: qsTr("Read handwriting by itself"), note: qsTr("The search finds what you wrote, and words can be selected. Nothing leaves this device."), words: "ocr recognition text automatic" },
                { kind: "go", key: "reading", name: qsTr("Languages of the handwriting"), note: qsTr("English, Chinese, Japanese and many others need nothing."), words: "ocr recognition language korean russian greek" } ]
                .concat(thorough ? [ { kind: "go", key: "thorough", name: qsTr("Read thoroughly"), note: qsTr("Reads formulas, and writing that the quick way gets wrong."), words: "ocr recognition math formula latex large model download" } ] : [])
                .concat(handFonts !== "[]" ? [ { kind: "one", key: "handwriting/font", name: qsTr("Letters that look written"), note: qsTr("What handwriting becomes with \"Make text\"."), choices: JSON.parse(handFonts), words: "font handwriting caveat" } ] : []) } ] },
        { id: "paper", icon: "paper", name: qsTr("New notebooks"), about: qsTr("Page size, lines, colours"), groups: [
            { name: "", rows: [
                { kind: "paper", words: "page background" } ] },
            { name: qsTr("Paper"), rows: [
                { kind: "one", key: "paper/size", name: qsTr("Page size"), choices: [["1123x1587", "A3"], ["945x1334", "B4"], ["794x1123", "A4"], ["665x945", "B5"], ["559x794", "A5"], ["816x1056", "US Letter"], ["816x1344", "US Legal"], ["1056x1632", "US Tabloid"]] },
                { kind: "few", key: "background/type", name: qsTr("On it"), choices: [[0, qsTr("Nothing")], [4, qsTr("Lines")], [3, qsTr("Grid")]], words: "background style" },
                { kind: "slider", key: "paper/spacing", name: qsTr("Distance between them"), from: 16, to: 64, step: 4, unit: "px", words: "line grid spacing density" },
                { kind: "colors", key: "paper/color", raw: "background/color", name: qsTr("Paper"), choices: ["", "#ffffff", "#fdf8ea", "#eef4ea", "#2b2d31"], words: "background color" },
                { kind: "colors", key: "paper/lines", raw: "background/gridColor", name: qsTr("Lines"), choices: ["", "#c8c8c8", "#c8d3e0", "#d9d2c3", "#e3b7b7"], words: "grid color" } ] } ] },
        { id: "books", icon: "notebook", name: qsTr("Notebooks"), about: qsTr("Folders, saving, storage"), groups: [
            { name: qsTr("Notes folder"), rows: (Shelf.hasFiles ? [
                { kind: "go", key: "roots", name: qsTr("Where notebooks are"), note: roots, words: "folder path location documents" },
                { kind: "switch", key: "notes/copyPdfs", name: qsTr("Copy PDFs next to the notebook"), note: qsTr("As soon as you write on one. Those in Downloads are always copied."), words: "pdf" } ] : [])
                .concat(others > 0 ? [ { kind: "do", key: "oldPlaces", name: qsTr("Notebooks in other places"), note: qsTr("%n notebook(s)", "", others), label: qsTr("Move them"), words: "1.x update" } ] : []) },
            { name: qsTr("Saving"), rows: [
                { kind: "switch", key: "autosave/on", name: qsTr("Save automatically"), note: qsTr("Otherwise only when you do it, and closing a notebook asks.") } ] },
            { name: qsTr("Start"), rows: [
                { kind: "few", key: "ui/restoreTabs", name: qsTr("SpeedyNote begins with"), choices: [[true, qsTr("What was open")], [false, qsTr("All notebooks")]], words: "launcher restore tabs session" } ] },
            { name: qsTr("Storage"), rows: [
                { kind: "storage", words: "space history cache size" },
                { kind: "do", key: "clear", name: qsTr("Earlier versions"), note: qsTr("Kept on this device for a month."), label: qsTr("Clear"), words: "history" } ] } ].filter(g => g.rows.length > 0) },
        { id: "keys", icon: "keyboard", name: qsTr("Keyboard"), about: qsTr("Shortcuts: press, hold or switch"), groups:
            Options.shortcutGroups().map(g => ({ name: g.name, rows: g.rows.map(id => ({ kind: "key", key: id, name: Options.shortcut(id).name, words: "shortcut key" })) }))
            .concat([{ name: "", rows: [ { kind: "do", key: "resetKeys", name: qsTr("All shortcuts"), label: qsTr("Reset"), words: "default" } ] }]) },
        { id: "about", icon: "info", name: qsTr("About"), about: qsTr("Version, drawing, help"), groups: [
            { name: "", rows: [ { kind: "about", words: "version" } ] },
            { name: qsTr("Drawing"), rows: [
                { kind: "few", key: "display/canvasRenderer", name: qsTr("Draw pages with"), note: (drawing === "" ? "" : qsTr("In use now: %1.").arg(drawing) + " ") + qsTr("A change works after the next start."), choices: [["auto", qsTr("Automatic")], ["gpu", "GPU"], ["cpu", "CPU"]], words: "graphics renderer performance" },
                { kind: "few", key: "display/canvasFrameRate", name: qsTr("Times per screen refresh"), note: qsTr("Twice follows the pen more closely, and uses more power."), choices: [["auto", qsTr("Automatic")], ["once", qsTr("Once")], ["twice", qsTr("Twice")]], words: "gpu lag latency fps" } ]
                .concat(gpuGivenUp ? [ { kind: "do", key: "gpu", name: qsTr("The GPU isn't used after a crash"), label: qsTr("Try again"), words: "gpu crash" } ] : []) },
            { name: qsTr("Help"), rows: (Options.showsFolders ? [ { kind: "go", key: "config", name: qsTr("Folder with the settings"), words: "config" } ] : []).concat([
                { kind: "go", key: "web", name: qsTr("Questions and problems"), says: "GitHub", words: "bug issue" },
                { kind: "go", key: "licences", name: qsTr("Licences"), words: "license" } ]) } ] }
    ]
    function page(id) { return pages.find(p => p.id === id) }
    /// Pages with only what fits the text
    function found(text) {
        const parts = text.trim().toLowerCase().split(/\s+/)
        const fits = (r, p, g) => { const said = [r.name, r.note, r.words, g.name, p.name, r.kind === "key" ? Options.shortcut(r.key).keys.join(" ") : ""].join(" ").toLowerCase(); return parts.every(t => said.indexOf(t) >= 0) }
        return pages.map(p => ({ id: p.id, name: p.name, groups: p.groups.map(g => ({ name: g.name, rows: g.rows.filter(r => fits(r, p, g)) })).filter(g => g.rows.length > 0) })).filter(p => p.groups.length > 0)
    }
}
