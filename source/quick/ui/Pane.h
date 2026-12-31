#pragma once

// ============================================================================
// Pane - one side of the notebook page, `App.panes[0]` and `[1]` in QML (beta1 6.1)
// ============================================================================
// Without a split there is only the first one. Its tabs and what they show are AppWindow's;
// here is what QML needs to know about it, and what lies on its page: scroll bars, pinned
// cards. Those stay when the other pane is in use, so each has its own.
// ============================================================================

#include <QObject>
#include <QRectF>
#include <QTimer>
#include <QString>

class AppState;
class AppWindow;
class CanvasItem;
class FindModel;
class FormFactor;
class PagesModel;
class QuickCards;
class ScrollModel;
class Talk;

class Pane final : public QObject
{
    Q_OBJECT
    /// 0: left or above, 1: right or below
    Q_PROPERTY(int side READ side CONSTANT)
    /// Of the canvas, within the room for both. Empty: it isn't seen
    Q_PROPERTY(QRectF area READ area NOTIFY areaChanged)
    /// The tools, the sidebar and keys are for this one
    Q_PROPERTY(bool used READ isUsed NOTIFY usedChanged)
    Q_PROPERTY(bool paged READ isPaged NOTIFY changed)
    Q_PROPERTY(bool shows READ shows NOTIFY changed)  ///< A notebook
    Q_PROPERTY(int pageNumber READ pageNumber NOTIFY changed)  ///< From 1
    Q_PROPERTY(int pageCount READ pageCount NOTIFY changed)
    Q_PROPERTY(int zoom READ zoom NOTIFY zoomChanged)          ///< Percent
    /// Nothing of a canvas is in sight: which way it is, in degrees from the right on. -1: no
    Q_PROPERTY(int way READ way NOTIFY wayChanged)
    Q_PROPERTY(QObject* cards READ cardsObject CONSTANT)
    Q_PROPERTY(QObject* scroll READ scrollObject CONSTANT)

public:
    Pane(int side, AppWindow* window, FormFactor* form, Talk* talk, PagesModel* pages, FindModel* find);

    int side() const { return m_side; }
    QRectF area() const { return m_area; }
    void setArea(const QRectF& area);
    bool isUsed() const { return m_used; }
    void setUsed(bool used);
    bool isPaged() const;
    bool shows() const;
    int pageNumber() const;
    int pageCount() const;
    int zoom() const { return m_zoom; }
    int way() const { return m_way; }
    /// All of a canvas, or back from there
    Q_INVOKABLE void showAll();
    Q_INVOKABLE void goToContent();

    /// What it shows, or null
    CanvasItem* canvas() const { return m_canvas; }
    void show(CanvasItem* canvas);

    QuickCards& cards() { return *m_cards; }
    ScrollModel& scroll() { return *m_scroll; }
    QObject* cardsObject() const;
    QObject* scrollObject() const;

signals:
    void areaChanged();
    void usedChanged();
    void changed();
    void zoomChanged();
    void wayChanged();

private:
    void lookAround();

    const int m_side;
    QRectF m_area;
    bool m_used = false;
    CanvasItem* m_canvas = nullptr;
    AppState* m_app;  ///< Its view, whichever pane is in use
    QuickCards* m_cards;
    ScrollModel* m_scroll;
    int m_zoom = 100;
    int m_way = -1;
    QTimer m_settled;  ///< The view rests
    QList<QMetaObject::Connection> m_followed;
};
