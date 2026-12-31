// ============================================================================
// HeadingsModel - Implementation
// ============================================================================

#include "HeadingsModel.h"

#include "PagesModel.h"
#include "../../app/AppState.h"
#include "../../core/DarkModeUtils.h"
#include "../../core/Document.h"
#include "../../core/DocumentSession.h"
#include "../../core/DocumentViewport.h"

HeadingsModel::HeadingsModel(AppState* app, PagesModel* pages, QObject* parent)
    : QObject(parent)
    , m_app(app)
    , m_pages(pages)
{
    connect(pages, &PagesModel::notebookChanged, this, &HeadingsModel::forget);
    connect(pages, &PagesModel::notebookChanged, this, &HeadingsModel::chosenChanged);
    connect(pages, &PagesModel::listChanged, this, &HeadingsModel::update);  // others can be reached now
    connect(pages, &PagesModel::bookmarksChanged, this, &HeadingsModel::update);
    m_app->follow(&DocumentViewport::currentPageChanged, this, [this] { findNow(); });
}

void HeadingsModel::show(bool on)
{
    const bool before = isShown();
    m_shown = qMax(0, m_shown + (on ? 1 : -1));
    if (before != isShown()) {
        update();
        emit changed();
    }
}

QString HeadingsModel::notebook() const { return m_app->notebook() ? m_app->notebook()->sessionId() : QString(); }

void HeadingsModel::setChosen(bool chosen)
{
    if (isChosen() != chosen) {
        chosen ? void(m_chosen.insert(notebook())) : void(m_chosen.remove(notebook()));
        emit chosenChanged();
    }
}

QColor HeadingsModel::colorOf(int slot, bool dark) { return DarkModeUtils::sourceAccentColor(slot, dark); }

void HeadingsModel::forget()
{
    m_read = false;
    m_items.clear();
    m_at.clear();
    m_lines.set({});
    update();
}

void HeadingsModel::read()
{
    m_read = true;
    m_items.clear();
    if (const Document* notebook = m_app->isPaged() ? m_app->notebook() : nullptr; notebook && notebook->hasAnyPdfSource()) {
        const QVector<PdfOutlineItem> outline = notebook->aggregatedOutline();
        const bool several = notebook->sourceRuns().size() > 1;
        take(outline, 0, QString(), several, -1);
        if (several) {
            for (Item& item : m_items) {
                item.slot = notebook->paletteSlotForSource(item.source);
            }
        }
    }
}

void HeadingsModel::take(const QVector<PdfOutlineItem>& items, int depth, const QString& path, bool several, int slot)
{
    int number = 0;
    for (const PdfOutlineItem& one : items) {
        const int at = int(m_items.size());
        Item item;
        item.id = path + QLatin1Char('/') + QString::number(number++);
        item.text = one.title.simplified();
        item.source = one.sourceId;
        item.page = one.targetPage;
        item.at = one.targetPosition;
        item.depth = depth;
        item.slot = slot;
        item.open = one.isOpen || depth == 0;
        item.isPdf = several && depth == 0 && one.targetPage < 0;
        m_items.append(item);
        take(one.children, depth + 1, item.id, several, slot);
        m_items[at].next = int(m_items.size());
    }
}

int HeadingsModel::pageOf(const Item& item) const
{
    const Document* notebook = m_app->notebook();
    return notebook && item.page >= 0 ? notebook->notebookPageIndexForSourcePage(item.source, item.page) : -1;
}

void HeadingsModel::update()
{
    if (!isShown()) {
        return;
    }
    const bool before = any();
    if (!m_read) {
        read();
    }
    QList<QVariantMap> lines;
    m_at.clear();
    const QList<QPair<int, QString>> bookmarks = m_pages->bookmarks();
    m_hasBookmarks = !bookmarks.isEmpty();
    for (const auto& [page, name] : bookmarks) {
        lines.append({{QStringLiteral("id"), QStringLiteral("bookmark/%1").arg(m_app->notebook()->pageUuidAt(page))},
                      {QStringLiteral("text"), name}, {QStringLiteral("depth"), 0}, {QStringLiteral("number"), page + 1},
                      {QStringLiteral("more"), false}, {QStringLiteral("open"), false},
                      {QStringLiteral("kind"), QStringLiteral("bookmark")}, {QStringLiteral("slot"), -1}});
        m_at.append(-1);
    }
    const QSet<QString> turned = m_app->notebook() ? m_turned.value(m_app->notebook()->sessionId()) : QSet<QString>();
    for (int i = 0; i < m_items.size();) {
        const Item& item = m_items[i];
        const bool open = item.open != turned.contains(item.id);
        lines.append({{QStringLiteral("id"), item.id}, {QStringLiteral("text"), item.text}, {QStringLiteral("depth"), item.depth},
                      {QStringLiteral("number"), pageOf(item) + 1}, {QStringLiteral("more"), item.next > i + 1},
                      {QStringLiteral("open"), open},
                      {QStringLiteral("kind"), item.isPdf ? QStringLiteral("pdf") : QStringLiteral("heading")},
                      {QStringLiteral("slot"), item.slot}});
        m_at.append(i);
        i = open ? i + 1 : item.next;
    }
    m_lines.set(lines);
    findNow();
    if (before != any()) {
        emit changed();
    }
}

/// The last one at or before the page in use, of the same PDF
void HeadingsModel::findNow()
{
    int now = -1;
    if (const Document* notebook = isShown() && m_app->isPaged() ? m_app->notebook() : nullptr; notebook && !m_items.isEmpty()) {
        QString source;
        int page = -1;
        if (!notebook->pdfBindingWithoutLoading(m_app->page(), source, page)) {
            return;  // a page in between: as before
        }
        int best = -1;
        for (int line = 0; line < m_at.size(); ++line) {
            const Item* item = m_at[line] >= 0 ? &m_items[m_at[line]] : nullptr;
            if (item && item->source == source && item->page >= 0 && item->page <= page && item->page >= best) {
                if (item->page > best || now < 0 || item->page < page) {
                    now = line;
                    best = item->page;
                }
            }
        }
    }
    if (now != m_now) {
        m_now = now;
        emit nowChanged();
    }
}

void HeadingsModel::go(int line)
{
    DocumentViewport* view = m_app->view();
    if (!view || line < 0 || line >= m_at.size()) {
        return;
    }
    const int number = m_lines.maps().at(line).value(QStringLiteral("number")).toInt();
    if (number <= 0) {
        if (m_lines.maps().at(line).value(QStringLiteral("more")).toBool()) {
            toggle(line);
        }
        return;
    }
    const QPointF at = m_at[line] >= 0 ? m_items[m_at[line]].at : QPointF(-1, -1);
    if (at.x() >= 0 || at.y() >= 0) {
        view->scrollToPositionOnPage(number - 1, at);
    } else {
        view->scrollToPage(number - 1);
    }
}

void HeadingsModel::toggle(int line)
{
    const int at = m_at.value(line, -1);
    if (at < 0 || !m_app->notebook()) {
        return;
    }
    QSet<QString>& turned = m_turned[m_app->notebook()->sessionId()];
    const QString id = m_items[at].id;
    if (!turned.remove(id)) {
        turned.insert(id);
    }
    update();
}
