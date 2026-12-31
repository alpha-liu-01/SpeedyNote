// ============================================================================
// AppWindow - two panes (beta1 6.1 to 6.5)
// ============================================================================
// Tabs know which side they are on; a side that has none is not there. Of the two that are
// seen, one is in use, and the rest of the app knows only that one. A finger moves the page in
// the other one without taking it into use, so one can read there and go on writing here.
//
// Where there is no room for two, only the one in use is seen, and the other comes back.
// ============================================================================

#include "AppWindow.h"

#include "FormFactor.h"
#include "Pane.h"
#include "QuickCards.h"
#include "QuickTools.h"
#include "Talk.h"
#include "../CanvasItem.h"
#include "../../app/AppState.h"
#include "../../app/Settings.h"
#include "../../core/Document.h"
#include "../../core/DocumentManager.h"
#include "../../core/DocumentViewport.h"
#include "../../core/Page.h"
#include "../../core/ShortcutManager.h"
#include "../../library/PlaceNames.h"

#include <QFileInfo>
#include <QQuickItem>
#include <QScopeGuard>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace {

/// Between the two; its middle is where a finger takes hold of the border
constexpr qreal kGap = 10.0;
/// A pane is not smaller than this
constexpr qreal kLeastWide = 280.0;
constexpr qreal kLeastHigh = 180.0;
constexpr qreal kTabRow = 44.0;
constexpr qreal kSign = 66.0;

} // namespace

// ============================================================================
// What there is
// ============================================================================

QVariantList AppWindow::panes() const
{
    return {QVariant::fromValue<QObject*>(m_panes[0]), QVariant::fromValue<QObject*>(m_panes[1])};
}

QObject* AppWindow::pane() const { return m_panes[side()]; }
QuickCards* AppWindow::cardsInUse() const { return &m_panes[side()]->cards(); }
QObject* AppWindow::cards() const { return cardsInUse(); }
int AppWindow::side() const { return m_current >= 0 && m_current < int(m_open.size()) ? m_open[size_t(m_current)].side : 0; }

int AppWindow::shownOn(int side) const
{
    for (size_t i = 0; i < m_open.size(); ++i) {
        if (m_open[i].side == side && m_open[i].shown) {
            return int(i);
        }
    }
    return -1;
}

DocumentViewport* AppWindow::asideView() const
{
    const int index = shownOn(1 - side());
    return isSplit() && index >= 0 && m_open[size_t(index)].canvas ? &m_open[size_t(index)].canvas->viewport() : nullptr;
}

QVariantList AppWindow::tabsOf(int side) const
{
    const QStringList names = tabs();
    QVariantList list;
    for (int i = 0; i < names.size(); ++i) {
        const Open& open = m_open[size_t(i)];
        if (side < 0 || open.side == side) {
            list.append(QVariantMap{{QStringLiteral("name"), names[i]}, {QStringLiteral("index"), i}, {QStringLiteral("side"), open.side},
                                    {QStringLiteral("shown"), open.shown}});
        }
    }
    return list;
}

// ============================================================================
// Where they are
// ============================================================================

void AppWindow::placeCanvas(const Open& open, const QRectF& area)
{
    if (open.canvas) {
        DocumentViewport& view = open.canvas->viewport();
        const qreal before = view.coveredAtTop(), now = open.side == 1 && m_stackedNow ? m_coveredBelow : m_covered;
        // The first page is right below that. If that was seen, it is again
        const bool atTop = (before != now || !m_onlyLower) && qAbs(view.panOffset().y() * view.zoomLevel() + before) < 2.0;
        view.setCoveredAtTop(now);
        open.canvas->setPosition(area.topLeft());
        open.canvas->setSize(area.size());
        if (atTop && qAbs(view.panOffset().y() * view.zoomLevel() + now) > 0.5) {
            view.setPanOffset(QPointF(view.panOffset().x(), -now / view.zoomLevel()));
        }
    }
}

void AppWindow::place()
{
    const auto on = [this](int side) {
        return std::count_if(m_open.cbegin(), m_open.cend(), [side](const Open& open) { return open.side == side; });
    };
    if (on(1) > 0 && on(0) == 0) {
        for (Open& open : m_open) {
            open.side = 0;
            if (open.canvas) {
                m_panes[1]->cards().remove(open.canvas);
                m_panes[0]->cards().add(open.canvas);
            }
        }
    }
    for (const int side : {0, 1}) {
        if (on(side) > 0 && shownOn(side) < 0) {
            m_open[size_t(lastUsedOn(side, -1))].shown = true;
        }
    }

    const QSizeF room = m_canvases ? m_canvases->size() : QSizeF();
    // The window gets lower for a keyboard, and higher again: then nothing on the page moves
    m_onlyLower = room.width() == m_room.width() && room.height() != m_room.height();
    m_room = room;
    const bool beside = room.width() >= 2 * kLeastWide + kGap;
    // With room for a second row of tabs, whether there is one or not: or it would come and go with the split
    const bool tabbed = !m_tabsHidden && m_form->layout() == QLatin1String("tray");
    const bool below = room.height() >= 2 * kLeastHigh + kGap + kTabRow;
    const bool two = on(1) > 0;
    const bool stacked = m_stacked ? below || !beside : !beside;
    const bool split = two && (stacked ? below : beside);
    const int used = side();
    const qreal between = split && stacked && tabbed ? kTabRow : 0.0;
    // The name that the second one has there
    m_coveredBelow = m_form->layout() != QLatin1String("tray") ? kSign : 0.0;
    QRectF areas[2];
    if (split) {
        const qreal all = stacked ? room.height() - between : room.width();
        const qreal least = stacked ? kLeastHigh : kLeastWide;
        const qreal first = std::round(qBound(least, m_share * (all - kGap), all - kGap - least));
        areas[0] = stacked ? QRectF(0, 0, room.width(), first) : QRectF(0, 0, first, room.height());
        areas[1] = stacked ? QRectF(0, first + kGap + between, room.width(), all - kGap - first)
                           : QRectF(first + kGap, 0, all - kGap - first, room.height());
    } else {
        areas[used] = QRectF(QPointF(), room);
    }
    const bool differs = between != m_between || areas[0] != m_areas[0] || areas[1] != m_areas[1] || stacked != m_stackedNow || m_fitsBeside != beside || m_fitsBelow != below;
    const bool wasSplit = isSplit();
    m_areas[0] = areas[0];
    m_areas[1] = areas[1];
    m_stackedNow = stacked;
    m_between = between;
    m_canSplit = beside || below;
    m_fitsBeside = beside;
    m_fitsBelow = below;

    const bool any = m_current >= 0;
    for (Open& open : m_open) {
        // Tabs that aren't seen get the size, too, so that nothing moves when they are
        const QRectF& area = areas[open.side].isValid() ? areas[open.side] : areas[used];
        placeCanvas(open, area);
        if (open.canvas) {
            open.canvas->setVisible(any && open.shown && areas[open.side].isValid());
            open.canvas->setAside(open.side != used);
        }
    }
    for (const int side : {0, 1}) {
        const int index = any && areas[side].isValid() ? shownOn(side) : -1;
        m_panes[side]->show(index >= 0 ? m_open[size_t(index)].canvas : nullptr);
        m_panes[side]->setArea(areas[side]);
        m_panes[side]->setUsed(side == used);
    }
    if (split && current() && m_atNotebook) {
        if (const int index = shownOn(1 - used); index >= 0 && !m_open[size_t(index)].canvas) {
            QTimer::singleShot(0, this, &AppWindow::loadAside);
        }
    }
    if (differs) {
        emit panesChanged();
    }
    if (split != wasSplit) {
        fitPages();
    }
}

/// With half of the room, a page that was seen from edge to edge would be cut off.
void AppWindow::fitPages()
{
    for (Open& open : m_open) {
        if (!open.canvas || !open.shown || !open.notebook || open.notebook->isEdgeless()) {
            continue;
        }
        DocumentViewport& view = open.canvas->viewport();
        if (view.zoomLocked() || view.pageFit() != PageFit::None || view.flowAxis() != Qt::Vertical) {
            continue;
        }
        // The first page stays right below what lies over the top
        const auto zoomTo = [&view](qreal zoom) {
            const bool atTop = qAbs(view.panOffset().y() * view.zoomLevel() + view.coveredAtTop()) < 2.0;
            view.setZoomLevel(zoom);
            // All of its width is seen, before and after
            const qreal across = view.pageRect(view.currentPageIndex()).center().x() - view.width() / 2.0 / view.zoomLevel();
            view.setPanOffset(QPointF(across, atTop ? -view.coveredAtTop() / view.zoomLevel() : view.panOffset().y()));
        };
        if (!isSplit()) {
            if (open.zoomBefore > 0.0 && qFuzzyCompare(view.zoomLevel(), open.zoomMade)) {
                zoomTo(open.zoomBefore);
            }
            open.zoomBefore = 0.0;
            continue;
        }
        const qreal wide = view.pageRect(view.currentPageIndex()).width();
        const qreal zoom = view.zoomLevel(), whole = open.canvas->width() / qMax(1.0, wide + 16.0);
        const qreal before = m_canvases->width() / qMax(1.0, wide);
        if (wide > 0.0 && zoom > whole && zoom <= before) {
            open.zoomBefore = zoom;
            zoomTo(whole);
            open.zoomMade = view.zoomLevel();
        }
    }
}

void AppWindow::loadAside()
{
    const int index = shownOn(1 - side());
    if (!isSplit() || !current() || index < 0 || m_open[size_t(index)].canvas || !m_atNotebook) {
        return;
    }
    const QString at = std::exchange(m_besideAt, QString());
    const QStringList layers = std::exchange(m_layersAt, {});
    if (load(index) && !at.isEmpty()) {
        DocumentViewport& view = m_open[size_t(index)].canvas->viewport();
        if (layers.size() == 2 && m_open[size_t(index)].notebook == current()->notebook) {
            const auto show = [](DocumentViewport& in, const QString& list) {
                QHash<QString, bool> shown;
                for (const QString& layer : list.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
                    shown.insert(QUrl::fromPercentEncoding(layer.section(QLatin1Char('='), 0, 0).toLatin1()), layer.endsWith(QLatin1Char('1')));
                }
                in.setLayersShown(shown);
            };
            show(*this->view(), layers[0]);
            show(view, layers[1]);
        }
        const QStringList numbers = at.split(QLatin1Char(','));
        QTimer::singleShot(0, m_open[size_t(index)].canvas, [&view, numbers] {
            if (view.document()->isEdgeless() && numbers.size() == 2) {
                view.setPanOffset({numbers[0].toDouble(), numbers[1].toDouble()});
            } else if (!view.document()->isEdgeless()) {
                view.scrollToPage(qBound(0, numbers[0].toInt(), view.document()->pageCount() - 1));
            }
        });
    }
    place();
    emit tabsChanged();
}

void AppWindow::setShare(qreal share)
{
    // Not further than the panes can go: the border is where the finger is
    const qreal all = m_stackedNow ? m_canvases->height() - m_between : m_canvases->width();
    const qreal least = (m_stackedNow ? kLeastHigh : kLeastWide) / qMax(1.0, all - kGap);
    share = least < 0.5 ? qBound(least, share, 1.0 - least) : 0.5;
    if (!qFuzzyCompare(m_share, share)) {
        m_share = share;
        place();
        m_sessionSoon.start();
    }
}

// ============================================================================
// Which one is in use
// ============================================================================

void AppWindow::setSide(int side)
{
    if (isSplit() && side != this->side()) {
        if (const int index = shownOn(side); index >= 0) {
            show(index);
        }
    }
}

// ----- Two views of one notebook: which layer is in use is up to each. A page knows only one -----

void AppWindow::keepLayers(Open& open)
{
    open.layers.clear();
    if (viewsOf(open.notebook).size() < 2) {
        return;
    }
    const auto putBack = qScopeGuard([&open] { open.canvas->viewport().returnToLayers(); });
    if (open.notebook->isEdgeless()) {
        const auto& layers = open.notebook->edgelessLayers();
        if (const size_t at = size_t(open.canvas->viewport().edgelessActiveLayerIndex()); at < layers.size()) {
            open.layers.insert(QString(), layers[at].id);
        }
        return;
    }
    for (const int page : open.canvas->viewport().visiblePages()) {
        if (open.notebook->isPageLoaded(page)) {
            const Page* const on = open.notebook->page(page);
            if (const VectorLayer* layer = on->layer(on->activeLayerIndex)) {
                open.layers.insert(open.notebook->pageUuidAt(page), layer->id);
            }
        }
    }
}

void AppWindow::layerRenamed(const QString& before, const QString& name)
{
    // Still hidden where it was. Other pages may have one with the name before
    for (Open* open : viewsOf(m_app->notebook())) {
        if (!open->canvas) {
            continue;
        }
        QHash<QString, bool> shown = open->canvas->viewport().layersShown();
        if (shown.contains(before) && !shown.contains(name)) {
            shown.insert(name, shown.value(before));
            open->canvas->viewport().setLayersShown(shown);
        }
    }
}

void AppWindow::takeLayers(Open& open)
{
    const QHash<QString, QString> layers = std::exchange(open.layers, {});
    if (open.notebook->isEdgeless()) {
        // The view and the notebook, which the list of layers reads
        const auto& all = open.notebook->edgelessLayers();
        for (size_t i = 0; i < all.size(); ++i) {
            if (all[i].id == layers.value(QString())) {
                open.notebook->setEdgelessActiveLayerIndex(int(i));
            }
        }
        open.canvas->viewport().setEdgelessActiveLayerIndex(open.notebook->edgelessActiveLayerIndex());
        return;
    }
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        const int page = open.notebook->pageIndexByUuid(it.key());
        if (page < 0 || !open.notebook->isPageLoaded(page)) {
            continue;
        }
        Page* const on = open.notebook->page(page);
        for (int i = 0; i < on->layerCount(); ++i) {
            if (on->layer(i)->id == *it) {
                on->activeLayerIndex = i;
            }
        }
    }
}

// ============================================================================
// Tabs from one side to the other
// ============================================================================

int AppWindow::lastUsedOn(int side, int but) const
{
    int last = -1;
    for (int i = 0; i < int(m_open.size()); ++i) {
        const Open& open = m_open[size_t(i)];
        if (i != but && open.side == side && (last < 0 || open.used >= m_open[size_t(last)].used)) {
            last = i;
        }
    }
    return last;
}

int AppWindow::insert(Open open)
{
    const int side = open.side;
    const auto after = std::find_if(m_open.begin(), m_open.end(), [side](const Open& other) { return other.side > side; });
    const int at = int(after - m_open.begin());
    m_open.insert(after, std::move(open));
    if (m_current >= at) {
        ++m_current;
    }
    return at;
}

void AppWindow::moveTab(int index, int side, int before)
{
    if (index < 0 || index >= int(m_open.size()) || side < 0 || side > 1 || before == index
        || (before >= 0 && (before >= int(m_open.size()) || m_open[size_t(before)].side != side))) {
        return;
    }
    const bool inUse = index == m_current;
    Open open = m_open[size_t(index)];
    const bool changes = open.side != side;
    if (changes) {
        // The one before it is seen there now
        if (open.shown) {
            if (const int other = lastUsedOn(open.side, index); other >= 0) {
                m_open[size_t(other)].shown = true;
            }
        }
        for (Open& other : m_open) {
            other.shown = other.shown && other.side != side;
        }
        if (open.canvas) {
            m_panes[open.side]->show(nullptr);
            m_panes[open.side]->cards().remove(open.canvas);
            m_panes[side]->cards().add(open.canvas);
        }
        open.side = side;
        open.shown = true;
        open.zoomBefore = 0.0;
    }
    m_open.erase(m_open.begin() + index);
    m_current -= m_current > index ? 1 : 0;
    if (inUse) {
        m_current = -1;
    }
    int at = 0;
    if (before >= 0) {
        at = before > index ? before - 1 : before;
        m_open.insert(m_open.begin() + at, std::move(open));
        m_current += m_current >= at ? 1 : 0;
    } else {
        at = insert(std::move(open));
    }
    if (changes || inUse) {
        if (inUse) {
            m_current = at;
        }
        show(at);  // also puts down what is being typed in the one before
    } else {
        keepSession();
        emit tabsChanged();
    }
}

void AppWindow::openBeside(int index)
{
    if (index < 0 || index >= int(m_open.size())) {
        return;
    }
    const int side = m_open[size_t(index)].side;
    if (tabsOf(side).size() == 1 && tabsOf(1 - side).isEmpty()) {
        openTwice(index);
        return;
    }
    if (tabsOf(1 - side).isEmpty()) {
        m_share = 0.5;
    }
    moveTab(index, 1 - side);
}

void AppWindow::openTwice(int index)
{
    if (index < 0 || index >= int(m_open.size()) || (!m_open[size_t(index)].canvas && !load(index))) {
        return;
    }
    Open open = m_open[size_t(index)];
    const QPointer<CanvasItem> first = open.canvas;
    if (!open.notebook->isEdgeless()) {
        open.notebook->lastAccessedPage = first->viewport().currentPageIndex();
    }
    if (tabsOf(1 - open.side).isEmpty()) {
        m_share = 0.5;
    }
    open.canvas = nullptr;
    open.side = 1 - open.side;
    open.shown = true;
    open.zoomBefore = 0.0;
    for (Open& other : m_open) {
        other.shown = other.shown && other.side != open.side;
    }
    const int at = insert(open);
    equip(m_open[size_t(at)], open.notebook, false);
    CanvasItem* const second = m_open[size_t(at)].canvas;
    show(at);
    // At the same place, as large. A view that is new goes to where the notebook begins, a
    // moment later than now (setDocument(), equip()): so it is done again after that.
    const auto follow = [first, second] {
        if (!first) {
            return;
        }
        const DocumentViewport& from = first->viewport();
        DocumentViewport& to = second->viewport();
        to.setZoomLocked(false);
        to.setPageFit(from.pageFit());
        if (from.pageFit() == PageFit::None) {
            to.setZoomLevel(from.zoomLevel());
        }
        to.setZoomLocked(from.zoomLocked());
        to.setCenterLocked(from.centerLocked());
        const auto middle = [](const DocumentViewport& view) { return QPointF(view.width(), view.height()) / 2.0 / view.zoomLevel(); };
        QPointF pan = from.panOffset() + middle(from) - middle(to);
        if (!from.document()->isEdgeless()) {
            // Pages from the top, below what lies over it
            pan.setY(from.panOffset().y() + from.coveredAtTop() / from.zoomLevel() - to.coveredAtTop() / to.zoomLevel());
        }
        to.setPanOffset(pan);
    };
    follow();
    QTimer::singleShot(0, second, follow);
}

void AppWindow::dropAt(int index, const QString& edge)
{
    const bool stacked = edge == QLatin1String("top") || edge == QLatin1String("bottom");
    if (index < 0 || index >= int(m_open.size()) || !fits(stacked)
        || (!stacked && edge != QLatin1String("left") && edge != QLatin1String("right"))) {
        return;
    }
    const bool first = edge == QLatin1String("left") || edge == QLatin1String("top");
    m_stacked = stacked;
    if (tabsOf(1).isEmpty()) {
        m_share = 0.5;
        const bool alone = m_open.size() == 1;
        if (alone) {
            openTwice(index);
            if (first) {
                setSide(0);  // the drop preview showed this side as the one in use
            }
        }
        if (first && !alone) {
            // All others go to the second one
            for (size_t i = 0; i < m_open.size(); ++i) {
                Open& open = m_open[i];
                if (int(i) != index) {
                    open.side = 1;
                    if (open.canvas) {
                        m_panes[0]->cards().remove(open.canvas);
                        m_panes[1]->cards().add(open.canvas);
                    }
                }
            }
            // What was seen goes with them, unless it was this one
            for (Open& open : m_open) {
                open.shown = open.shown && open.side == 1;
            }
            if (shownOn(1) < 0) {
                m_open[size_t(lastUsedOn(1, index))].shown = true;
            }
            Open open = m_open[size_t(index)];
            open.shown = true;
            m_panes[0]->show(nullptr);
            m_open.erase(m_open.begin() + index);
            m_open.insert(m_open.begin(), open);
            m_current = m_current == index ? 0 : m_current >= 0 && m_current < index ? m_current + 1 : m_current;
            show(0);
        } else if (!alone) {
            openBeside(index);
        }
        return;
    }
    moveTab(index, first ? 0 : 1);
    place();
}

void AppWindow::mergePanes()
{
    if (tabsOf(1).isEmpty()) {
        return;
    }
    for (size_t i = 0; i < m_open.size(); ++i) {
        Open& open = m_open[i];
        open.shown = int(i) == m_current;
        if (open.side == 1) {
            open.side = 0;
            if (open.canvas) {
                m_panes[1]->cards().remove(open.canvas);
                m_panes[0]->cards().add(open.canvas);
            }
        }
    }
    m_panes[1]->show(nullptr);
    // One tab is enough for a notebook that was on both sides
    for (int i = int(m_open.size()) - 1; i >= 0; --i) {
        if (const Document* notebook = m_open[size_t(i)].notebook; notebook && i != m_current && viewsOf(notebook).size() > 1) {
            closeTab(i);
        }
    }
    if (m_atNotebook) {
        show(m_current);
    } else {
        place();
        keepSession();
        emit tabsChanged();
    }
}

void AppWindow::turnPanes()
{
    m_stacked = !m_stackedNow;
    place();
    m_sessionSoon.start();
}

void AppWindow::openNotebookBeside(const QString& path)
{
    if (tabsOf(1).isEmpty()) {
        // The one before may be only a name so far
        const bool any = m_current >= 0 && m_current < int(m_open.size());
        const Document* const before = current() ? current()->notebook : nullptr;
        if (any && !before && PlaceNames::isSamePath(m_open[size_t(m_current)].path, path)) {
            show(m_current);
            if (current()) {
                openTwice(m_current);
            }
            return;
        }
        const bool there = QFileInfo::exists(path);
        openNotebook(path);
        if (any && there && current() && m_atNotebook) {
            current()->notebook == before ? openTwice(m_current) : openBeside(m_current);
        }
    } else {
        show(shownOn(1 - side()));
        openNotebook(path);
    }
}

void AppWindow::askAboutTab(int index, const QPointF& at, qreal width)
{
    if (index >= 0 && index < int(m_open.size())) {
        emit tabMenuRequested(index, at + QPointF(0, 50), width);
    }
}

// ----- Pages of the sidebar, dragged into the other notebook -----

QVariant AppWindow::dropFor(const QPointF& at) const
{
    const int index = isSplit() ? shownOn(1 - side()) : -1;
    if (index < 0 || !m_open[size_t(index)].canvas) {
        return {};
    }
    const Open& open = m_open[size_t(index)];
    const QPointF on = open.canvas->mapFromScene(at);
    if (!open.canvas->contains(on) || !current() || open.notebook == current()->notebook || open.notebook->isEdgeless()
        || open.notebook->isReadOnly()) {
        return {};
    }
    // Before or after the page that is nearest: at the edge between two
    const DocumentViewport& view = open.canvas->viewport();
    const QPointF place = view.viewportToDocument(on);
    const bool down = view.flowAxis() == Qt::Vertical;
    int nearest = -1;
    qreal least = 0.0;
    bool behind = true;
    for (const int page : view.visiblePages()) {
        const QRectF rect = view.pageRect(page);
        const qreal off = QLineF(rect.center(), place).length();
        if (nearest < 0 || off < least) {
            nearest = page;
            least = off;
            behind = down ? place.y() > rect.center().y() : place.x() > rect.center().x();
        }
    }
    if (nearest < 0) {
        return {};
    }
    const QRectF rect = view.pageRect(nearest);
    const QPointF from = view.documentToViewport(rect.topLeft()), to = view.documentToViewport(rect.bottomRight());
    const qreal edge = down ? (behind ? to.y() + 4 : from.y() - 4) : behind ? to.x() + 4 : from.x() - 4;
    QRectF mark = down ? QRectF(from.x(), edge - 2, to.x() - from.x(), 4) : QRectF(edge - 2, from.y(), 4, to.y() - from.y());
    mark = mark.intersected(QRectF(QPointF(), open.canvas->size()).adjusted(4, 4, -4, -4));
    if (mark.isEmpty()) {  // that edge isn't in view
        mark = down ? QRectF(8, behind ? open.canvas->height() - 8 : 4, open.canvas->width() - 16, 4)
                    : QRectF(behind ? open.canvas->width() - 8 : 4, 8, 4, open.canvas->height() - 16);
    }
    const int after = nearest + (behind ? 1 : 0);
    return QVariantMap{{QStringLiteral("target"), open.notebook->sessionId()},
                       {QStringLiteral("after"), after},
                       {QStringLiteral("at"), at},
                       {QStringLiteral("mark"), QRectF(open.canvas->mapToScene(mark.topLeft()), mark.size())},
                       {QStringLiteral("text"), after == 0 ? tr("Copy before page 1") : tr("Copy after page %1").arg(after)}};
}

void AppWindow::showDrop(const QVariant& where)
{
    const QVariantMap now = where.toMap();
    if (m_drop != now) {
        m_drop = now;
        emit dropChanged();
    }
}

// ============================================================================
// By name
// ============================================================================

void AppWindow::providePaneActions()
{
    ShortcutManager* shortcuts = ShortcutManager::instance();
    const auto provide = [this](const char* id, std::function<void()> run) {
        m_app->provide(QLatin1String(id), [this, run] {
            if (m_atNotebook && current()) {
                run();
            }
        });
    };
    const auto ifRoom = [this](const std::function<void()>& run) {
        return [this, run] {
            if (m_canSplit) {
                run();
            } else {
                m_talk->say(tr("The window is too small for two."));
            }
        };
    };
    provide("view.split_right", ifRoom([this] { openBeside(m_current); }));
    provide("view.merge_panes", [this] { mergePanes(); });
    provide("view.focus_left_pane", [this] { setSide(0); });
    provide("view.focus_right_pane", [this] { setSide(1); });
    shortcuts->registerAction(QStringLiteral("view.open_twice"), QString(), tr("Show the Notebook a Second Time"), tr("View"));
    provide("view.open_twice", ifRoom([this] { openTwice(m_current); }));
    shortcuts->registerAction(QStringLiteral("view.turn_panes"), QString(), tr("Side by Side, or on Top of Each Other"), tr("View"));
    provide("view.turn_panes", [this] { if (isSplit()) turnPanes(); });
}

// ============================================================================
// Of the last time
// ============================================================================

void AppWindow::restorePanes()
{
    const QStringList last = Settings::get(Option::lastPanes);
    if (last.size() < 4) {
        return;
    }
    const int first = last[0].toInt(), other = last[1].toInt();
    int second = 0;
    for (size_t i = 0; i < m_open.size(); ++i) {
        m_open[i].side = m_open[i].was < first ? 0 : 1;
        m_open[i].shown = m_open[i].was == other;
        second += m_open[i].side;
    }
    m_stacked = last[2] == QLatin1String("stacked");
    m_share = qBound(0.1, last[3].toDouble(), 0.9);
    m_besideAt = second > 0 ? last.value(4) : QString();
    m_layersAt = second > 0 ? last.mid(5, 2) : QStringList();
}
