#pragma once

// ============================================================================
// TestCanvas - a DocumentViewport in a plain widget (beta1)
// ============================================================================
// For tests of what is below the UI, the benchmark of the CPU canvas and the recorder of
// gestures. It needs neither Qt Quick nor a GPU, so such tests run anywhere. The app
// itself has CanvasItem.
//
// Nothing lies on top of the canvas here. Text is written with TestWords.
// ============================================================================

#include "CanvasHost.h"

#include <QWidget>

#include <memory>

class DocumentViewport;

/// Stands in for the word editor: tests say what is typed.
class TestWords final : public CanvasWordEditor {
public:
    void open(const StyledText& text, const TextBase& base, const Place& place, bool plain) override;
    void close() override { m_open = false; }
    void place(const Place& place) override { m_place = place; }
    void settle() override {}
    StyledText content() const override { return m_text; }
    qreal height() const override;
    void takeBack() override { m_text = m_before; }
    void takeFocus() override {}
    bool hasFocus() const override { return m_open; }
    bool canUndo() const override { return false; }
    bool canRedo() const override { return false; }
    void undo() override {}
    void redo() override {}

    /// As if the user had typed until the box says this.
    void type(const QString& text);
    void type(const StyledText& text);
    /// As the user ends it, with Escape for example
    void done() { onDone(); }

    bool isOpen() const { return m_open; }
    bool isPlain() const { return m_plain; }
    const Place& shownAt() const { return m_place; }
    const TextBase& base() const { return m_base; }

private:
    bool m_open = false;
    bool m_plain = false;
    StyledText m_text;
    StyledText m_before;  ///< The last change
    TextBase m_base;
    Place m_place;
};

class TestCanvas final : public QWidget, public CanvasHost {
    Q_OBJECT

public:
    explicit TestCanvas(QWidget* parent = nullptr);
    ~TestCanvas() override;

    DocumentViewport& viewport() { return *m_viewport; }
    TestWords& words() { return m_words; }

    /// A viewport in a new widget. To get rid of it, delete the widget.
    static DocumentViewport* create(QWidget* parent) { return &(new TestCanvas(parent))->viewport(); }

    /// Deletes a viewport with its widget.
    struct Deleter {
        void operator()(DocumentViewport* viewport) const { delete of(viewport); }
    };
    using Owned = std::unique_ptr<DocumentViewport, Deleter>;
    static Owned createOwned() { return Owned(create(nullptr)); }
    static TestCanvas* of(const Owned& viewport) { return of(viewport.get()); }

    /// The widget that shows @p viewport. Null if it is null, or not in a widget.
    static TestCanvas* of(const DocumentViewport* viewport);
    static TestCanvas& of(const DocumentViewport& viewport) { return *of(&viewport); }

    /// What the canvas asked for last, for tests to answer
    CanvasMenu menu;

    // ----- CanvasHost -----
    QSize canvasSize() const override { return size(); }
    qreal canvasDpr() const override { return devicePixelRatioF(); }
    bool canvasVisible() const override { return isVisible(); }
    bool canvasEnabled() const override { return isEnabled(); }
    QScreen* canvasScreen() const override { return screen(); }
    QObject* canvasWindow() const override { return window(); }
    bool canvasWindowActive() const override;
    QPointF canvasFromGlobal(const QPointF& pos) const override { return mapFromGlobal(pos); }
    QPointF canvasToGlobal(const QPointF& pos) const override { return mapToGlobal(pos); }
    bool uiAt(const QPointF& pos) const override { return childAt(pos.toPoint()) != nullptr; }

    CanvasSurface* createCanvasSurface() override { return nullptr; }
    void requestPaint(const QRegion& region) override { update(region); }
    void paintInto(QPaintDevice* device) override;
    void setCanvasColor(const QColor& color) override;
    QFont canvasFont() const override { return QFont(font(), this); }

    void setCanvasCursor(const QCursor& cursor) override { setCursor(cursor); }
    bool canvasHasFocus() const override { return hasFocus(); }
    void focusCanvas() override { setFocus(Qt::OtherFocusReason); }

    void showMenu(const CanvasMenu& wanted, const QPoint&, bool) override { menu = wanted; }
    void askForText(const QString&, const QString&, std::function<void(const QString&)> done) override { done({}); }
    void askForImage(std::function<void(const QString&)> done) override { done({}); }
    CanvasWordEditor* wordEditor() override { return &m_words; }

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    TestWords m_words;
    std::unique_ptr<DocumentViewport> m_viewport;  ///< Last, it says goodbye to the others
};
