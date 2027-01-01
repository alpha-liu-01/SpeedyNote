import QtQuick
import SpeedyNote 1.0

// While text is written: how it looks. Right above the keyboard on the screen, or at the text where there is room.
Item {
    id: root
    property real topLimit: 12          // what is above lies on the page
    property real leftLimit: 0
    property real rightLimit: 0
    readonly property bool docked: Form.keyboard > 0 || Form.narrow
    readonly property bool compact: width - leftLimit - rightLimit < 640
    readonly property real floor: height - Form.insetBottom - Form.keyboard
    readonly property var look: Words.look
    readonly property int size: compact ? Math.max(44, Math.min(Theme.target, Math.floor((width - 8) / 8))) : Theme.target
    readonly property string panel: Words.on ? App.panel : ""
    readonly property bool inFormula: look.formula === true
    onInFormulaChanged: if (!inFormula && App.panel.startsWith("signs")) App.panel = ""
    Binding { target: Words; property: "upper"; value: Math.min(root.topLimit + (root.docked ? 0 : root.size + 18), root.lower - 90) }
    Binding { target: Words; property: "lower"; value: root.lower }
    readonly property real lower: docked ? floor - size - 6 - (look.formula ? Math.max(64, preview.height) + 16 : 0) : floor
    function open(name, button) {
        menuAt = button.mapToItem(root, 0, 0).x
        App.panel = App.panel === name ? "" : name
    }
    property real menuAt: 0
    property rect card                  // that a note is written in
    readonly property bool upwards: docked || bar.y > height / 2
    readonly property real menuRoom: upwards ? bar.y - Form.insetTop - 16 : floor - bar.y - bar.height - 16
    function menuX(w) { return Math.max(leftLimit + 8, Math.min(width - rightLimit - w - 8, menuAt)) }
    function menuY(h) { return upwards ? bar.y - h - 8 : bar.y + bar.height + 8 }

    Surface {
        id: bar
        objectName: "textBar"
        visible: Words.on
        radius: root.docked ? 0 : Theme.trayRadius
        deep: !root.docked
        readonly property rect at: Words.note ? root.card : Words.box
        readonly property real above: at.y - height - 14
        readonly property real under: at.y + at.height + 14
        width: root.docked ? root.width + 2 : (root.look.formula ? signs.width : row.width) + 12
        height: root.size + 6 + (root.docked && Form.keyboard === 0 ? Form.insetBottom + 1 : 0)
        x: root.docked ? -1 : Math.max(root.leftLimit + 12, Math.min(root.width - root.rightLimit - width - 12, at.x))
        y: root.docked ? root.floor - root.size - 6
         : above >= root.topLimit ? Math.min(above, root.floor - height - 12)
         : under + height + 12 <= root.floor ? Math.max(root.topLimit, under) : root.topLimit
        Row {
            id: row
            y: 3
            x: root.docked ? (bar.width - width) / 2 : 6
            visible: !root.look.formula
            component Tool: IconButton { size: root.size }
            component Gap: Line { visible: !root.compact && !Words.plain; anchors.verticalCenter: parent.verticalCenter }
            Label { visible: Words.plain; anchors.verticalCenter: parent.verticalCenter; leftPadding: 10; rightPadding: 10; text: qsTr("Markdown"); color: Theme.dim; size: Theme.small }
            Tool { id: style; objectName: "textStyle"; visible: !Words.plain; icon: "text-style"; says: qsTr("Style"); on: root.look.heading > 0; onClicked: root.open("textStyle", style) }
            Gap {}
            Tool { objectName: "textBold"; visible: !Words.plain; icon: "bold"; says: qsTr("Bold"); on: root.look.bold; onClicked: Words.run("text.bold") }
            Tool { objectName: "textItalic"; visible: !Words.plain && !root.compact; icon: "italic"; says: qsTr("Italic"); on: root.look.italic; onClicked: Words.run("text.italic") }
            Tool { objectName: "textUnderline"; visible: !Words.note && !Words.plain && !root.compact; icon: "underline"; says: qsTr("Underlined"); on: root.look.underline; onClicked: Words.run("text.underline") }
            Tool { objectName: "textStrike"; visible: !Words.plain && !root.compact; icon: "strike"; says: qsTr("Struck through"); on: root.look.strike; onClicked: Words.run("text.strike") }
            Tool {
                id: color
                objectName: "textColor"; visible: !Words.note && !Words.plain; icon: "text-color"; says: qsTr("Colour"); onClicked: root.open("textColor", color)
                Rectangle { anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 7 } width: 18; height: 3; radius: 1.5; color: root.look.color || Theme.text }
            }
            Gap {}
            Tool { id: list; objectName: "textList"; visible: !Words.plain; icon: root.look.list || "points"; says: qsTr("List"); on: root.look.list !== ""; onClicked: root.open("textList", list) }
            Tool { id: align; objectName: "textAlign"; visible: !Words.note && !Words.plain && !root.compact; icon: "align-" + root.look.align; says: qsTr("Alignment"); onClicked: root.open("textAlign", align) }
            Tool { objectName: "textFormula"; visible: !Words.plain && !root.compact; icon: "formula"; says: qsTr("Formula"); onClicked: Words.run("text.formula") }
            Tool { objectName: "textLink"; visible: !Words.plain && !root.compact; icon: "link"; says: qsTr("Link"); on: root.look.link !== ""; onClicked: Words.askForLink() }
            Gap {}
            Tool { objectName: "textUndo"; visible: root.docked; icon: "undo"; says: qsTr("Undo"); available: App.canUndo; onClicked: App.run("edit.undo") }
            Tool { id: more; objectName: "textMore"; icon: "more"; says: qsTr("More"); onClicked: root.open("textMore", more) }
            Tool { objectName: "textDone"; icon: "check"; says: qsTr("Done"); tint: Theme.accentText; onClicked: Words.done() }
        }
        Row {                           // while the cursor is in a formula
            id: signs
            objectName: "formulaTools"
            y: 3
            x: root.docked ? (bar.width - width) / 2 : 6
            visible: root.look.formula === true
            component Sign: SignButton { size: root.size; property string writes; onClicked: Words.write(writes) }
            Sign { objectName: "signFraction"; shows: "\\frac{a}{b}"; writes: "\\frac{|}{}"; says: qsTr("Fraction") }
            Sign { objectName: "signRoot"; shows: "\\sqrt{x}"; writes: "\\sqrt{|}"; says: qsTr("Root") }
            Sign { objectName: "signPower"; shows: "x^{n}"; writes: "^{|}"; says: qsTr("Power") }
            Sign { objectName: "signIndex"; visible: !root.compact; shows: "x_{n}"; writes: "_{|}"; says: qsTr("Index") }
            Sign { objectName: "signSum"; visible: !root.compact; shows: "\\sum"; writes: "\\sum_{|}^{} "; says: qsTr("Sum") }
            Sign { objectName: "signIntegral"; visible: !root.compact; shows: "\\int"; writes: "\\int_{|}^{} "; says: qsTr("Integral") }
            Sign { objectName: "signMatrix"; visible: !root.compact; shows: "\\begin{pmatrix}a&b\\\\c&d\\end{pmatrix}"; writes: root.matrix; says: qsTr("Matrix") }
            Sign { id: greek; objectName: "signGreek"; shows: "\\alpha\\beta"; says: qsTr("Greek letters"); on: root.panel === "signsGreek"; onClicked: root.open("signsGreek", greek) }
            Sign { id: others; objectName: "signMore"; shows: "\\le\\infty"; says: qsTr("More signs"); on: root.panel === "signsMore"; onClicked: root.open("signsMore", others) }
            Tool { objectName: "formulaOwn"; icon: "align-center"; says: qsTr("On a line of its own"); on: root.look.own === true; onClicked: Words.run("text.formula_own") }
            Tool { objectName: "signNext"; icon: "next"; says: qsTr("Next place"); available: root.look.place === true; onClicked: Words.nextPlace() }
            Tool { objectName: "formulaDone"; icon: "check"; says: qsTr("Formula done"); tint: Theme.accentText; onClicked: { App.panel = ""; Words.run("text.formula") } }
        }
    }
    readonly property string matrix: "\\begin{pmatrix} {|} & {} \\\\ {} & {} \\end{pmatrix}"

    // The formula as it will be, while one sees what it is made of
    Surface {
        id: preview
        objectName: "formulaPreview"
        readonly property bool shown: Words.on && root.look.formula === true && picture.good && picture.implicitWidth > picture.size * 0.6
        visible: shown
        solid: false; deep: true
        width: Math.min(root.width - root.leftLimit - root.rightLimit - 16, picture.implicitWidth + 28); height: picture.height + 20
        x: root.docked ? Math.max(8, (root.width - width) / 2) : Math.max(root.leftLimit + 8, Math.min(root.width - root.rightLimit - width - 8, byText ? line.x - width / 2 : bar.x))
        // Not on what is being written. While signs are looked for, it is between them and the bar.
        readonly property bool byText: !root.docked && !root.panel.startsWith("signs") && (bar.y < bar.at.y ? !root.upwards : bar.y + bar.height + height + 16 > root.floor)
        readonly property rect line: { const p = root.mapFromItem(null, Words.caret.x, Words.caret.y); return Qt.rect(p.x, p.y, 1, Words.caret.height) }
        readonly property real end: bar.at.y + bar.at.height - line.y - line.height < 120 ? bar.at.y + bar.at.height : line.y + line.height
        y: byText ? (bar.y < bar.at.y ? end + 8 : line.y - height - 10)
         : !root.docked && !root.panel.startsWith("signs") && bar.y > bar.at.y ? bar.y + bar.height + 8
         : root.upwards ? bar.y - height - 8 : bar.y + bar.height + 8
        FormulaPicture {
            id: picture
            anchors.centerIn: parent
            width: Math.min(implicitWidth, parent.width - 20)
            height: Math.min(implicitHeight, Math.max(24, root.height * 0.2))
            latex: root.look.latex || ""; own: root.look.own === true
            size: 22; color: Theme.text
        }
    }
    component Signs: SignMenu {
        property string name
        objectName: name
        open: root.panel === name && root.look.formula === true
        // The preview stays between it and the bar
        readonly property real beside: preview.shown ? preview.height + 8 : 0
        most: Math.max(120, Math.min(root.menuRoom - beside, 380)); widest: root.width - root.leftLimit - root.rightLimit - 16
        x: root.menuX(width); y: root.menuY(height) + (root.upwards ? -beside : beside)
        onChosen: latex => Words.write(latex)     // stays open, for more of them
    }
    function plainSigns(names) { return names.split(" ").map(n => ["\\" + n, "\\" + n + " ", n]) }
    Signs {
        name: "signsGreek"
        groups: [root.plainSigns("alpha beta gamma delta epsilon varepsilon zeta eta theta vartheta iota kappa lambda mu nu xi pi rho sigma tau upsilon phi varphi chi psi omega"),
                 root.plainSigns("Gamma Delta Theta Lambda Xi Pi Sigma Upsilon Phi Psi Omega")]
    }
    Signs {
        name: "signsMore"
        groups: [[["x_{n}", "_{|}", qsTr("Index")], ["\\sqrt[n]{x}", "\\sqrt[|]{}", qsTr("Another root")], ["\\sum", "\\sum_{|}^{} ", qsTr("Sum")], ["\\int", "\\int_{|}^{} ", qsTr("Integral")], ["\\oint", "\\oint_{|} ", qsTr("Closed integral")],
                  ["\\prod", "\\prod_{|}^{} ", qsTr("Product")], ["\\lim", "\\lim_{| \\to {}} ", qsTr("Limit")], ["\\vec{a}", "\\vec{|}", qsTr("Vector")], ["\\overline{a}", "\\overline{|}", qsTr("Line above")],
                  ["\\hat{a}", "\\hat{|}", qsTr("Hat")], ["\\dot{a}", "\\dot{|}", qsTr("Dot")], ["\\binom{n}{k}", "\\binom{|}{}", qsTr("Binomial")], ["\\left(x\\right)", "\\left( {|} \\right)", qsTr("Brackets that grow")],
                  ["\\begin{pmatrix}a&b\\\\c&d\\end{pmatrix}", root.matrix, qsTr("Matrix")], ["\\begin{cases}a\\\\b\\end{cases}", "\\begin{cases} {|} & {} \\\\ {} & {} \\end{cases}", qsTr("Cases")],
                  ["\\text{ab}", "\\text{|}", qsTr("Words")], ["\\mathbb{R}", "\\mathbb{|}", qsTr("Set of numbers")]],
                 root.plainSigns("pm cdot times div neq approx equiv sim propto le ge ll gg infty partial nabla"),
                 root.plainSigns("in notin subset subseteq cup cap emptyset forall exists neg land lor to Rightarrow Leftrightarrow mapsto"),
                 root.plainSigns("sin cos tan ln log exp")]
    }

    component TextMenu: Menu {
        property string name
        objectName: name + "Menu"
        open: root.panel === name
        most: Math.max(120, root.menuRoom)
        x: root.menuX(width); y: root.menuY(height)
        transformOrigin: root.upwards ? Item.Bottom : Item.Top
        onChosen: (index, key) => {
            App.panel = ""
            if (key === "letters") Talk.open("letters", { of: "typing" })
            else if (key === "link") Words.askForLink()
            else Words.run(key)
        }
    }
    TextMenu {
        name: "textStyle"
        entries: {
            const l = root.look
            const all = [{ text: qsTr("Text"), key: "text.no_heading", on: l.heading === 0 }]
            for (let i = 1; i <= 3; ++i) all.push({ text: qsTr("Heading %1").arg(i), key: "text.heading_" + i, on: l.heading === i })
            all.push({ text: "" })
            if (root.compact) {
                all.push({ icon: "formula", text: qsTr("Formula"), key: "text.formula" }, { text: "" }, { icon: "italic", text: qsTr("Italic"), key: "text.italic", on: l.italic })
                if (!Words.note) all.push({ icon: "underline", text: qsTr("Underlined"), key: "text.underline", on: l.underline })
                all.push({ icon: "strike", text: qsTr("Struck through"), key: "text.strike", on: l.strike }, { text: "" })
            }
            all.push({ icon: "plain", text: qsTr("Clear formatting"), key: "text.plain" })
            if (!Words.note) all.push({ icon: "text-style", text: qsTr("Font and size"), key: "letters" })
            return all
        }
    }
    TextMenu {
        name: "textList"
        entries: [{ icon: "points", text: qsTr("Points"), key: "text.points", on: root.look.list === "points" },
                  { icon: "numbers", text: qsTr("Numbers"), key: "text.numbers", on: root.look.list === "numbers" },
                  { icon: "boxes", text: qsTr("Boxes to tick"), key: "text.boxes", on: root.look.list === "boxes" },
                  { text: "" },
                  { icon: "deeper", text: qsTr("Deeper"), key: "text.deeper" },
                  { icon: "less-deep", text: qsTr("Less deep"), key: "text.less_deep" }]
    }
    readonly property var aligns: [{ icon: "align-left", text: qsTr("Left"), key: "text.left", on: look.align === "left" },
                                   { icon: "align-center", text: qsTr("Centred"), key: "text.center", on: look.align === "center" },
                                   { icon: "align-right", text: qsTr("Right"), key: "text.right", on: look.align === "right" }]
    TextMenu { name: "textAlign"; entries: root.aligns }
    TextMenu {
        name: "textMore"
        entries: {
            const all = []
            if (root.look.marked) all.push({ icon: "copy", text: qsTr("Copy"), key: "copy" }, { icon: "cut", text: qsTr("Cut"), key: "cut" })
            all.push({ icon: "note", text: qsTr("Paste"), key: "paste" })
            if (!Words.plain) all.push({ icon: "plain", text: qsTr("Paste only the words"), key: "text.paste_plain" })
            all.push({ icon: "select", text: qsTr("Select all"), key: "all" })
            if (root.docked) all.push({ icon: "redo", text: qsTr("Redo"), key: "redo", off: !App.canRedo })
            if (root.compact && !Words.plain) all.push({ text: "" }, { icon: "link", text: qsTr("Link"), key: "link", on: root.look.link !== "" }, ...(Words.note ? [] : root.aligns))
            return all
        }
    }
    Surface {
        objectName: "textColorMenu"
        readonly property bool open: root.panel === "textColor"
        visible: opacity > 0; solid: open; deep: true
        opacity: open ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.quick } }
        width: Math.min(root.width - root.leftLimit - root.rightLimit - 16, 10 * 44 + 24); height: colors.height + 20
        x: root.menuX(width); y: root.menuY(height)
        LetterColors { id: colors; x: 12; y: 10; width: parent.width - 24; enabled: parent.open; of: "typing"; look: root.look; onPicked: App.panel = "" }
    }
}
