#pragma once

// ============================================================================
// CanvasHost - what a DocumentViewport needs from where it is shown (alpha3 4.1)
// ============================================================================
// DocumentViewport is no widget. It lives in a host, which owns it, gives it a
// place on the screen and passes on what happens there (DocumentViewport::
// hostEvent()). In the app that is CanvasItem, for Qt Quick. Tests of what is below
// the UI use TestCanvas.
//
// What is shown on top of the canvas (menus, the word editor) belongs to the host as
// well. The canvas says what it wants there and where, and hears what the user does
// with it. The answer can come later, so whoever asks must not rely on what was
// selected when asking.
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
#include <QVector>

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

/// What can be changed about a whole text box
enum class TextBoxFormatChange {
    FontSize,
    FontFamily,
    Alignment,
    FontColor,
    BackgroundColor,
    BackgroundOpacity,
    Border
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

    /// Text boxes are written in with that. Made when first asked for; null: there is none.
    virtual CanvasWordEditor* wordEditor() = 0;
};
