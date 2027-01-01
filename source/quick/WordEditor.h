#pragma once

// ============================================================================
// WordEditor - writing in a text box of the canvas (beta1 4.3)
// ============================================================================
// A TextEdit of Qt Quick takes the input (keys, input methods, the handles and menus of the
// system) and draws nothing. What is seen is its document, drawn by the same code as a
// finished text box, with cursor and selection. So nothing jumps when typing begins or ends,
// and text that is being written is turned and scaled like all other text.
//
// Both lie in one item that is where the box is shown in this frame, also while a finger
// moves the page.
//
// What it does with the text, buttons and shortcuts call by name: act().
// ============================================================================

#include "../text/StyledText.h"
#include "../viewport/CanvasHost.h"

#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QStringList>
#include <QTextCursor>
#include <QTimer>

#include <functional>
#include <optional>
#include <utility>

class CanvasItem;
class QKeyEvent;
class QMimeData;
class QQuickItem;
class QTextBlock;
class QTextDocument;

class WordEditor final : public QObject, public CanvasWordEditor {
    Q_OBJECT
public:
    explicit WordEditor(CanvasItem* canvas);
    ~WordEditor() override;

    // ----- CanvasWordEditor -----
    void open(const StyledText& text, const TextBase& base, const Place& place, bool plain) override;
    void close() override;
    void place(const Place& place) override;
    void settle() override;
    StyledText content() const override;
    qreal height() const override;
    void takeBack() override;
    void takeFocus() override;
    bool hasFocus() const override;

    /// For a note in its card (beta1 5.3): the text is written in @p home, an item of the UI, in
    /// all of its width, and has only the looks that Markdown can keep.
    void openIn(QQuickItem* home, const StyledText& text, const TextBase& base, bool plain);
    bool isNote() const { return m_home != nullptr; }
    /// Without what Markdown has no signs for: fonts, sizes, colours, lines below, alignment
    static StyledText onlyMarkdown(const StyledText& text);

    bool isOpen() const { return m_open; }
    bool isPlain() const { return m_plain; }

    // ----- The look of what is selected, or of what is typed next -----
    TextPiece look() const;
    TextParagraph paragraph() const;
    TextAlignment align() const;
    const TextBase& base() const { return m_base; }
    void setBold(bool on);
    void setItalic(bool on);
    void setUnderline(bool on);
    void setStrike(bool on);
    void setFont(const QString& family);
    void setSize(qreal size);              ///< 0: that of the box
    void setColor(const QColor& color);    ///< Invalid: that of the box
    void setBackground(const QColor& color);
    /// Empty: none. Without a selection it is the link or the word at the cursor.
    void setLink(const QString& link);
    void removeLook();
    void setHeading(int level);
    void setList(TextParagraph::List list);  ///< The one that it is: none
    void setAlign(TextAlignment align);
    void indent(int by);

    // ----- Formulas -----
    // The one that the cursor is in is the LaTeX it is made of. The others are drawn.
    bool inFormula() const { return m_formula != 0; }
    QString latex() const;
    bool isFormulaOwn() const;
    /// On a line of its own (`$$`), or among the words (`$`). Without a formula it begins one.
    void setFormulaOwn(bool own);
    /// Begins one, with what is selected; or leaves the one that the cursor is in.
    void formula();
    /// Into the formula, or into a new one. The cursor, or what is selected, goes where "|" is.
    void insertLatex(const QString& what);
    /// To the next "{}", or out of the formula. False: there is none.
    bool nextPlace(bool back = false);
    /// For a button, which never leaves the formula: to the next "{}", out of the braces that the
    /// cursor is in, or to a "{}" before it. False from hasPlace(): there is none of them.
    void goToPlace();
    bool hasPlace() const { return placeAhead() >= 0; }

    // ----- Text -----
    bool hasSelection() const;
    QString selectedText() const;
    /// Of the link at the cursor: what it says.
    QString linkText() const;
    /// Instead of what is selected. A word editor in plain mode takes only its words.
    void insert(const StyledText& text);
    void copy();
    void cut();
    void paste(bool plain);
    void selectAll();
    bool canUndo() const override;
    bool canRedo() const override;
    void undo() override;
    void redo() override;

    /// What shortcuts of the group "Text" do, by name. False: no such thing.
    bool act(const QString& name);
    static QStringList names();
    static const QList<qreal>& sizes();

    // ----- Fingers (QuickInput) -----
    void tap(const QPointF& scenePos);
    /// The word there, if the system doesn't select it itself.
    void hold(const QPointF& scenePos);

    // ----- Where it is, in the window -----
    QRectF caret() const;
    QRectF box() const;
    /// The items were placed for another frame.
    void follow();

    QQuickItem* input() const;
    QTextDocument* document() const;

    /// What this app copies, beside HTML and plain text for others
    static constexpr const char* kMime = "application/x-speedynote-text";
    static QMimeData* mimeOf(const StyledText& text);
    static StyledText fromMime(const QMimeData* data, bool plain);

signals:
    void openChanged();
    /// Cursor, selection, look, or what can be undone
    void changed();
    /// The cursor is elsewhere on the page.
    void caretMoved();

private:
    void finishComposing();
    class Input;
    class Picture;

    enum class How {
        Look,       ///< Doesn't change the text
        Write,      ///< Letter by letter, which together are a step
        Erase,      ///< The same
        Other
    };
    /// Does @p change to the document, and what follows from it.
    void edit(const std::function<void()>& change, How how = How::Other);
    void afterTyping(int from, int to, bool inFormula);
    void shortcuts(int at);
    bool endsOwnFormula(int at);
    /// What a `$$` in a line above began, up to @p block. Its first one, or none.
    static QTextBlock beginOfOwn(const QTextBlock& block);
    void giveOwnLine(const QTextBlock& block);
    void tidy(int from, int to);
    void changeLook(const std::function<void(TextPiece&)>& change);
    void changeParagraphs(const std::function<void(TextParagraph&, int index)>& change);
    void setParagraph(const QTextBlock& block, const TextParagraph& paragraph);
    bool key(QKeyEvent* event);
    QString actionOf(QKeyEvent* event) const;
    void newLine();
    bool backAtStart();
    bool backspace();

    /// Back and forth. The document's own steps would have formulas opening and closing among them.
    struct Step {
        StyledText text;
        int anchor = 0, cursor = 0;      ///< With all formulas closed; or in that one:
        int formulaAt = -1;
        TextPiece formula;
    };
    Step step() const;
    void keep(const Step& step);
    void restore(const Step& step);
    void goTo(QList<Step>& from, QList<Step>& back);

    /// A formula that is text: `$...$`
    struct Open {
        int number = 0;                  ///< 0: none
        int from = 0, to = 0;
        QString text;
        TextPiece piece;                 ///< Look, kind, LaTeX
        int edge() const { return int(StyledText::dollars(piece.formula).size()); }
        bool isWhole() const;
        /// How many letters it is when it is closed
        int closed() const;
        bool has(int position) const { return number && position >= from + edge() && position <= to - edge(); }
    };
    static QList<Open> opensIn(const QTextBlock& block);
    Open openAround(int position) const;
    Open openNow() const;
    /// Opens and closes them as the cursor moves. True if that changed the document.
    bool followFormula();
    void closeFormula(const Open& open);
    void openFormula(int position, bool atEnd);
    void beginFormula();
    bool endsFormula();
    int placeAhead() const;
    void followSoon();
    void hintInput();
    void press(const QPointF& at);
    void release();
    int formulaAt(const QPointF& at) const;
    void leaveFormula(bool back = false);
    int newFormula(QTextCursor& cursor, TextPiece piece);
    int anchor() const;
    void select(int anchor, int cursor);
    /// After something that is no step.
    void tellChanged();
    void selectWordAt(int position);
    void linkAddress(int end);
    std::pair<int, int> linkRange() const;
    qreal stepSize(int by) const;
    void showMenu(const QPoint& globalPos);
    QColor selectionColor() const;
    QColor cursorColor() const;
    qreal textHeight() const;
    /// Between the upper edge of the box and the text
    qreal textTop() const { return m_base.lines > 0.0 ? m_onLines.top : m_place.padding; }
    void putOnLines();
    void tellAll();
    void put();
    void putIn(const QPointF& at, qreal zoom, qreal turn);
    /// Pixels of the window for a unit of the text
    qreal scaleNow() const;

    CanvasItem* m_canvas;
    QQuickItem* m_frame;                 ///< Where the box is; has the two others in it
    QPointer<QQuickItem> m_home;         ///< Of a note. Null: the box is on the page
    Input* m_input;
    Picture* m_picture;
    TextBase m_base;
    Place m_place;
    StyledText::OnLines m_onLines;       ///< If the text stands on lines
    bool m_open = false;
    bool m_plain = false;
    int m_busy = 0;                      ///< In edit(): others that hear of a change wait
    std::optional<TextPiece> m_next;     ///< Chosen for what is typed next ...
    int m_nextAt = -1;                   ///< ... here
    int m_typedFrom = -1, m_typedTo = -1;  ///< For takeBack()
    QList<Step> m_undo, m_redo;
    qsizetype m_keptBefore = -1;         ///< Steps before the last change, for takeBack()
    How m_run = How::Look;               ///< What more of it belongs to the last step ...
    int m_runAt = -1;                    ///< ... if it is here
    int m_formula = 0;                   ///< Number of the one that the cursor is in
    QTextCursor m_formulaAt;
    bool m_justOpened = false;
    bool m_follows = false;
    QTextCursor m_pressed;               ///< On this formula
    QPointF m_lastTap;
    qint64 m_lastTapMs = 0;
};
