#include "ViewportCamera.h"

#include "CanvasContainer.h"

#include "../core/Document.h"
#include "../core/Page.h"

#include <QLineF>

#include <algorithm>
#include <cmath>
#include <limits>

// ===== Document and viewport =====

void ViewportCamera::setDocument(const Document* doc)
{
    m_document = doc;
    m_group = 0;
    m_turning = false;
    invalidateLayout();
}

void ViewportCamera::setViewportSizeSource(std::function<QSizeF()> source)
{
    m_sizeSource = std::move(source);
}

void ViewportCamera::setViewportSize(QSizeF logicalSize)
{
    m_sizeSource = nullptr;
    m_fixedSize = logicalSize;
}

QSizeF ViewportCamera::viewportSize() const
{
    return m_sizeSource ? m_sizeSource() : m_fixedSize;
}

// ===== Zoom and pan =====

void ViewportCamera::setCenterLocked(bool locked)
{
    m_centerLocked = locked;
    if (locked && isPaged()) {
        clampPan();
    }
}

QPointF ViewportCamera::centeredPan(QPointF pan, qreal zoom) const
{
    const QSizeF view = viewportSize() / zoom;
    const QPointF half(view.width() / 2.0, view.height() / 2.0);
    // Pick the spread by the free axis alone. This also works when the view
    // starts entirely beside a narrow page, or in the gap between two pages.
    int at = group();
    if (!isSingle()) {
        ensureLayout();
        at = qMax(0, lastGroupStartingBefore(alongFlow(pan + half) + m_pageGap / 2.0));
    }
    const QRectF pages = groupRect(at);
    if (!pages.isEmpty()) {
        if (m_layout.flow == PageLayout::Flow::Sideways) {
            pan.setY(pages.center().y() - half.y());
        } else {
            pan.setX(pages.center().x() - half.x());
        }
    }
    return pan;
}

bool ViewportCamera::zoomAt(qreal newZoom, QPointF viewportPt, qreal minZoom)
{
    if (qFuzzyCompare(newZoom, m_zoom)) {
        return false;
    }

    // Document point under the anchor before the zoom.
    QPointF docPt = viewportPt / m_zoom + m_pan;

    m_zoom = qBound(minZoom, newZoom, MAX_ZOOM);

    // Keep docPt under the anchor:
    // viewportPt = (docPt - pan) * zoom  =>  pan = docPt - viewportPt / zoom
    m_pan = docPt - viewportPt / m_zoom;

    clampPan();
    return true;
}

void ViewportCamera::clampPan()
{
    if (!m_document) {
        m_pan = QPointF(0, 0);
        return;
    }

    // Edgeless canvases are unbounded.
    if (m_document->isEdgeless()) {
        return;
    }

    if (m_document->pageCount() == 0) {
        m_pan = QPointF(0, 0);
        return;
    }

    if (isSingle()) {
        updateTurnGap();
        m_pan = restingPan(group(), m_pan);
        return;
    }

    const QRectF content = scrollRect();
    qreal viewWidth = viewWidthInDocument();
    qreal viewHeight = viewHeightInDocument();

    // Up to half a viewport of overscroll on each side, so the first and last
    // pages can be brought to the centre.
    qreal overscrollX = viewWidth * 0.5;
    qreal overscrollY = viewHeight * 0.5;

    qreal minX = content.left() - overscrollX;
    qreal minY = -overscrollY;

    qreal maxX = content.left() + qMax(0.0, content.width() - viewWidth + overscrollX);
    qreal maxY = qMax(0.0, content.height() - viewHeight + overscrollY);

    m_pan.setX(qBound(minX, m_pan.x(), maxX));
    m_pan.setY(qBound(minY, m_pan.y(), maxY));
    if (m_centerLocked) {
        m_pan = centeredPan(m_pan, m_zoom);
    }
}

bool ViewportCamera::recenterAcross()
{
    if (!isPaged()) {
        return false;
    }
    if (m_centerLocked || isSingle()) {
        const QPointF before = m_pan;
        clampPan();
        return m_pan != before;
    }

    const QRectF content = contentRect();
    const QRectF view = visibleRect();
    const bool down = flowAxis() == Qt::Vertical;
    const qreal start = down ? content.left() : content.top();
    const qreal size = down ? content.width() : content.height();
    const qreal viewSize = down ? view.width() : view.height();
    const qreal pan = down ? m_pan.x() : m_pan.y();

    // Narrower than the view: centred. Wider: the user's position stays, but no
    // empty space on one side while content remains on the other.
    // What is beside the pages is content, too, but comes after them.
    qreal wanted = 0.0;
    if (size < viewSize) {
        const qreal room = (viewSize - size) / 2.0;
        wanted = start - room;
        if (down) {
            const qreal right = qMax(0.0, m_besideRight - room), left = qMax(0.0, m_besideLeft - room);
            wanted += qBound(-room, hasBeside() ? right - left : 0.0, room);
        }
    } else {
        const QRectF all = scrollRect();
        wanted = qBound(down ? all.left() : start, pan, (down ? all.right() : start + size) - viewSize);
    }
    if (size >= viewSize && qFuzzyCompare(pan, wanted)) {
        return false;
    }
    down ? m_pan.setX(wanted) : m_pan.setY(wanted);
    return true;
}

void ViewportCamera::keepCenterAcrossResize(QSizeF oldSize)
{
    QPointF oldCenter(oldSize.width() / 2.0, oldSize.height() / 2.0);
    QPointF docPointAtOldCenter = oldCenter / m_zoom + m_pan;

    const QSizeF size = viewportSize();
    QPointF newCenter(size.width() / 2.0, size.height() / 2.0);

    // docPointAtOldCenter = newCenter / zoom + pan
    m_pan = docPointAtOldCenter - newCenter / m_zoom;

    clampPan();
}

// ===== Layout =====

bool ViewportCamera::setPageLayout(const PageLayout& layout)
{
    if (m_layout == layout) {
        return false;
    }
    const int page = m_document ? firstPageOf(group()) : 0;
    m_layout = layout;
    m_two = layout.across == PageLayout::Across::Two
            || (layout.across == PageLayout::Across::WhatFits && twoFitAcross(m_zoom));
    m_turning = false;
    m_group = groupOf(page);
    invalidateLayout();
    return true;
}

bool ViewportCamera::twoFitAcross(qreal zoom) const
{
    // Typical page width from the first page (metadata, no page load).
    const QSizeF first = isPaged() ? pageSize(0) : QSizeF();
    if (!first.isValid()) {
        return false;
    }
    // In viewport pixels
    return viewportSize().width() >= 2 * (first.width() * zoom) + m_pageGap * zoom;
}

bool ViewportCamera::setTwoAcross(bool two)
{
    if (m_two == two) {
        return false;
    }
    const int page = m_document ? firstPageOf(group()) : 0;
    m_two = two;
    m_group = groupOf(page);
    invalidateLayout();
    return true;
}

bool ViewportCamera::isPaged() const
{
    return m_document && !m_document->isEdgeless() && m_document->pageCount() > 0;
}

QSizeF ViewportCamera::pageSize(int pageIndex) const
{
    return m_document->pageSizeAt(pageIndex);
}

Qt::Orientation ViewportCamera::flowAxis() const
{
    return m_layout.flow == PageLayout::Flow::Down ? Qt::Vertical : Qt::Horizontal;
}

bool ViewportCamera::isMirrored() const
{
    // One column is the same in both directions
    return m_document && m_document->rightToLeft && !m_document->isEdgeless()
           && (m_layout.flow != PageLayout::Flow::Down || pagesAcross() > 1);
}

bool ViewportCamera::isSingle() const
{
    return m_layout.flow == PageLayout::Flow::Single && isPaged();
}

// ----- Groups -----

int ViewportCamera::groupOf(int pageIndex) const
{
    return pagesAcross() == 1 ? pageIndex : (pageIndex + (m_layout.coverAlone ? 1 : 0)) / 2;
}

int ViewportCamera::groupCount() const
{
    return isPaged() ? groupOf(m_document->pageCount() - 1) + 1 : 0;
}

int ViewportCamera::firstPageOf(int group) const
{
    return pagesAcross() == 1 ? group : qMax(0, 2 * group - (m_layout.coverAlone ? 1 : 0));
}

int ViewportCamera::lastPageOf(int group) const
{
    const int last = pagesAcross() == 1 ? group : 2 * group + (m_layout.coverAlone ? 0 : 1);
    return qMin(last, m_document->pageCount() - 1);
}

qreal ViewportCamera::coverShift(int group) const
{
    // On the right, like the page above which it lies when the book is closed. One
    // at a time it is in the middle.
    if (group != 0 || !m_layout.coverAlone || pagesAcross() == 1
        || m_layout.flow != PageLayout::Flow::Down) {
        return 0.0;
    }
    const QSizeF beside = pageSize(m_document->pageCount() > 1 ? 1 : 0);
    return beside.isEmpty() ? 0.0 : beside.width() + m_pageGap;
}

qreal ViewportCamera::groupLength(int group) const
{
    const bool down = m_layout.flow == PageLayout::Flow::Down;
    qreal length = 0.0;
    for (int i = firstPageOf(group); i <= lastPageOf(group); ++i) {
        const QSizeF size = pageSize(i);
        if (size.isEmpty()) {
            continue;
        }
        if (down) {
            length = qMax(length, size.height());
        } else {
            length += (length > 0.0 ? m_pageGap : 0.0) + size.width();
        }
    }
    return length;
}

qreal ViewportCamera::stepAfter(qreal length) const
{
    // A page without a size takes no space
    return length > 0.0 || pagesAcross() > 1 ? length + m_pageGap : 0.0;
}

qreal ViewportCamera::groupStart(int group) const
{
    return m_start[firstPageOf(group)] + (isSingle() ? group * m_turnGap : 0.0);
}

qreal ViewportCamera::alongFlow(QPointF documentPt) const
{
    return flowAxis() == Qt::Vertical ? documentPt.y() : isMirrored() ? -documentPt.x() : documentPt.x();
}

int ViewportCamera::lastGroupStartingBefore(qreal along) const
{
    int low = 0;
    int high = groupCount() - 1;
    int candidate = -1;
    while (low <= high) {
        const int mid = (low + high) / 2;
        if (along < groupStart(mid)) {
            high = mid - 1;
        } else {
            candidate = mid;
            low = mid + 1;
        }
    }
    return candidate;
}

QRectF ViewportCamera::groupRect(int group) const
{
    if (!isPaged() || group < 0 || group >= groupCount()) {
        return QRectF();
    }
    QRectF all;
    for (int i = firstPageOf(group); i <= lastPageOf(group); ++i) {
        all |= pageRect(i);
    }
    return all;
}

// ----- One group at a time -----

int ViewportCamera::group() const
{
    return qBound(0, m_group, qMax(0, groupCount() - 1));
}

void ViewportCamera::limitToGroup(int& first, int& last) const
{
    if (isSingle() && !m_turning) {
        first = qMax(first, firstPageOf(group()));
        last = qMin(last, lastPageOf(group()));
    }
}

void ViewportCamera::updateTurnGap()
{
    const qreal before = groupRect(group()).left();
    // From the middle of the view to its side, less the half page that is there. A
    // narrower page than this one may show; it doesn't exist until it is turned to.
    // Two pixels more, for the line around the page.
    const qreal beside = (viewWidthInDocument() - groupLength(group())) / 2.0 + 2.0 / m_zoom;
    m_turnGap = qMax(0.0, beside - m_pageGap);
    m_pan.rx() += groupRect(group()).left() - before;
}

QRectF ViewportCamera::restingPans(int group) const
{
    const QRectF content = groupRect(group);
    const QSizeF view = visibleRect().size();
    const auto along = [](qreal start, qreal size, qreal viewSize, qreal overscroll) {
        return size <= viewSize ? QPair<qreal, qreal>(start - (viewSize - size) / 2.0, 0.0)
                                : QPair<qreal, qreal>(start - overscroll, size - viewSize + 2 * overscroll);
    };
    // A page that is higher than the view can be written on to its end with the hand
    // on the screen. Sideways it ends at its side, from there on it is turned.
    const auto x = along(content.left(), content.width(), view.width(), 0.0);
    const auto y = along(content.top(), content.height(), view.height(), view.height() / 2.0);
    if (m_centerLocked) {
        // The turner can still slide to another group, even at high zoom.
        return QRectF(content.center().x() - view.width() / 2.0, y.first, 0.0, y.second);
    }
    return QRectF(x.first, y.first, x.second, y.second);
}

QPointF ViewportCamera::restingPan(int group, QPointF pan) const
{
    const QRectF r = restingPans(group);
    return QPointF(qBound(r.left(), pan.x(), r.right()), qBound(r.top(), pan.y(), r.bottom()));
}

qreal ViewportCamera::fitZoom(PageFit fit, int pageIndex, int across) const
{
    if (!isPaged() || fit == PageFit::None) {
        return 0.0;
    }
    pageIndex = qBound(0, pageIndex, m_document->pageCount() - 1);
    QSizeF size = pageSize(pageIndex);
    if ((across ? across : pagesAcross()) > 1) {
        // Also for a page on its own, or turning to it would change the zoom
        size.setWidth(2 * size.width() + m_pageGap);
        if (pagesAcross() > 1) {
            size = size.expandedTo(groupRect(groupOf(pageIndex)).size());
        }
    }
    if (size.width() <= 0 || size.height() <= 0) {
        return 0.0;
    }
    // Some margin on each side
    const QSizeF view = viewportSize();
    const qreal zoom = fit == PageFit::Width
        ? view.width() * (1.0 - 2 * 0.02) / size.width()
        : qMin(view.width() * (1.0 - 2 * 0.05) / size.width(),
               view.height() * (1.0 - 2 * 0.05) / size.height());
    return qBound(MIN_ZOOM, zoom, MAX_ZOOM);
}

bool ViewportCamera::setPageGap(int gap)
{
    if (m_pageGap == gap) {
        return false;
    }
    m_pageGap = qMax(0, gap);
    invalidateLayout();
    return true;
}

void ViewportCamera::invalidateLayoutFrom(int firstChangedPage)
{
    if (m_layoutDirty) {
        return;  // a full rebuild is pending anyway
    }
    firstChangedPage = qMax(0, firstChangedPage);
    m_dirtyFrom = (m_dirtyFrom < 0) ? firstChangedPage : qMin(m_dirtyFrom, firstChangedPage);
}

void ViewportCamera::ensureLayout() const
{
    if (!m_document || (!m_layoutDirty && m_dirtyFrom < 0)) {
        return;
    }

    const int pageCount = m_document->pageCount();
    if (m_document->isEdgeless() || pageCount == 0) {
        m_start.clear();
        m_layoutSoFar.clear();
        m_layoutSize = QSizeF(0, 0);
    } else {
        // Entries below the first changed page are still valid, and so are
        // only as many as the previous build produced.
        const int validPages = static_cast<int>(m_start.size());
        const int from = m_layoutDirty ? 0 : qMin(qMin(m_dirtyFrom, validPages), pageCount);
        rebuildLayoutFrom(from);
    }
    m_layoutDirty = false;
    m_dirtyFrom = -1;
}

void ViewportCamera::rebuildLayoutFrom(int fromPage) const
{
    // Page sizes come from the document's metadata (pageSizeAt), so laying
    // out never loads page content.
    const int pageCount = m_document->pageCount();
    m_start.resize(pageCount);
    m_layoutSoFar.resize(pageCount);

    // Resume at the start of a group
    const bool down = m_layout.flow == PageLayout::Flow::Down;
    if (m_layout.coverAlone && fromPage <= 2) {
        fromPage = 0;  // where the cover is depends on the page after it
    }
    int group = groupOf(fromPage);
    int page = firstPageOf(group);
    qreal start = 0;
    QSizeF total(0, 0);  // across, along
    if (page > 0) {
        start = m_start[page - 1] + stepAfter(groupLength(group - 1));
        total = m_layoutSoFar[page - 1];
    }
    // Each size is asked for once: with thousands of pages that is what takes long
    for (; page < pageCount; ++group) {
        const int last = lastPageOf(group);
        qreal beside = 0;  // the sizes of its pages in the direction in which they are side by side
        qreal most = 0;    // and the largest one in the other
        for (int i = page; i <= last; ++i) {
            const QSizeF size = pageSize(i);
            if (!size.isEmpty()) {
                beside += (beside > 0 ? m_pageGap : 0) + size.width();
                most = qMax(most, size.height());
            }
        }
        const qreal length = down ? most : beside;
        if (length > 0) {
            const qreal across = down ? coverShift(group) + beside : most;
            total = QSizeF(qMax(total.width(), across), start + length);
        }
        for (; page <= last; ++page) {
            m_start[page] = start;
            m_layoutSoFar[page] = total;
        }
        start += stepAfter(length);
    }
    m_layoutSize = total;
}

std::optional<qreal> ViewportCamera::startBefore(int pageIndex) const
{
    if (m_layoutDirty || !m_document || m_document->isEdgeless() || pageIndex < 0
        || pageIndex >= int(m_start.size())) {
        return std::nullopt;
    }
    return groupStart(groupOf(pageIndex));
}

qreal ViewportCamera::startNow(int pageIndex) const
{
    ensureLayout();
    return groupStart(groupOf(pageIndex));
}

QPointF ViewportCamera::pagePosition(int pageIndex) const
{
    if (!m_document || pageIndex < 0 || pageIndex >= m_document->pageCount()) {
        return QPointF(0, 0);
    }

    // An edgeless document's single page sits at the origin.
    if (m_document->isEdgeless()) {
        return QPointF(0, 0);
    }

    ensureLayout();
    const int group = groupOf(pageIndex);
    const int first = firstPageOf(group);
    qreal beside = coverShift(group);
    if (pageIndex > first && !pageSize(first).isEmpty()) {
        beside = pageSize(first).width() + m_pageGap;
    }
    QPointF at = m_layout.flow == PageLayout::Flow::Down ? QPointF(beside, groupStart(group))
                                                         : QPointF(groupStart(group) + beside, 0);
    if (isMirrored()) {
        at.setX(-(at.x() + pageSize(pageIndex).width()));
    }
    return at;
}

QRectF ViewportCamera::pageRect(int pageIndex) const
{
    if (!m_document || pageIndex < 0 || pageIndex >= m_document->pageCount()) {
        return QRectF();
    }

    // Metadata size: never loads the page.
    QSizeF pageSize = m_document->pageSizeAt(pageIndex);
    if (pageSize.isEmpty()) {
        return QRectF();
    }

    return QRectF(pagePosition(pageIndex), pageSize);
}

qreal ViewportCamera::trailingBand() const
{
    if (!isPaged() || isSingle()) {
        return 0.0;
    }
    const qreal zoom = m_zoom > 0 ? m_zoom : 1.0;
    return m_trailingBandPx / zoom;
}

QRectF ViewportCamera::contentRect() const
{
    if (!m_document || m_document->pageCount() == 0) {
        return QRectF();
    }

    // Edgeless: the canvas's current size (it grows as tiles are added).
    if (m_document->isEdgeless()) {
        const Page* page = m_document->edgelessPage();
        return page ? QRectF(QPointF(), page->size) : QRectF();
    }

    ensureLayout();
    if (isSingle()) {
        return groupRect(group());
    }
    // The band is added here rather than in the layout on purpose: the layout's
    // length is also pageTrackFraction()'s denominator, which has to stay
    // zoom-independent because only document and layout changes rebuild it.
    const qreal along = m_layoutSize.height() + trailingBand();
    const QSizeF size = flowAxis() == Qt::Vertical ? QSizeF(m_layoutSize.width(), along)
                                                   : QSizeF(along, m_layoutSize.width());
    return QRectF(QPointF(isMirrored() ? -size.width() : 0.0, 0.0), size);
}

bool ViewportCamera::setBeside(qreal left, qreal right)
{
    if (left == m_besideLeft && right == m_besideRight) {
        return false;
    }
    m_besideLeft = left;
    m_besideRight = right;
    return true;
}

bool ViewportCamera::hasBeside() const
{
    return (m_besideLeft > 0.0 || m_besideRight > 0.0) && isPaged() && flowAxis() == Qt::Vertical;
}

bool ViewportCamera::isBesideLeft(int pageIndex) const
{
    if (pagesAcross() < 2) {
        return false;
    }
    ensureLayout();
    // Also for a page that is alone
    const qreal middle = isSingle() ? groupRect(groupOf(pageIndex)).center().x() : contentRect().center().x();
    return pageRect(pageIndex).center().x() < middle - 1.0;
}

QRectF ViewportCamera::scrollRect() const
{
    const QRectF content = contentRect();
    return hasBeside() ? content.adjusted(-m_besideLeft, 0.0, m_besideRight, 0.0) : content;
}

qreal ViewportCamera::pageTrackFraction(int pageIndex) const
{
    if (!m_document || m_document->isEdgeless()) {
        return -1.0;
    }
    const int count = m_document->pageCount();
    if (count <= 0) {
        return -1.0;
    }

    ensureLayout();
    qreal fraction = 0.0;
    if (isSingle()) {
        fraction = pageIndex >= count ? 1.0 : qreal(groupOf(qMax(0, pageIndex))) / groupCount();
    } else {
        const qreal length = m_layoutSize.height();
        if (length <= 0.0) {
            return -1.0;
        }
        fraction = pageIndex <= 0 ? 0.0
                   : pageIndex >= count ? 1.0  // the end of the last page
                                        : qBound(0.0, m_start[pageIndex] / length, 1.0);
    }
    return flowAxis() == Qt::Horizontal && isMirrored() ? 1.0 - fraction : fraction;
}

int ViewportCamera::pageAtPoint(QPointF documentPt) const
{
    if (!m_document || m_document->pageCount() == 0) {
        return -1;
    }

    // The edgeless canvas is one page that covers everything.
    if (m_document->isEdgeless()) {
        return m_document->edgelessPage() ? 0 : -1;
    }

    ensureLayout();
    const int group = lastGroupStartingBefore(alongFlow(documentPt));
    if (group < 0) {
        return -1;
    }
    int first = firstPageOf(group);
    int last = lastPageOf(group);
    limitToGroup(first, last);
    for (int i = first; i <= last; ++i) {
        if (pageRect(i).contains(documentPt)) {
            return i;
        }
    }
    return -1;
}

int ViewportCamera::lastPageStartingBefore(QPointF documentPt) const
{
    if (!isPaged()) {
        return -1;
    }
    ensureLayout();
    const int group = lastGroupStartingBefore(alongFlow(documentPt));
    return group < 0 ? -1 : lastPageOf(group);
}

int ViewportCamera::pageWithNearestCenter(QPointF documentPt) const
{
    if (!isPaged()) {
        return -1;
    }
    ensureLayout();
    const auto distance = [&](int page) {
        const QPointF way = documentPt - pageRect(page).center();
        return qAbs(flowAxis() == Qt::Vertical ? way.y() : way.x());
    };

    // Centres only grow from group to group, so the nearest one is in the group
    // that contains the point or in the one before or after it.
    const int candidate = qMax(0, lastGroupStartingBefore(alongFlow(documentPt)));
    int first = firstPageOf(qMax(0, candidate - 1));
    int last = lastPageOf(qMin(groupCount() - 1, candidate + 1));
    limitToGroup(first, last);

    // Ascending with strict '<': ties go to the lower page index (in two
    // columns, the first page of a row).
    int best = -1;
    qreal bestDist = std::numeric_limits<qreal>::max();
    for (int p = first; p <= last; ++p) {
        const qreal d = distance(p);
        if (d < bestDist) {
            bestDist = d;
            best = p;
        }
    }
    return best >= 0 ? best : firstPageOf(group());
}

int ViewportCamera::nearestPageToPoint(QPointF documentPt) const
{
    // Edgeless documents have no page layout to search
    if (!isPaged()) {
        return -1;
    }

    // An exact hit is by definition the nearest page.
    int exact = pageAtPoint(documentPt);
    if (exact >= 0) {
        return exact;
    }

    // Squared distance from the point to a page rect (0 when inside)
    auto distanceSquaredTo = [&](int pageIndex) -> qreal {
        QRectF rect = pageRect(pageIndex);
        qreal dx = qMax(qMax(rect.left() - documentPt.x(), documentPt.x() - rect.right()), 0.0);
        qreal dy = qMax(qMax(rect.top() - documentPt.y(), documentPt.y() - rect.bottom()), 0.0);
        return dx * dx + dy * dy;
    };

    // The groups around the point: this runs per frame during object drags.
    const int candidate = qMax(0, lastGroupStartingBefore(alongFlow(documentPt)));
    int first = firstPageOf(qMax(0, candidate - 1));
    int last = lastPageOf(qMin(groupCount() - 1, candidate + 1));
    limitToGroup(first, last);

    int best = -1;
    qreal bestDist = std::numeric_limits<qreal>::max();
    for (int i = first; i <= last; ++i) {
        qreal dist = distanceSquaredTo(i);
        if (dist < bestDist) {
            bestDist = dist;
            best = i;
        }
    }
    return best >= 0 ? best : firstPageOf(group());
}

QRectF ViewportCamera::visibleRect() const
{
    return QRectF(m_pan, QSizeF(viewWidthInDocument(), viewHeightInDocument()));
}

QVector<int> ViewportCamera::visiblePages() const
{
    QVector<int> result;

    if (!m_document || m_document->pageCount() == 0) {
        return result;
    }

    // The edgeless canvas is always visible.
    if (m_document->isEdgeless()) {
        result.append(0);
        return result;
    }

    ensureLayout();

    const QRectF view = visibleRect();
    int first = 0;
    int last = m_document->pageCount() - 1;
    limitToGroup(first, last);

    // Along the flow: the first group that reaches the view, found by halving, and
    // from there on until groups start behind it.
    const qreal viewStart = alongFlow(isMirrored() ? view.topRight() : view.topLeft());
    const qreal viewEnd = alongFlow(isMirrored() ? view.bottomLeft() : view.bottomRight());
    int low = groupOf(first);
    int high = groupOf(last);
    const int end = high + 1;
    int group = end;  // behind the last one
    while (low <= high) {
        const int mid = (low + high) / 2;
        if (groupStart(mid) + groupLength(mid) < viewStart) {
            low = mid + 1;
        } else {
            group = mid;
            high = mid - 1;
        }
    }
    for (; group < end && groupStart(group) <= viewEnd; ++group) {
        for (int i = firstPageOf(group); i <= lastPageOf(group); ++i) {
            if (pageRect(i).intersects(view)) {
                result.append(i);
            }
        }
    }
    return result;
}

void ViewportCamera::visibleContainers(QVector<CanvasContainer>& out,
                                       const QRectF& edgelessDocRect) const
{
    out.clear();
    if (!m_document) {
        return;
    }

    if (m_document->isEdgeless()) {
        // Same tile range as Document::tilesInRect(), without its allocation
        const QRectF r = edgelessDocRect.isNull() ? visibleRect() : edgelessDocRect;
        const int tileSize = Document::EDGELESS_TILE_SIZE;
        const int minTx = static_cast<int>(std::floor(r.left() / tileSize));
        const int maxTx = static_cast<int>(std::floor(r.right() / tileSize));
        const int minTy = static_cast<int>(std::floor(r.top() / tileSize));
        const int maxTy = static_cast<int>(std::floor(r.bottom() / tileSize));
        for (int ty = minTy; ty <= maxTy; ++ty) {
            for (int tx = minTx; tx <= maxTx; ++tx) {
                out.append(CanvasContainer::ofTile({tx, ty}));
            }
        }
        return;
    }

    for (int pageIndex : visiblePages()) {
        CanvasContainer c;
        c.kind = CanvasContainer::Kind::Page;
        c.pageIndex = pageIndex;
        c.originDoc = pagePosition(pageIndex);
        c.size = m_document->pageSizeAt(pageIndex);  // metadata: never loads the page
        out.append(c);
    }
}

int ViewportCamera::currentPageForView() const
{
    if (!m_document || m_document->pageCount() == 0 || m_document->isEdgeless()) {
        return 0;
    }

    QPointF viewCenter = visibleRect().center();

    // The page under the viewport centre...
    int centerPage = pageAtPoint(viewCenter);
    if (centerPage >= 0) {
        return centerPage;
    }

    // ...else (the centre is in a gap) the nearest visible page...
    QVector<int> visible = visiblePages();
    if (!visible.isEmpty()) {
        if (pagesAcross() > 1 && visible.size() >= 2) {
            // Centre between two pages: the visible page whose centre is
            // closest to the viewport centre.
            qreal minDist = std::numeric_limits<qreal>::max();
            int bestPage = visible.first();
            for (int pageIdx : visible) {
                qreal dist = QLineF(viewCenter, pageRect(pageIdx).center()).length();
                if (dist < minDist) {
                    minDist = dist;
                    bestPage = pageIdx;
                }
            }
            return bestPage;
        }
        return visible.first();
    }

    // ...else (nothing visible, e.g. overscrolled) the page nearest by centre.
    return pageWithNearestCenter(viewCenter);
}

// ===== Transforms =====

QPointF ViewportCamera::viewportToDocument(QPointF viewportPt) const
{
    // doc = viewport / zoom + pan
    return viewportPt / m_zoom + m_pan;
}

QPointF ViewportCamera::documentToViewport(QPointF docPt) const
{
    // viewport = (doc - pan) * zoom
    return (docPt - m_pan) * m_zoom;
}

QTransform ViewportCamera::toViewport(QPointF origin) const
{
    QTransform t;
    t.translate(-m_pan.x() * m_zoom, -m_pan.y() * m_zoom);
    t.scale(m_zoom, m_zoom);
    t.translate(origin.x(), origin.y());
    return t;
}

PageHit ViewportCamera::viewportToPage(QPointF viewportPt) const
{
    return documentToPage(viewportToDocument(viewportPt));
}

QPointF ViewportCamera::pageToViewport(int pageIndex, QPointF pagePt) const
{
    return documentToViewport(pageToDocument(pageIndex, pagePt));
}

QPointF ViewportCamera::pageToDocument(int pageIndex, QPointF pagePt) const
{
    return pagePosition(pageIndex) + pagePt;
}

PageHit ViewportCamera::documentToPage(QPointF docPt) const
{
    PageHit hit;
    int pageIdx = pageAtPoint(docPt);
    if (pageIdx < 0) {
        return hit;
    }
    hit.pageIndex = pageIdx;
    hit.pagePoint = docPt - pagePosition(pageIdx);
    return hit;
}

QPointF ViewportCamera::viewportCenterInDocument() const
{
    const QSizeF size = viewportSize();
    return viewportToDocument(QPointF(size.width() / 2.0, size.height() / 2.0));
}

// ===== Deferred gestures =====

ViewGesture ViewportCamera::beginGesture(ViewGesture::Type type, QPointF centerPoint) const
{
    ViewGesture g;
    g.type = type;
    g.startZoom = m_zoom;
    g.targetZoom = m_zoom;
    g.startPan = m_pan;
    g.targetPan = m_pan;
    if (type == ViewGesture::Zoom) {
        g.zoomCenter = centerPoint;
        // Pinches pan with the centre (gallery-style two-finger gestures).
        g.initialCentroid = centerPoint;
    }
    return g;
}

void ViewportCamera::updateZoomGesture(ViewGesture& gesture, qreal scaleFactor, QPointF centerPoint,
                                       qreal minZoom) const
{
    // Multiplicative for a smooth feel
    gesture.targetZoom *= scaleFactor;
    gesture.targetZoom = qBound(minZoom, gesture.targetZoom, MAX_ZOOM);
    gesture.zoomCenter = centerPoint;

    // The centre's movement in viewport pixels, in document units at the
    // START zoom (the snapshot being transformed was taken at it). Moving the
    // fingers right pans the view left.
    QPointF centroidDelta = centerPoint - gesture.initialCentroid;
    gesture.targetPan = gesture.startPan - centroidDelta / gesture.startZoom;
    if (m_centerLocked && isPaged()) {
        // Correct the *displayed* pan, including the off-centre zoom anchor.
        // The snapshot and the live renderer then agree before fingers lift.
        const QPointF shown = gesturePan(gesture);
        gesture.targetPan += centeredPan(shown, gesture.targetZoom) - shown;
    }
}

void ViewportCamera::updatePanGesture(ViewGesture& gesture, QPointF panDelta) const
{
    // Unclamped while the gesture runs; applyGesture() clamps.
    gesture.targetPan += panDelta;
    if (m_centerLocked && isPaged()) {
        gesture.targetPan = centeredPan(gesture.targetPan, gesture.targetZoom);
    }
}

QRectF ViewportCamera::gestureFrameRect(const ViewGesture& gesture, QSizeF frameSize)
{
    // The pan so far in viewport pixels at the start zoom. A larger pan moves
    // the content the other way.
    QPointF panDeltaDoc = gesture.targetPan - gesture.startPan;
    QPointF panDeltaPixels = panDeltaDoc * gesture.startZoom * -1.0;

    if (gesture.type != ViewGesture::Zoom) {
        return QRectF(panDeltaPixels, frameSize);
    }

    // Scale around the zoom centre (which stays fixed in viewport
    // coordinates), then shift by the pan, scaled with the frame.
    qreal relativeScale = gesture.targetZoom / gesture.startZoom;
    QSizeF scaledSize = frameSize * relativeScale;
    QPointF center = gesture.zoomCenter;
    QPointF scaledOrigin = center - (center * relativeScale);
    scaledOrigin += panDeltaPixels * relativeScale;
    return QRectF(scaledOrigin, scaledSize);
}

void ViewportCamera::showGesture(const ViewGesture& gesture)
{
    if (!gesture.active() || gesture.startZoom <= 0 || gesture.targetZoom <= 0) {
        return;
    }
    m_zoom = gesture.targetZoom;
    m_pan = gesturePan(gesture);
}

QPointF ViewportCamera::gesturePan(const ViewGesture& gesture)
{
    // The snapshot's origin is the start pan; find the pan that puts that
    // document point where the snapshot's corner is.
    const QPointF origin = gestureFrameRect(gesture, QSizeF()).topLeft();
    return gesture.startPan - origin / gesture.targetZoom;
}

void ViewportCamera::applyGesture(const ViewGesture& gesture, qreal minZoom)
{
    if (gesture.type == ViewGesture::Zoom) {
        qreal finalZoom = qBound(minZoom, gesture.targetZoom, MAX_ZOOM);

        // Keep the document point under the zoom centre fixed...
        QPointF center = gesture.zoomCenter;
        QPointF docPtAtCenter = center / gesture.startZoom + gesture.startPan;
        QPointF zoomCorrectedPan = docPtAtCenter - center / finalZoom;

        // ...and add the centre's pan (targetPan is startPan plus it).
        QPointF centroidPanDelta = gesture.targetPan - gesture.startPan;

        m_zoom = finalZoom;
        m_pan = zoomCorrectedPan + centroidPanDelta;
    } else if (gesture.type == ViewGesture::Pan) {
        m_pan = gesture.targetPan;
    } else {
        return;
    }
    clampPan();
}

// ===== Scroll bars =====

ScrollFractions ViewportCamera::scrollFractions() const
{
    ScrollFractions f;
    if (!m_document || m_document->pageCount() == 0) {
        return f;
    }

    const QRectF content = scrollRect();

    const qreal scrollableWidth = content.width() - viewWidthInDocument();
    if (isSingle()) {
        // Along the flow: which group it is
        const int groups = groupCount();
        const qreal at = groups > 1 ? qreal(group()) / (groups - 1) : 0.0;
        f.horizontal = isMirrored() ? 1.0 - at : at;
    } else if (scrollableWidth > 0) {
        f.horizontal = qBound(0.0, (m_pan.x() - content.left()) / scrollableWidth, 1.0);
    }

    const qreal scrollableHeight = content.height() - viewHeightInDocument();
    if (scrollableHeight > 0) {
        f.vertical = qBound(0.0, m_pan.y() / scrollableHeight, 1.0);
    }
    return f;
}

ScrollFractions ViewportCamera::scrollHandles() const
{
    ScrollFractions f{1.0, 1.0};
    const QRectF content = scrollRect();
    if (content.isEmpty()) {
        return f;
    }
    f.horizontal = isSingle() ? 1.0 / groupCount()
                              : qBound(0.0, viewWidthInDocument() / content.width(), 1.0);
    f.vertical = qBound(0.0, viewHeightInDocument() / content.height(), 1.0);
    if (m_centerLocked && isPaged() && !isSingle()) {
        // The cross-axis bar has no travel. Keep both bars for page turns.
        if (flowAxis() == Qt::Vertical) {
            f.horizontal = 1.0;
        } else {
            f.vertical = 1.0;
        }
    }
    return f;
}

bool ViewportCamera::setHorizontalScrollFraction(qreal fraction)
{
    if (!m_document || m_document->pageCount() == 0
        || (m_centerLocked && isPaged() && m_layout.flow == PageLayout::Flow::Down)) {
        return false;
    }

    fraction = qBound(0.0, fraction, 1.0);

    if (isSingle()) {
        const int to = qRound((isMirrored() ? 1.0 - fraction : fraction) * (groupCount() - 1));
        if (to == group()) {
            return false;
        }
        m_group = to;
        m_pan.setX(groupRect(to).left());
        clampPan();
        return true;
    }

    const QRectF content = scrollRect();
    qreal scrollableWidth = content.width() - viewWidthInDocument();
    if (scrollableWidth <= 0) {
        return false;  // content fits: no horizontal scroll
    }

    qreal newX = content.left() + fraction * scrollableWidth;
    if (qFuzzyCompare(m_pan.x(), newX)) {
        return false;
    }
    m_pan.setX(newX);
    clampPan();
    return true;
}

bool ViewportCamera::setVerticalScrollFraction(qreal fraction)
{
    if (!m_document || m_document->pageCount() == 0
        || (m_centerLocked && isPaged() && m_layout.flow == PageLayout::Flow::Sideways)) {
        return false;
    }

    fraction = qBound(0.0, fraction, 1.0);

    qreal scrollableHeight = contentSize().height() - viewHeightInDocument();
    if (scrollableHeight <= 0) {
        return false;  // content fits: no vertical scroll
    }

    qreal newY = fraction * scrollableHeight;
    if (qFuzzyCompare(m_pan.y(), newY)) {
        return false;
    }
    m_pan.setY(newY);
    clampPan();
    return true;
}
