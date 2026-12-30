#pragma once

// ============================================================================
// CanvasHost - what a DocumentViewport needs from where it is shown (alpha3 4.1)
// ============================================================================
// DocumentViewport is no widget. It lives in a host, which owns it, gives it a
// place on the screen and passes on what happens there (DocumentViewport::
// hostEvent()). There are two: CanvasWidget for the UI made of widgets, and
// CanvasItem for Qt Quick.
//
// What is shown on top of the canvas (menus, the text editor, bars next to the
// selection) belongs to the host as well. The canvas says what it wants there and
// where, and hears what the user does with it. The answer can come later, so
// whoever asks must not rely on what was selected when asking.
//
// All positions are in logical pixels of the canvas, unless called global.
// ============================================================================

#include "../objects/TextBoxObject.h"  // TextBoxState

#include <QFont>
#include <QPointF>
#include <QRect>
#include <QRegion>
#include <QSize>
#include <QString>
#include <QVariant>
#include <QVector>

#include <array>
#include <functional>

class CanvasSurface;
class QColor;
class QCursor;
class QObject;
class QPaintDevice;
class QScreen;

/// A menu for one use.
struct CanvasMenu {
    struct Entry {
        QString text;                ///< Empty: a line between two groups
        std::function<void()> act;
        bool enabled = true;
    };
    QVector<Entry> entries;

    void add(const QString& text, std::function<void()> act, bool enabled = true)
    {
        entries.append({text, std::move(act), enabled});
    }
    void addSeparator() { entries.append(Entry()); }
};

/// Edits the text of a text box, right where it is on the page.
class CanvasTextEditor {
public:
    /// Two positions in the text; the same one: nothing is selected.
    struct Cursor {
        int anchor = 0;
        int position = 0;
    };

    virtual ~CanvasTextEditor() = default;

    /// Font, colours and alignment of the box, at this zoom.
    virtual void configure(const TextBoxState& state, qreal zoom, bool darkMode) = 0;
    /// Not reported by onTextChanged.
    virtual void setText(const QString& text, const Cursor* cursor = nullptr) = 0;
    /// Where the cursor was before the change that onTextChanged reports.
    virtual Cursor takeCursorBeforeLastChange() = 0;

    virtual void place(const QRect& rect) = 0;
    virtual QRect place() const = 0;
    virtual void setShown(bool shown) = 0;
    virtual bool isShown() const = 0;
    virtual void takeFocus() = 0;
    virtual bool hasFocus() const = 0;

    /// Cut, copy, paste, for a click on the box but beside the text.
    virtual void showTextMenu(const QPoint& globalPos) = 0;
    /// The click that opened the editor must not open its menu as well.
    virtual void suppressNextMenu() = 0;

    std::function<void(const QString& text)> onTextChanged;
    std::function<void()> onCommit;
    std::function<void()> onCancel;
};

/// Edits text with its look, where it stands (beta1 4.3). It draws that text itself, in every
/// frame at the place that is shown, so the canvas leaves it out for as long as this is open.
class CanvasWordEditor {
public:
    struct Place {
        QPointF corner;     ///< Of the box, upper left, turned, in document coordinates
        QSizeF size;        ///< Of the box
        qreal padding = 0;  ///< Between its edge and the text. Text on lines knows its place itself.
        qreal turn = 0;     ///< Degrees
    };

    virtual ~CanvasWordEditor() = default;

    /// @p plain: only words, as what they are is Markdown that can't be shown while editing.
    virtual void open(const StyledText& text, const TextBase& base, const Place& place, bool plain) = 0;
    virtual void close() = 0;
    virtual void place(const Place& place) = 0;
    /// What is still being composed with an input method becomes text.
    virtual void settle() = 0;
    virtual StyledText content() const = 0;
    /// Of a box for the text.
    virtual qreal height() const = 0;
    /// The change that onChanged tells of can't stay.
    virtual void takeBack() = 0;
    virtual void takeFocus() = 0;
    virtual bool hasFocus() const = 0;
    // Steps within the text, while it is open
    virtual bool canUndo() const = 0;
    virtual bool canRedo() const = 0;
    virtual void undo() = 0;
    virtual void redo() = 0;

    std::function<void()> onChanged;
    std::function<void()> onDone;
};

/// Controls that float next to what is selected.
class CanvasBar {
public:
    virtual ~CanvasBar() = default;
    virtual QSize wantedSize() const = 0;
    /// Also brings it to the front.
    virtual void place(const QRect& rect) = 0;
    virtual void setShown(bool shown) = 0;
    /// Asked to be shown; the canvas itself may be hidden.
    virtual bool isShown() const = 0;
    virtual void setDarkMode(bool dark) = 0;
    virtual void closePopups(bool acceptPreview) = 0;
    virtual bool hasFocus() const = 0;
};

enum class TextBoxFormatChange {
    FontSize,
    FontFamily,
    Alignment,
    FontColor,
    BackgroundColor,
    BackgroundOpacity,
    Border
};

/// For a selected text box: size, font, colours.
class CanvasFormatBar : public CanvasBar {
public:
    virtual void setValues(const TextBoxState& state) = 0;

    std::function<void()> onStarted;
    std::function<void(TextBoxFormatChange change, const QVariant& value)> onPreview;
    std::function<void(bool accept)> onFinished;
    std::function<void()> onCancelEdit;
    std::function<void()> onCommitEdit;
};

/// For a selected link: colour, description, three slots.
class CanvasLinkBar : public CanvasBar {
public:
    static constexpr int kSlots = 3;

    enum class Slot { Empty, Position, Url, Markdown, Unknown, PendingOrigin };

    struct Values {
        std::array<Slot, kSlots> states{};
        /// Clearing the slot also clears the other end of the link.
        std::array<bool, kSlots> paired{};
        QColor iconColor;
        QString description;
        bool regionAdjustable = false;
        bool adjusting = false;
        bool hasRegion = false;
        QColor regionColor;
        int regionStyle = 0;  ///< HighlightRegion::Style
    };
    virtual void setValues(const Values& values) = 0;

    std::function<void(int slot)> onSlotActivated;
    std::function<void(int slot)> onSlotCleared;
    std::function<void()> onPairingCancelled;
    std::function<void(const QColor& color)> onLinkColor;
    std::function<void(const QColor& color)> onRegionColor;
    std::function<void(int style)> onRegionStyle;
    std::function<void(const QString& text)> onDescription;
    std::function<void(bool adjusting)> onAdjust;
};

class CanvasHost {
public:
    virtual ~CanvasHost() = default;

    // ----- Its place -----
    virtual QSize canvasSize() const = 0;
    virtual qreal canvasDpr() const = 0;
    virtual bool canvasVisible() const = 0;
    virtual bool canvasEnabled() const = 0;
    virtual QScreen* canvasScreen() const = 0;
    /// The window it is in: a QWidget or a QWindow.
    virtual QObject* canvasWindow() const = 0;
    /// That window gets the keys, and no menu or dialog is open over it.
    virtual bool canvasWindowActive() const = 0;
    virtual QPointF canvasFromGlobal(const QPointF& pos) const = 0;
    virtual QPointF canvasToGlobal(const QPointF& pos) const = 0;
    /// Something of the UI lies on the canvas here, and gets the input.
    virtual bool uiAt(const QPointF& pos) const = 0;

    // ----- Drawing -----
    /// What a GPU renderer draws on; null: DocumentViewport::paint() is called.
    /// The caller deletes it.
    virtual CanvasSurface* createCanvasSurface() = 0;
    /// Without a surface only: have paint() called for this part, soon.
    virtual void requestPaint(const QRegion& region) = 0;
    /// Without a surface only: paint() the canvas into @p device, exactly as it is on
    /// the screen, but without what lies on top of it.
    virtual void paintInto(QPaintDevice* device) = 0;
    /// What is around the pages, and seen before the first frame.
    virtual void setCanvasColor(const QColor& color) = 0;
    /// For the few words drawn on the canvas.
    virtual QFont canvasFont() const = 0;

    // ----- Pointer and keyboard -----
    virtual void setCanvasCursor(const QCursor& cursor) = 0;
    virtual bool canvasHasFocus() const = 0;
    virtual void focusCanvas() = 0;

    // ----- On top of the canvas -----
    virtual void showMenu(const CanvasMenu& menu, const QPoint& globalPos, bool dark) = 0;
    /// @p done gets the answer, empty if the user thought better of it.
    virtual void askForText(const QString& title, const QString& label,
                            std::function<void(const QString& text)> done) = 0;
    /// @p done gets a path, empty if none was chosen.
    virtual void askForImage(std::function<void(const QString& path)> done) = 0;

    // Made when first asked for. A host that has no such thing returns null.
    /// If there is a word editor, text boxes are edited with that.
    virtual CanvasWordEditor* wordEditor() { return nullptr; }
    virtual CanvasTextEditor* textEditor() = 0;
    virtual CanvasFormatBar* formatBar() = 0;
    virtual CanvasLinkBar* linkBar() = 0;
};
