#pragma once

// ============================================================================
// CanvasWidgets - the ordinary widgets that lie on a canvas (R5 Task 5.4)
// ============================================================================
// A canvas with a surface of its own (gpu/GpuCanvasWindow) is in front of the
// window, so whatever Qt paints there is covered: scroll bars, action bars, the
// text editor, the splitter's handle. The widgets stay where they are and get
// their input as ever, because the surface takes none. This finds them and keeps
// a picture of each, which the canvas draws on top of its frame.
//
// A picture is taken again when Qt paints the widget. That is fine for a few
// changes a second, but not for one per frame: Qt then also paints the hidden
// window and hands all of it to the compositor, some 12 MB on a tablet. So our
// own widgets that change that often call changed() instead of update(), and
// those that are simple describe themselves with CanvasItems instead of having a
// picture taken.
// ============================================================================

#include "CanvasOverlay.h"

#include <QEvent>
#include <QHash>
#include <QObject>
#include <QPixmap>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QVector>

#include <functional>

class QWidget;

/// A widget that can say what it looks like, in its own coordinates.
class CanvasItems {
public:
    virtual ~CanvasItems() = default;
    virtual OverlayList canvasItems() const = 0;
};

/// One widget as the canvas draws it, in the coordinates of the canvas.
struct CanvasWidgetLayer {
    QPointF topLeft;
    OverlayList items;  ///< What it shows, or else:
    QPixmap picture;    ///< The part of it that can be seen, in device pixels
};

class CanvasWidgets final : public QObject {
public:
    /// @p host: the widget that the canvas fills, @p canvas its child that shows
    /// it. @p wake is called when a new frame would look different.
    CanvasWidgets(QWidget* host, QWidget* canvas, std::function<void()> wake);
    ~CanvasWidgets() override;

    /// The visible ones, lowest first, as they look now.
    const QVector<CanvasWidgetLayer>& layers(qreal dpr);

    /// The canvas is not to be seen any more; the widgets are on their own.
    void canvasHidden();

    /// For a widget that changes often: use instead of update(), which this
    /// calls unless a canvas shows all of the widget.
    static void changed(QWidget* widget);

    int picturesTaken() const { return m_taken; }  // for tests

private:
    class Watcher;
    struct Kept {
        QPixmap picture;
        OverlayList items;
        QRect part;          ///< Of the widget, that the picture shows
        qreal dpr = 0.0;
        bool dirty = true;
    };

    QVector<QWidget*> widgetsOnTop() const;
    QRect visiblePart(const QWidget* widget) const;
    bool showsAllOf(const QWidget* widget) const;
    void take(QWidget* widget, Kept& kept, const QRect& part, qreal dpr);
    void event(QWidget* widget, QEvent::Type type);
    void childRemoved(QWidget* parent, QObject* child);

    QWidget* m_host;
    QWidget* m_canvas;
    std::function<void()> m_wake;
    QHash<QWidget*, Kept> m_kept;
    QHash<QWidget*, QPointer<QWidget>> m_unpainted;  ///< Qt does not know that they changed
    QVector<CanvasWidgetLayer> m_layers;
    int m_taken = 0;
};
