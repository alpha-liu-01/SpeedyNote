#pragma once

// ============================================================================
// CanvasWidget - a DocumentViewport as a widget (alpha3 4.2)
// ============================================================================
// The host for the UI made of widgets. Its children are the GPU canvas, if there
// is one, and what lies on top of it: the text editor, the bars, the button for a
// new page.
// ============================================================================

#include "CanvasHost.h"

#include <QPointer>
#include <QWidget>

#include <memory>

class ActionBarButton;
class DocumentViewport;
class InlineTextBoxEditor;
class LinkObjectBar;
class TextBoxFormatBar;

class CanvasWidget final : public QWidget, public CanvasHost {
    Q_OBJECT

public:
    explicit CanvasWidget(QWidget* parent = nullptr);
    ~CanvasWidget() override;

    DocumentViewport& viewport() { return *m_viewport; }

    /// A viewport in a new widget. To get rid of it, delete the widget.
    static DocumentViewport* create(QWidget* parent) { return &(new CanvasWidget(parent))->viewport(); }

    /// Deletes a viewport with its widget.
    struct Deleter {
        void operator()(DocumentViewport* viewport) const { delete of(viewport); }
    };
    using Owned = std::unique_ptr<DocumentViewport, Deleter>;
    static Owned createOwned() { return Owned(create(nullptr)); }
    static CanvasWidget* of(const Owned& viewport) { return of(viewport.get()); }

    /// The widget that shows @p viewport. Null if it is null, or not in a widget.
    static CanvasWidget* of(const DocumentViewport* viewport);
    static CanvasWidget& of(const DocumentViewport& viewport) { return *of(&viewport); }

    // Null until they were needed. For tests and the benchmark.
    InlineTextBoxEditor* textEditorWidget() const;
    TextBoxFormatBar* formatBarWidget() const;
    LinkObjectBar* linkBarWidget() const;
    ActionBarButton* addPageButton() const { return m_addPageButton; }

    // ----- CanvasHost -----
    QSize canvasSize() const override { return size(); }
    qreal canvasDpr() const override { return devicePixelRatioF(); }
    bool canvasVisible() const override { return isVisible(); }
    bool canvasEnabled() const override { return isEnabled(); }
    QScreen* canvasScreen() const override { return screen(); }
    QObject* canvasWindow() const override { return window(); }
    bool canvasWindowActive() const override;
    QPointF canvasFromGlobal(const QPointF& pos) const override;
    QPointF canvasToGlobal(const QPointF& pos) const override;
    bool uiAt(const QPointF& pos) const override;

    CanvasSurface* createCanvasSurface() override;
    void requestPaint(const QRegion& region) override { update(region); }
    void paintInto(QPaintDevice* device) override;
    void setCanvasColor(const QColor& color) override;
    QFont canvasFont() const override { return QFont(font(), this); }

    void setCanvasCursor(const QCursor& cursor) override { setCursor(cursor); }
    bool canvasHasFocus() const override { return hasFocus(); }
    void focusCanvas() override { setFocus(Qt::OtherFocusReason); }

    void showMenu(const CanvasMenu& menu, const QPoint& globalPos, bool dark) override;
    void askForText(const QString& title, const QString& label,
                    std::function<void(const QString&)> done) override;
    void askForImage(std::function<void(const QString&)> done) override;
    CanvasTextEditor* textEditor() override;
    CanvasFormatBar* formatBar() override;
    CanvasLinkBar* linkBar() override;
    void setAddPageButton(const QRect& place, bool dark) override;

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
    class Editor;
    class FormatBar;
    class LinkBar;

    QPointer<QWidget> m_surface;
    QColor m_color{64, 64, 64};
    ActionBarButton* m_addPageButton = nullptr;
    std::unique_ptr<Editor> m_editor;
    std::unique_ptr<FormatBar> m_formatBar;
    std::unique_ptr<LinkBar> m_linkBar;
    std::unique_ptr<DocumentViewport> m_viewport;  ///< Last, it says goodbye to the others
};
