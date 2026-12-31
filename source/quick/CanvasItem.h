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
#include <QCursor>
#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QVariantList>

#include <functional>
#include <memory>

class DocumentViewport;
class WordEditor;
class QRhiTexture;

class CanvasItem : public QQuickItem, public CanvasHost {
    Q_OBJECT
    /// Pen or mouse is down on it.
    Q_PROPERTY(bool writing READ isWriting NOTIFY writingChanged)
    /// What this frame shows, also while a finger moves the page. An item that belongs
    /// to a place on it: `{ canvas.shownPan; return canvas.onPage(page, x, y) }`.
    Q_PROPERTY(qreal shownZoom READ shownZoom NOTIFY shownMoved)
    Q_PROPERTY(QPointF shownPan READ shownPan NOTIFY shownMoved)

public:
    explicit CanvasItem(QQuickItem* parent = nullptr);
    ~CanvasItem() override;

    /// Makes `import SpeedyNote 1.0` known to QML.
    static void registerTypes();

    DocumentViewport& viewport() { return *m_viewport; }

    bool isWriting() const { return m_writing; }
    /// QuickInput says so.
    void setWriting(bool writing, bool withFinger = false);
    /// It is a finger that moves something selected.
    bool isMoving() const { return m_writing && m_moving; }

    qreal shownZoom() const { return m_shownZoom; }
    QPointF shownPan() const { return m_shownPan; }
    /// Where a point of a page is now, on this item.
    Q_INVOKABLE QPointF onPage(int page, qreal x, qreal y) const;

    /// In the pane that isn't in use. A finger may move its page, which changes nothing
    /// about that; whatever else is done there does.
    bool isAside() const { return m_aside; }
    void setAside(bool aside) { m_aside = aside; }

    /// Mouse or pen is over it, with nothing of the UI in between. Only then it has a pointer of
    /// its own: Qt Quick would look for one through everything that lies on it.
    void setPointedAt(bool pointedAt);

    // The answers to menuRequested() and textRequested(). -1: none was chosen.
    Q_INVOKABLE void chooseFromMenu(int index);
    Q_INVOKABLE void answerText(const QString& text);

    /// For tests: the file that is chosen the next time, instead of asking.
    static inline QString nextImage;

    // ----- Writing text -----
    WordEditor& words();
    bool isTyping() const;
    /// What takes the input while text is written. It lies on the canvas, but fingers on it
    /// move the page.
    bool isInput(const QQuickItem* item) const;
    /// QuickInput: a finger touched it and did nothing else.
    void fingerTap(const QPointF& pos);
    /// It was held. @return true if it has taken hold of something.
    bool fingerHold(const QPointF& pos);

    /// What a tap opens instead of writing or selecting: signs of annotations (beta1 5.2)
    struct Taps {
        std::function<bool(const QPointF& pos)> wants;             ///< Of a pen or the mouse that goes down there
        std::function<bool(const QPointF& pos, bool finger)> tap;  ///< False: it was nothing
    } taps;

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

    void setCanvasCursor(const QCursor& cursor) override;
    bool canvasHasFocus() const override { return hasActiveFocus(); }
    void focusCanvas() override;

    void showMenu(const CanvasMenu& menu, const QPoint& globalPos, bool dark) override;
    void askForText(const QString& title, const QString& label,
                    std::function<void(const QString&)> done) override;
    void askForImage(std::function<void(const QString&)> done) override;
    CanvasWordEditor* wordEditor() override;

signals:
    /// Finger, pen or mouse went down on it: menus should close.
    void pressed();
    /// A finger went down on it, but it is still aside.
    void touchedAside();
    void writingChanged();
    /// Once per frame at most, and before the items are placed for it.
    void shownMoved();
    /// The pen is over it, but not down. @p at: in the window.
    void penHovers(const QPointF& at);
    /// @p entries: maps with text (empty: a line) and enabled. @p at: on the canvas.
    void menuRequested(const QVariantList& entries, const QPointF& at, bool dark);
    void textRequested(const QString& title, const QString& label);
    /// Writing text begins or ends.
    void wordsOpened();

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

    void enterWindow(QQuickWindow* window);
    void updateShown();
    void followView();
    void tell(QEvent::Type type);
    void paintSoon();
    bool paintPicture();
    bool uploadPicture(const QRect& changed);
    QRect pixels(qreal dpr) const;

    QSize m_size;
    QPointer<QQuickWindow> m_window;
    bool m_shown = false;
    bool m_writing = false;
    bool m_moving = false;
    bool m_aside = false;
    bool m_pointedAt = false;
    QCursor m_pointer;
    qreal m_shownZoom = 1.0;
    QPointF m_shownPan;
    QRectF m_shownPage;                 ///< The current page: its place can change, too
    QColor m_color{64, 64, 64};
    Surface* m_surface = nullptr;       ///< Belongs to the viewport
    WordEditor* m_words = nullptr;      ///< Made when first needed

    // Without a surface
    QImage m_picture;
    QRegion m_dirty;                    ///< Of m_picture
    QPointer<QObject> m_textureOwner;   ///< The QSGTexture that has m_texture
    QRhiTexture* m_texture = nullptr;
    bool m_painting = false;

    CanvasMenu m_menu;                  ///< Open while it has entries
    std::function<void(const QString&)> m_textWanted;
    bool m_choosingImage = false;

    std::unique_ptr<DocumentViewport> m_viewport;  ///< Last, it says goodbye to the others
};
