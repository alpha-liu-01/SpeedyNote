#include "ViewportCamera.h"

#include "CanvasContainer.h"

#include "../core/Document.h"
#include "../core/Page.h"

#include <QLineF>

#include <cmath>

#include <limits>

// ===== Document and viewport =====

void ViewportCamera::setDocument(const Document* doc)
{
    m_document = doc;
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

bool ViewportCamera::zoomAt(qreal newZoom, QPointF viewportPt)
{
    if (qFuzzyCompare(newZoom, m_zoom)) {
        return false;
    }

    // Document point under the anchor before the zoom.
    QPointF docPt = viewportPt / m_zoom + m_pan;

    m_zoom = qBound(MIN_ZOOM, newZoom, MAX_ZOOM);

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

    QSizeF content = contentSize();
    qreal viewWidth = viewWidthInDocument();
    qreal viewHeight = viewHeightInDocument();

    // Up to half a viewport of overscroll on each side, so the first and last
    // pages can be brought to the centre.
    qreal overscrollX = viewWidth * 0.5;
    qreal overscrollY = viewHeight * 0.5;

    qreal minX = -overscrollX;
    qreal minY = -overscrollY;

    qreal maxX = qMax(0.0, content.width() - viewWidth + overscrollX);
    qreal maxY = qMax(0.0, content.height() - viewHeight + overscrollY);

    m_pan.setX(qBound(minX, m_pan.x(), maxX));
    m_pan.setY(qBound(minY, m_pan.y(), maxY));
}

bool ViewportCamera::recenterHorizontally()
{
    if (!m_document || m_document->isEdgeless()) {
        return false;
    }

    // Guard against zero zoom
    qreal zoomLevel = m_zoom;
    if (zoomLevel <= 0) zoomLevel = 1.0;

    QSizeF content = contentSize();
    qreal viewportWidth = viewportSize().width() / zoomLevel;

    if (content.width() < viewportWidth) {
        // Content is narrower than the viewport: centre it. A negative pan X
        // shifts content to the right.
        qreal centeringOffset = (viewportWidth - content.width()) / 2.0;
        m_pan.setX(-centeringOffset);
        return true;
    }

    // Content is wider: keep the user's horizontal position but never show
    // empty space on one side while content remains on the other.
    qreal minX = 0.0;
    qreal maxX = content.width() - viewportWidth;
    qreal clampedX = qBound(minX, m_pan.x(), maxX);
    if (!qFuzzyCompare(m_pan.x(), clampedX)) {
        m_pan.setX(clampedX);
        return true;
    }
    return false;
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

bool ViewportCamera::setLayoutMode(LayoutMode mode)
{
    if (m_layoutMode == mode) {
        return false;
    }
    m_layoutMode = mode;
    invalidateLayout();
    return true;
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

LayoutMode ViewportCamera::autoLayoutTarget() const
{
    if (!m_autoLayoutEnabled || !m_document || m_document->isEdgeless()
        || m_document->pageCount() == 0) {
        return m_layoutMode;
    }

    // Typical page width from the first page (metadata, no page load).
    const QSizeF firstSize = m_document->pageSizeAt(0);
    if (!firstSize.isValid()) {
        return m_layoutMode;
    }

    // Width two columns need, in viewport pixels.
    qreal pageWidth = firstSize.width() * m_zoom;
    qreal gapWidth = m_pageGap * m_zoom;
    qreal requiredWidth = 2 * pageWidth + gapWidth;

    return (viewportSize().width() >= requiredWidth) ? LayoutMode::TwoColumn
                                                     : LayoutMode::SingleColumn;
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
        m_pageY.clear();
        m_layoutSoFar.clear();
        m_layoutSize = QSizeF(0, 0);
    } else {
        // Entries below the first changed page are still valid, and so are
        // only as many as the previous build produced.
        const int validPages = static_cast<int>(m_pageY.size());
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
    m_pageY.resize(pageCount);
    m_layoutSoFar.resize(pageCount);

    qreal totalWidth = 0;
    qreal totalHeight = 0;

    switch (m_layoutMode) {
        case LayoutMode::SingleColumn: {
            // Resume after page from-1: its top, plus its height and the gap
            // if it has a size (pages without one take no space).
            qreal y = 0;
            if (fromPage > 0) {
                const QSizeF prevSize = m_document->pageSizeAt(fromPage - 1);
                y = m_pageY[fromPage - 1];
                if (!prevSize.isEmpty()) {
                    y += prevSize.height() + m_pageGap;
                }
                totalWidth = m_layoutSoFar[fromPage - 1].width();
                totalHeight = m_layoutSoFar[fromPage - 1].height();
            }
            for (int i = fromPage; i < pageCount; ++i) {
                m_pageY[i] = y;
                QSizeF pageSize = m_document->pageSizeAt(i);
                if (!pageSize.isEmpty()) {
                    totalWidth = qMax(totalWidth, pageSize.width());
                    totalHeight = y + pageSize.height();
                    y += pageSize.height() + m_pageGap;
                }
                m_layoutSoFar[i] = QSizeF(totalWidth, totalHeight);
            }
            break;
        }

        case LayoutMode::TwoColumn: {
            // Rows of two: both pages share the row's top, and the row is as
            // tall as its taller page. Resume at the start of a row.
            auto rowHeightOf = [this](QSizeF leftSize, QSizeF rightSize) {
                qreal rowHeight = 0;
                if (!leftSize.isEmpty()) rowHeight = qMax(rowHeight, leftSize.height());
                if (!rightSize.isEmpty()) rowHeight = qMax(rowHeight, rightSize.height());
                return rowHeight;
            };

            const int fromRow = fromPage - (fromPage % 2);
            qreal y = 0;
            if (fromRow > 0) {
                const qreal rowHeight = rowHeightOf(m_document->pageSizeAt(fromRow - 2),
                                                    m_document->pageSizeAt(fromRow - 1));
                y = m_pageY[fromRow - 2];
                y += rowHeight + m_pageGap;
                totalWidth = m_layoutSoFar[fromRow - 1].width();
                totalHeight = m_layoutSoFar[fromRow - 1].height();
            }
            for (int i = fromRow; i < pageCount; ++i) {
                QSizeF pageSize = m_document->pageSizeAt(i);

                if (i % 2 == 0) {
                    // First page of the row
                    m_pageY[i] = y;
                } else {
                    // Second page: same top as the first, then advance
                    m_pageY[i] = m_pageY[i - 1];

                    QSizeF leftSize = m_document->pageSizeAt(i - 1);
                    QSizeF rightSize = pageSize;
                    qreal rowHeight = rowHeightOf(leftSize, rightSize);

                    // Row width: both pages and the gap between them
                    qreal rowWidth = 0;
                    if (!leftSize.isEmpty()) rowWidth += leftSize.width();
                    if (!rightSize.isEmpty()) rowWidth += m_pageGap + rightSize.width();
                    totalWidth = qMax(totalWidth, rowWidth);

                    totalHeight = y + rowHeight;
                    y += rowHeight + m_pageGap;
                }
                m_layoutSoFar[i] = QSizeF(totalWidth, totalHeight);
            }
            // An odd page count leaves the last page alone in its row.
            if (pageCount % 2 == 1 && pageCount > 0) {
                QSizeF lastSize = m_document->pageSizeAt(pageCount - 1);
                if (!lastSize.isEmpty()) {
                    totalWidth = qMax(totalWidth, lastSize.width());
                    totalHeight = m_pageY[pageCount - 1] + lastSize.height();
                }
            }
            break;
        }
    }

    m_layoutSize = QSizeF(totalWidth, totalHeight);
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
    qreal y = (pageIndex < m_pageY.size()) ? m_pageY[pageIndex] : 0;

    switch (m_layoutMode) {
        case LayoutMode::SingleColumn:
            return QPointF(0, y);

        case LayoutMode::TwoColumn: {
            // The right column starts after the left page and the gap.
            int col = pageIndex % 2;
            qreal x = 0;
            if (col == 1) {
                int leftIdx = (pageIndex / 2) * 2;
                QSizeF leftSize = m_document->pageSizeAt(leftIdx);
                if (!leftSize.isEmpty()) {
                    x = leftSize.width() + m_pageGap;
                }
            }
            return QPointF(x, y);
        }
    }

    return QPointF(0, 0);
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
    if (!m_document || m_document->isEdgeless() || m_document->pageCount() == 0) {
        return 0.0;
    }
    const qreal zoom = m_zoom > 0 ? m_zoom : 1.0;
    return m_trailingBandPx / zoom;
}

QSizeF ViewportCamera::contentSize() const
{
    if (!m_document || m_document->pageCount() == 0) {
        return QSizeF(0, 0);
    }

    // Edgeless: the canvas's current size (it grows as tiles are added).
    if (m_document->isEdgeless()) {
        const Page* page = m_document->edgelessPage();
        return page ? page->size : QSizeF(0, 0);
    }

    ensureLayout();
    QSizeF size = m_layoutSize;
    // The band is added here rather than in the layout on purpose: the layout
    // height is also pageTrackFraction()'s denominator, which has to stay
    // zoom-independent because only document and layout changes rebuild it.
    size.setHeight(size.height() + trailingBand());
    return size;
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
    const qreal contentHeight = m_layoutSize.height();
    if (contentHeight <= 0.0) {
        return -1.0;
    }

    if (pageIndex <= 0) {
        return 0.0;
    }
    if (pageIndex >= count) {
        return 1.0;  // bottom of the last page
    }
    if (pageIndex >= m_pageY.size()) {
        return 1.0;  // defensive: layout smaller than expected
    }
    return qBound(0.0, m_pageY[pageIndex] / contentHeight, 1.0);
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

    int pageCount = m_document->pageCount();
    qreal y = documentPt.y();

    // Single column: binary search on page tops.
    if (m_layoutMode == LayoutMode::SingleColumn && !m_pageY.isEmpty()) {
        int low = 0;
        int high = pageCount - 1;
        int candidate = -1;

        while (low <= high) {
            int mid = (low + high) / 2;
            if (y < m_pageY[mid]) {
                high = mid - 1;
            } else {
                candidate = mid;  // starts at or above y
                low = mid + 1;
            }
        }

        if (candidate >= 0 && pageRect(candidate).contains(documentPt)) {
            return candidate;
        }
        return -1;
    }

    // Two columns: binary search on row tops, then test the row's two pages
    // (and the next row's, for edge cases).
    if (!m_pageY.isEmpty()) {
        int numRows = (pageCount + 1) / 2;

        int low = 0;
        int high = numRows - 1;
        int candidateRow = -1;

        while (low <= high) {
            int mid = (low + high) / 2;
            qreal rowY = m_pageY[mid * 2];

            if (y < rowY) {
                high = mid - 1;
            } else {
                candidateRow = mid;
                low = mid + 1;
            }
        }

        for (int row = qMax(0, candidateRow); row <= qMin(numRows - 1, candidateRow + 1); ++row) {
            int leftIdx = row * 2;
            if (pageRect(leftIdx).contains(documentPt)) {
                return leftIdx;
            }
            int rightIdx = leftIdx + 1;
            if (rightIdx < pageCount && pageRect(rightIdx).contains(documentPt)) {
                return rightIdx;
            }
        }
        return -1;
    }

    // Unreachable with a valid layout (it has one entry per page).
    return -1;
}

int ViewportCamera::lastPageWithTopAtOrAbove(qreal documentY) const
{
    if (!m_document || m_document->isEdgeless() || m_document->pageCount() == 0) {
        return -1;
    }
    ensureLayout();
    int low = 0;
    int high = static_cast<int>(m_pageY.size()) - 1;
    int candidate = -1;
    while (low <= high) {
        const int mid = (low + high) / 2;
        if (documentY < m_pageY[mid]) {
            high = mid - 1;
        } else {
            candidate = mid;
            low = mid + 1;
        }
    }
    return candidate;
}

int ViewportCamera::pageWithNearestCenterY(qreal documentY) const
{
    if (!m_document || m_document->isEdgeless() || m_document->pageCount() == 0) {
        return -1;
    }
    const int pageCount = m_document->pageCount();
    auto distance = [&](int p) { return qAbs(documentY - pageRect(p).center().y()); };

    // Page centres only grow from row to row, so the nearest one is in the
    // row containing documentY or in a neighbouring row: the last page whose
    // top is <= documentY, +-1 page (single column) or +-1 row (two columns,
    // 3 pages).
    const int candidate = qMax(0, lastPageWithTopAtOrAbove(documentY));
    const int margin = (m_layoutMode == LayoutMode::SingleColumn) ? 1 : 3;
    const int windowStart = qMax(0, candidate - margin);
    const int windowEnd = qMin(pageCount - 1, candidate + margin);

    // Ascending with strict '<': ties go to the lower page index (in two
    // columns, the left page of a row).
    int best = -1;
    qreal bestDist = std::numeric_limits<qreal>::max();
    for (int p = windowStart; p <= windowEnd; ++p) {
        const qreal d = distance(p);
        if (d < bestDist) {
            bestDist = d;
            best = p;
        }
    }
    return best;
}

int ViewportCamera::nearestPageToPoint(QPointF documentPt) const
{
    // Edgeless documents have no page layout to search
    if (!m_document || m_document->isEdgeless() || m_document->pageCount() == 0) {
        return -1;
    }

    // An exact hit is by definition the nearest page.
    int exact = pageAtPoint(documentPt);
    if (exact >= 0) {
        return exact;
    }

    const int pageCount = m_document->pageCount();

    // Squared distance from the point to a page rect (0 when inside)
    auto distanceSquaredTo = [&](int pageIndex) -> qreal {
        QRectF rect = pageRect(pageIndex);
        qreal dx = qMax(qMax(rect.left() - documentPt.x(), documentPt.x() - rect.right()), 0.0);
        qreal dy = qMax(qMax(rect.top() - documentPt.y(), documentPt.y() - rect.bottom()), 0.0);
        return dx * dx + dy * dy;
    };

    // Search a window around the point: this runs per frame during object
    // drags. Two columns put two pages per row, so the window covers the
    // rows on either side of the candidate.
    const int candidate = qMax(0, lastPageWithTopAtOrAbove(documentPt.y()));
    const int margin = (m_layoutMode == LayoutMode::SingleColumn) ? 1 : 3;
    const int windowStart = qMax(0, candidate - margin);
    const int windowEnd = qMin(pageCount - 1, candidate + margin);

    int best = windowStart;
    qreal bestDist = std::numeric_limits<qreal>::max();
    for (int i = windowStart; i <= windowEnd; ++i) {
        qreal dist = distanceSquaredTo(i);
        if (dist < bestDist) {
            bestDist = dist;
            best = i;
        }
    }
    return best;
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

    QRectF viewRect = visibleRect();
    int pageCount = m_document->pageCount();

    // Single column: binary search for the first page reaching the view, then
    // walk down until pages start below it.
    if (m_layoutMode == LayoutMode::SingleColumn && !m_pageY.isEmpty()) {
        qreal viewTop = viewRect.top();
        qreal viewBottom = viewRect.bottom();

        int low = 0;
        int high = pageCount - 1;
        int firstCandidate = pageCount;  // beyond the last page

        while (low <= high) {
            int mid = (low + high) / 2;
            qreal pageBottom = m_pageY[mid] + m_document->pageSizeAt(mid).height();

            if (pageBottom < viewTop) {
                low = mid + 1;  // entirely above the view
            } else {
                firstCandidate = mid;
                high = mid - 1;
            }
        }

        for (int i = firstCandidate; i < pageCount; ++i) {
            if (m_pageY[i] > viewBottom) {
                break;  // this and all later pages are below the view
            }
            if (pageRect(i).intersects(viewRect)) {
                result.append(i);
            }
        }
        return result;
    }

    // Two columns: the same by rows (a row is as tall as its taller page).
    if (!m_pageY.isEmpty()) {
        qreal viewTop = viewRect.top();
        qreal viewBottom = viewRect.bottom();

        int numRows = (pageCount + 1) / 2;
        int low = 0;
        int high = numRows - 1;
        int firstRow = numRows;  // beyond the last row

        while (low <= high) {
            int mid = (low + high) / 2;
            int pageIdx = mid * 2;
            qreal rowY = m_pageY[pageIdx];

            QSizeF leftSize = m_document->pageSizeAt(pageIdx);
            QSizeF rightSize = (pageIdx + 1 < pageCount) ? m_document->pageSizeAt(pageIdx + 1) : QSizeF();
            qreal rowBottom = rowY + qMax(leftSize.height(), rightSize.height());

            if (rowBottom < viewTop) {
                low = mid + 1;
            } else {
                firstRow = mid;
                high = mid - 1;
            }
        }

        for (int row = firstRow; row < numRows; ++row) {
            int leftIdx = row * 2;
            if (m_pageY[leftIdx] > viewBottom) {
                break;
            }
            if (pageRect(leftIdx).intersects(viewRect)) {
                result.append(leftIdx);
            }
            int rightIdx = leftIdx + 1;
            if (rightIdx < pageCount && pageRect(rightIdx).intersects(viewRect)) {
                result.append(rightIdx);
            }
        }
        return result;
    }

    // Unreachable with a valid layout (it has one entry per page).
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
                CanvasContainer c;
                c.kind = CanvasContainer::Kind::Tile;
                c.tile = {tx, ty};
                c.originDoc = QPointF(tx * tileSize, ty * tileSize);
                c.size = QSizeF(tileSize, tileSize);
                out.append(c);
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
        if (m_layoutMode == LayoutMode::TwoColumn && visible.size() >= 2) {
            // Centre between columns: the visible page whose centre is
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
    ensureLayout();
    if (m_layoutMode != LayoutMode::SingleColumn || m_pageY.isEmpty()) {
        return 0;  // two-column fallback: the first page (rare edge case)
    }

    const int pageCount = m_document->pageCount();
    qreal targetY = viewCenter.y();
    int low = 0;
    int high = pageCount - 1;
    int closestPage = 0;
    while (low <= high) {
        int mid = (low + high) / 2;
        qreal pageCenterY = m_pageY[mid] + m_document->pageSizeAt(mid).height() / 2.0;
        if (pageCenterY < targetY) {
            closestPage = mid;  // this page or later
            low = mid + 1;
        } else {
            high = mid - 1;
        }
    }

    // Check the neighbours for the actual closest.
    int best = closestPage;
    qreal minDist = std::numeric_limits<qreal>::max();
    for (int i = qMax(0, closestPage - 1); i <= qMin(pageCount - 1, closestPage + 1); ++i) {
        qreal dist = qAbs(pageRect(i).center().y() - viewCenter.y());
        if (dist < minDist) {
            minDist = dist;
            best = i;
        }
    }
    return best;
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
                                       qreal minZoom)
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
}

void ViewportCamera::updatePanGesture(ViewGesture& gesture, QPointF panDelta)
{
    // Unclamped while the gesture runs; applyGesture() clamps.
    gesture.targetPan += panDelta;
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
    // The snapshot's origin is the start pan; find the pan that puts that
    // document point where the snapshot's corner is.
    const QPointF origin = gestureFrameRect(gesture, QSizeF()).topLeft();
    m_zoom = gesture.targetZoom;
    m_pan = gesture.startPan - origin / gesture.targetZoom;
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

    QSizeF content = contentSize();

    qreal scrollableWidth = content.width() - viewWidthInDocument();
    if (scrollableWidth > 0) {
        f.horizontal = qBound(0.0, m_pan.x() / scrollableWidth, 1.0);
    }

    qreal scrollableHeight = content.height() - viewHeightInDocument();
    if (scrollableHeight > 0) {
        f.vertical = qBound(0.0, m_pan.y() / scrollableHeight, 1.0);
    }
    return f;
}

bool ViewportCamera::setHorizontalScrollFraction(qreal fraction)
{
    if (!m_document || m_document->pageCount() == 0) {
        return false;
    }

    fraction = qBound(0.0, fraction, 1.0);

    qreal scrollableWidth = contentSize().width() - viewWidthInDocument();
    if (scrollableWidth <= 0) {
        return false;  // content fits: no horizontal scroll
    }

    qreal newX = fraction * scrollableWidth;
    if (qFuzzyCompare(m_pan.x(), newX)) {
        return false;
    }
    m_pan.setX(newX);
    clampPan();
    return true;
}

bool ViewportCamera::setVerticalScrollFraction(qreal fraction)
{
    if (!m_document || m_document->pageCount() == 0) {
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
