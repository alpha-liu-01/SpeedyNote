#pragma once

// ============================================================================
// CanvasItem - a DocumentViewport as an item of Qt Quick (alpha3 4.2)
// ============================================================================
// With the GPU, the canvas is drawn under all items of its window (QuickFrames), so
// nothing that covers it may be opaque unless it is meant to hide it, and the item
// itself can't be turned, scaled or half transparent. Without, it is a picture
// like any other.
//
// How menus, questions and the button for a new page look is up to QML: see
// CanvasView.qml, which has a plain version of each.
// ============================================================================

#include "../viewport/CanvasHost.h"

#include <QColor>
#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QVariantList>

#include <functional>
#include <memory>

class DocumentViewport;
class QRhiTexture;

class CanvasItem : public QQuickItem, public CanvasHost {
    Q_OBJECT
    /// Where the button for a new page goes; empty: there is none.
    Q_PROPERTY(QRectF addPagePlace READ addPagePlace NOTIFY addPageButtonChanged)
    Q_PROPERTY(bool addPageDark READ addPageDark NOTIFY addPageButtonChanged)

public:
    explicit CanvasItem(QQuickItem* parent = nullptr);
    ~CanvasItem() override;

    /// Makes `import SpeedyNote 1.0` known to QML.
    static void registerTypes();

    DocumentViewport& viewport() { return *m_viewport; }

    QRectF addPagePlace() const { return m_addPagePlace; }
    bool addPageDark() const { return m_addPageDark; }

    // The answers to menuRequested() and textRequested(). -1: none was chosen.
    Q_INVOKABLE void chooseFromMenu(int index);
    Q_INVOKABLE void answerText(const QString& text);
    Q_INVOKABLE void addPage();

    /// The item for editing text, null until it was needed. For tests.
    QQuickItem* textEditorItem() const;

    // ----- CanvasHost -----
    QSize canvasSize() const override { return m_size; }
    qreal canvasDpr() const override;
    bool canvasVisible() const override { return m_shown; }
    bool canvasEnabled() const override { return isEnabled(); }
    QScreen* canvasScreen() const override;
    QObject* canvasWindow() const override;
    bool canvasWindowActive() const override;
    QPointF canvasFromGlobal(const QPointF& pos) const override { return mapFromGlobal(pos); }
    QPointF canvasToGlobal(const QPointF& pos) const override { return mapToGlobal(pos); }
    bool uiAt(const QPointF& pos) const override;

    CanvasSurface* createCanvasSurface() override;
    void requestPaint(const QRegion& region) override;
    void paintInto(QPaintDevice* device) override;
    void setCanvasColor(const QColor& color) override;
    QFont canvasFont() const override;

    void setCanvasCursor(const QCursor& cursor) override { setCursor(cursor); }
    bool canvasHasFocus() const override { return hasActiveFocus(); }
    void focusCanvas() override { forceActiveFocus(Qt::OtherFocusReason); }

    void showMenu(const CanvasMenu& menu, const QPoint& globalPos, bool dark) override;
    void askForText(const QString& title, const QString& label,
                    std::function<void(const QString&)> done) override;
    void askForImage(std::function<void(const QString&)> done) override;
    CanvasTextEditor* textEditor() override;
    // Come with the new UI (beta1)
    CanvasFormatBar* formatBar() override { return nullptr; }
    CanvasLinkBar* linkBar() override { return nullptr; }
    void setAddPageButton(const QRect& place, bool dark) override;

signals:
    /// Finger, pen or mouse went down on it: menus should close.
    void pressed();
    /// @p entries: maps with text (empty: a line) and enabled. @p at: on the canvas.
    void menuRequested(const QVariantList& entries, const QPointF& at, bool dark);
    void textRequested(const QString& title, const QString& label);
    void addPageButtonChanged();

protected:
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    void geometryChange(const QRectF& now, const QRectF& before) override;
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData* data) override;
    void releaseResources() override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    class Surface;
    class Editor;

    void enterWindow(QQuickWindow* window);
    void updateShown();
    void tell(QEvent::Type type);
    void paintSoon();
    bool paintPicture();
    bool uploadPicture(const QRect& changed);
    QRect pixels(qreal dpr) const;

    QSize m_size;
    QPointer<QQuickWindow> m_window;
    bool m_shown = false;
    QColor m_color{64, 64, 64};
    Surface* m_surface = nullptr;       ///< Belongs to the viewport
    std::unique_ptr<Editor> m_editor;

    // Without a surface
    QImage m_picture;
    QRegion m_dirty;                    ///< Of m_picture
    QPointer<QObject> m_textureOwner;   ///< The QSGTexture that has m_texture
    QRhiTexture* m_texture = nullptr;
    bool m_painting = false;

    CanvasMenu m_menu;                  ///< Open while it has entries
    std::function<void(const QString&)> m_textWanted;
    bool m_choosingImage = false;
    QRectF m_addPagePlace;
    bool m_addPageDark = false;

    std::unique_ptr<DocumentViewport> m_viewport;  ///< Last, it says goodbye to the others
};
