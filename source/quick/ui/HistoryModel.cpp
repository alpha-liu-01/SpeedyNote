// ============================================================================
// HistoryModel - Implementation
// ============================================================================

#include "HistoryModel.h"

#include "AppWindow.h"
#include "Talk.h"
#include "../../app/AppState.h"
#include "../../core/Document.h"
#include "../../core/DocumentViewport.h"
#include "../../library/NotebookPreview.h"

#include <QDateTime>
#include <QFutureWatcher>
#include <QLocale>
#include <QQuickImageProvider>
#include <QtConcurrent>

namespace {
constexpr int kPictureWidth = 1000;  // pixels
constexpr qreal kCanvasExtent = 2.0 * Document::EDGELESS_TILE_SIZE;
}

/// It has only the one that is shown.
class HistoryModel::Provider final : public QQuickImageProvider {
public:
    explicit Provider(HistoryModel* model)
        : QQuickImageProvider(QQuickImageProvider::Image)
        , m_model(model)
    {
    }
    QImage requestImage(const QString&, QSize* size, const QSize&) override
    {
        const QImage image = m_model ? m_model->m_shown.image : QImage();
        if (size) {
            *size = image.size();
        }
        return image.isNull() ? QImage(1, 1, QImage::Format_ARGB32_Premultiplied) : image;
    }

private:
    QPointer<HistoryModel> m_model;
};

HistoryModel::HistoryModel(AppWindow* window, AppState* app, Talk* talk, QObject* parent)
    : QObject(parent)
    , m_window(window)
    , m_app(app)
    , m_talk(talk)
{
    m_thread.setMaxThreadCount(1);
}

HistoryModel::~HistoryModel()
{
    ++*m_turn;
    m_thread.waitForDone();
}

QQuickImageProvider* HistoryModel::provider() { return new Provider(this); }

QString HistoryModel::timeText(qint64 time)
{
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(time);
    const QString clock = QLocale().toString(at.time(), QLocale::ShortFormat);
    const qint64 days = at.date().daysTo(QDate::currentDate());
    if (days == 0) {
        return tr("Today, %1").arg(clock);
    }
    if (days == 1) {
        return tr("Yesterday, %1").arg(clock);
    }
    return QStringLiteral("%1, %2").arg(QLocale().toString(at.date(), QLocale::ShortFormat), clock);
}

QString HistoryModel::kindText(NotebookHistory::Kind kind)
{
    switch (kind) {
    case NotebookHistory::Kind::Opened: return tr("When you opened it");
    case NotebookHistory::Kind::BeforeRestore: return tr("Before you went back to an earlier one");
    case NotebookHistory::Kind::Elsewhere: return tr("Changed by another device or program");
    case NotebookHistory::Kind::BeforeMerge: return tr("Before it was merged with another copy");
    case NotebookHistory::Kind::OtherCopy: return tr("The other copy, before it was merged");
    case NotebookHistory::Kind::Saved: break;
    }
    return {};
}

void HistoryModel::begin()
{
    Document* notebook = m_app->notebook();
    if (!notebook) {
        return;
    }
    const DocumentViewport& view = *m_app->view();
    // What is on the page right now is one of the versions as well
    notebook->finishSaving();
    m_id = notebook->id;
    m_path = m_window->path();
    m_pageId = notebook->isEdgeless() ? QString() : notebook->pageUuidAt(view.currentPageIndex());
    m_center = view.visibleRect().center();
    m_mayRestore = !notebook->isReadOnly();
    m_history = std::make_unique<NotebookHistory>(m_id, m_path);
    m_ofPage = isPaged();
    m_wanted.clear();
    m_shown = {};
    readPoints();
}

void HistoryModel::end()
{
    ++*m_turn;  // nobody waits for it any more
    m_points.clear();
    m_shown = {};
    m_at = -1;
    m_loading = false;
}

void HistoryModel::setOfPage(bool ofPage)
{
    if (m_ofPage != ofPage && isPaged()) {
        m_ofPage = ofPage;
        m_wanted.clear();
        readPoints();
    }
}

void HistoryModel::readPoints()
{
    m_points = m_ofPage ? m_history->pointsOf(QStringLiteral("pages/") + m_pageId) : m_history->points();
    std::reverse(m_points.begin(), m_points.end());
    m_at = m_points.isEmpty() ? -1 : 0;
    emit changed();
    draw();
}

QVariantList HistoryModel::points() const
{
    QVariantList list;
    for (const NotebookHistory::Point& point : m_points) {
        list.append(QVariantMap{{QStringLiteral("when"), timeText(point.time)}, {QStringLiteral("why"), kindText(point.kind)}});
    }
    return list;
}

void HistoryModel::setAt(int at)
{
    if (at != m_at && at >= 0 && at < m_points.size()) {
        m_at = at;
        emit changed();
        draw();
    }
}

void HistoryModel::turn(int by)
{
    const int to = m_shown.index + by;
    if (!m_ofPage && to >= 0 && to < m_shown.pages.size()) {
        m_shown.index = to;
        m_wanted = m_shown.pages.at(to);
        draw();
    }
}

QString HistoryModel::picture() const
{
    return m_shown.image.isNull() ? QString() : QStringLiteral("image://version/%1").arg(m_turn->load());
}

void HistoryModel::draw()
{
    const int turn = ++*m_turn;
    m_loading = m_at >= 0;
    if (!m_loading) {
        m_shown = {};
        emit pictureChanged();
        return;
    }
    emit pictureChanged();
    auto* watcher = new QFutureWatcher<Shown>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, turn] {
        watcher->deleteLater();
        if (turn == *m_turn && watcher->future().resultCount() > 0) {
            m_shown = watcher->result();
            m_loading = false;
            emit pictureChanged();
        }
    });
    watcher->setFuture(QtConcurrent::run(&m_thread, [history = *m_history, id = m_id, path = m_path, point = m_points.at(m_at).time,
                                                     wanted = m_wanted.isEmpty() ? m_pageId : m_wanted, before = m_shown.index,
                                                     center = m_center, turn, latest = m_turn] {
        if (turn != *latest) {
            return Shown();
        }
        const NotebookPreview::Version version(history, id, path, point);
        Shown shown;
        if (wanted.isEmpty()) {
            shown.image = version.canvas(center, kCanvasExtent, kPictureWidth, 1.0).toImage();
            return shown;
        }
        shown.pages = version.pages();
        // If it wasn't there yet, the place where it is now
        const qsizetype index = shown.pages.indexOf(wanted);
        shown.index = index >= 0 ? int(index) : qBound(0, before, qMax(0, int(shown.pages.size()) - 1));
        if (!shown.pages.isEmpty()) {
            shown.image = version.page(shown.pages.at(shown.index), kPictureWidth, 1.0).toImage();
        }
        return shown;
    }));
}

void HistoryModel::restorePage()
{
    if (m_mayRestore && m_at >= 0 && !m_loading && !m_shown.pages.isEmpty()) {
        const qint64 point = m_points.at(m_at).time;
        const QString page = m_shown.pages.at(m_shown.index);
        m_talk->close();
        m_window->restoreVersion(point, page);
    }
}

void HistoryModel::restoreNotebook()
{
    if (!m_mayRestore || m_at < 0) {
        return;
    }
    const qint64 point = m_points.at(m_at).time;
    m_talk->ask(tr("Go back to the version of %1?").arg(timeText(point)),
                tr("The whole notebook gets what it had then. What you have now stays in the history."),
                {tr("Restore")}, [this, point](int button) {
                    if (button == 0) {
                        m_talk->close();  // the history itself
                        m_window->restoreVersion(point, QString());
                    }
                });
}
