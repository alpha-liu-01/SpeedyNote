// ============================================================================
// Pane - Implementation
// ============================================================================

#include "Pane.h"

#include "AppWindow.h"
#include "QuickCards.h"
#include "ScrollModel.h"
#include "../CanvasItem.h"
#include "../../app/AppState.h"

Pane::Pane(int side, AppWindow* window, FormFactor* form, Talk* talk, PagesModel* pages, FindModel* find)
    : QObject(window)
    , m_side(side)
    , m_app(new AppState(this))
    , m_cards(new QuickCards(window, this, m_app, form, talk, this))
    , m_scroll(new ScrollModel(m_app, pages, find, this))
{
    connect(m_app, &AppState::changed, this, &Pane::changed);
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
    }
}

bool Pane::isPaged() const { return m_app->isPaged(); }
int Pane::pageNumber() const { return m_app->page() + 1; }
int Pane::pageCount() const { return m_app->pageCount(); }
QObject* Pane::cardsObject() const { return m_cards; }
QObject* Pane::scrollObject() const { return m_scroll; }
