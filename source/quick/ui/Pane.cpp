// ============================================================================
// Pane - Implementation
// ============================================================================

#include "Pane.h"

#include "AppWindow.h"
#include "QuickCards.h"
#include "ScrollModel.h"
#include "../CanvasItem.h"
#include "../../core/DocumentViewport.h"
#include "../../app/AppState.h"

Pane::Pane(int side, AppWindow* window, FormFactor* form, Talk* talk, PagesModel* pages, FindModel* find)
    : QObject(window)
    , m_side(side)
    , m_app(new AppState(this))
    , m_cards(new QuickCards(window, this, m_app, form, talk, this))
    , m_scroll(new ScrollModel(m_app, pages, find, this))
{
    connect(m_app, &AppState::changed, this, &Pane::changed);
    m_settled.setSingleShot(true);
    m_settled.setInterval(200);
    connect(&m_settled, &QTimer::timeout, this, &Pane::lookAround);
}

void Pane::setArea(const QRectF& area)
{
    if (m_area != area) {
        m_area = area;
        emit areaChanged();
    }
}

void Pane::setUsed(bool used)
{
    if (m_used != used) {
        m_used = used;
        if (!used) {
            m_cards->close();
            m_cards->stopWaiting();
        }
        emit usedChanged();
    }
}

void Pane::show(CanvasItem* canvas)
{
    m_canvas = canvas;
    DocumentViewport* view = canvas ? &canvas->viewport() : nullptr;
    if (m_app->view() != view) {
        m_app->setView(view);
        for (const auto& one : std::as_const(m_followed)) {
            disconnect(one);
        }
        m_followed.clear();
        if (view) {
            const auto zoomed = [this, view] {
                if (const int now = qMax(1, qRound(view->zoomLevel() * 100)); std::exchange(m_zoom, now) != now) {
                    emit zoomChanged();
                }
            };
            zoomed();
            m_followed = {connect(view, &DocumentViewport::zoomChanged, this, zoomed),
                          connect(view, &DocumentViewport::panChanged, &m_settled, qOverload<>(&QTimer::start)),
                          connect(view, &DocumentViewport::documentModified, &m_settled, qOverload<>(&QTimer::start))};
        }
        m_settled.start();
    }
}

void Pane::lookAround()
{
    int way = -1;
    if (m_canvas) {
        const DocumentViewport& view = m_canvas->viewport();
        if (const std::optional<QPointF> there = view.wayToContent()) {
            way = qRound(360.0 - QLineF(view.visibleRect().center(), *there).angle()) % 360;
        }
    }
    if (std::exchange(m_way, way) != way) {
        emit wayChanged();
    }
}

void Pane::showAll()
{
    if (m_canvas) {
        m_canvas->viewport().showAll();
    }
}

void Pane::goToContent()
{
    if (m_canvas) {
        m_canvas->viewport().goToContent();
    }
}

bool Pane::isPaged() const { return m_app->isPaged(); }
bool Pane::shows() const { return m_app->notebook() != nullptr; }
int Pane::pageNumber() const { return m_app->page() + 1; }
int Pane::pageCount() const { return m_app->pageCount(); }
QObject* Pane::cardsObject() const { return m_cards; }
QObject* Pane::scrollObject() const { return m_scroll; }
