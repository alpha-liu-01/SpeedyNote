// ============================================================================
// PdfsModel - Implementation
// ============================================================================

#include "PdfsModel.h"

#include "AppWindow.h"
#include "Shelf.h"
#include "Talk.h"
#include "../../app/AppState.h"
#include "../../core/Document.h"
#include "../../platform/PlatformServices.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLocale>
#include <QPointer>
#include <QtConcurrent>

#include <algorithm>

PdfsModel::PdfsModel(AppWindow* window, AppState* app, Talk* talk, QObject* parent)
    : QObject(parent)
    , m_window(window)
    , m_app(app)
    , m_talk(talk)
{
}

void PdfsModel::look()
{
    const auto stateOf = [](PdfSourceHealthStatus status) {
        switch (status) {
        case PdfSourceHealthStatus::AvailableExternal: return tr("There");
        case PdfSourceHealthStatus::AvailableRelative: return tr("There, next to the notebook");
        case PdfSourceHealthStatus::AvailableBundled: return tr("A copy is in the notebook");
        case PdfSourceHealthStatus::AvailableUpdated: return tr("There, but the file has changed");
        case PdfSourceHealthStatus::PartialBundled: return tr("The copy in the notebook isn't complete");
        case PdfSourceHealthStatus::IdentityMismatch: return tr("Another file is in its place");
        case PdfSourceHealthStatus::Unreadable: return tr("It can't be read");
        case PdfSourceHealthStatus::Missing: break;
        }
        return tr("Not found");
    };
    QVariantList list;
    int missing = 0, pages = 0;
    QString name;
    const Document* notebook = m_app->notebook();
    if (notebook && notebook->hasAnyPdfSource()) {
        QVector<PdfSourceHealth> all = notebook->pdfSourceHealthSnapshot();
        std::stable_sort(all.begin(), all.end(), [](const PdfSourceHealth& a, const PdfSourceHealth& b) {
            return a.requiresRepair() && !b.requiresRepair();
        });
        for (const PdfSourceHealth& one : std::as_const(all)) {
            QString place = one.activePath;
            if (const PdfSource* source = notebook->pdfSourceById(one.sourceId); place.isEmpty() && source) {
                place = !source->path.isEmpty() ? source->path : source->relativePath;
            }
            const bool ok = !one.requiresRepair();
            if (!ok) {
                ++missing;
                pages += one.unavailablePages;
                name = one.title;
            }
            list.append(QVariantMap{
                {QStringLiteral("id"), one.sourceId},
                {QStringLiteral("name"), one.title},
                {QStringLiteral("state"), stateOf(one.status)},
                {QStringLiteral("ok"), ok},
                {QStringLiteral("pages"), one.unavailablePages > 0
                     ? tr("%1 of %2 pages can't be shown").arg(one.unavailablePages).arg(one.referencedPages)
                     : tr("%n page(s)", nullptr, one.referencedPages)},
                {QStringLiteral("place"), QDir::toNativeSeparators(place)},
                {QStringLiteral("there"), !one.activePath.isEmpty()}});
        }
    }
    const QString notice = missing == 0 ? QString()
        : missing == 1 ? tr("The PDF \"%1\" isn't found. %n page(s) are shown without it.", nullptr, pages).arg(name)
                       : tr("%1 PDFs aren't found. %n page(s) are shown without them.", nullptr, pages).arg(missing);
    if (m_list != list || m_notice != notice) {
        m_list = list;
        m_missing = missing;
        m_notice = notice;
        emit changed();
    }
}

Document* PdfsModel::notebook(const QString& session) const
{
    Document* now = m_app->notebook();
    return now && now->sessionId() == session ? now : nullptr;
}

void PdfsModel::locate(const QString& id)
{
    const Document* now = m_app->notebook();
    if (!now) {
        return;
    }
    const PdfSource* source = now->pdfSourceById(id);
    QString folder = source ? QFileInfo(source->path).absolutePath() : QString();
    if (folder.isEmpty() || !QDir(folder).exists()) {
        folder = QDir::homePath();
    }
    PlatformServices::instance().pickPdf(tr("Where is the PDF?"), folder,
        [self = QPointer<PdfsModel>(this), session = now->sessionId(), id](const QString& file, const QString&) {
            if (self && !file.isEmpty()) {
                self->use(session, id, file);
            }
        });
}

void PdfsModel::use(const QString& session, const QString& id, const QString& path)
{
    Document* now = notebook(session);
    if (!now) {
        return;
    }
    using Result = Document::SourceCandidateProbe::Result;
    const Document::SourceCandidateProbe probe = now->probeSourceCandidate(id, path);
    if (probe.result == Result::Unreadable || probe.result == Result::InvalidTarget) {
        m_talk->tell(tr("The PDF can't be opened"), QDir::toNativeSeparators(path));
        return;
    }
    if (probe.result == Result::Match) {
        link(now, id, path, false);
        return;
    }
    // Saved by another program it isn't the same any more, though it may look the same
    const PdfSource* source = now->pdfSourceById(id);
    QStringList facts;
    if (source && source->pageCount > 0) {
        facts += tr("Pages: %1 before, %2 in this file").arg(source->pageCount).arg(probe.pageCount);
    }
    if (source && source->size > 0) {
        facts += tr("Size: %1 before, %2 now").arg(QLocale().formattedDataSize(source->size), QLocale().formattedDataSize(probe.size));
    }
    m_talk->ask(tr("This isn't the same file"),
                tr("It can be used if another program has only saved it again. With other pages in it, your writing would be "
                   "on the wrong ones.") + (facts.isEmpty() ? QString() : QStringLiteral("\n\n") + facts.join(QLatin1Char('\n'))),
                {tr("Use it anyway")}, [this, session, id, path](int button) {
                    if (Document* same = button == 0 ? notebook(session) : nullptr) {
                        link(same, id, path, true);
                    }
                });
}

void PdfsModel::link(Document* now, const QString& id, const QString& path, bool another)
{
    m_window->aboutToChangePdfs();
    const bool done = now->locateSource(id, path, another);
    m_window->pdfsChanged(now);
    if (!done) {
        m_talk->tell(tr("The PDF can't be used"), QDir::toNativeSeparators(path));
    }
}

void PdfsModel::retry(const QString& id)
{
    if (Document* now = m_app->notebook()) {
        m_window->aboutToChangePdfs();
        now->retryPdfSource(id);
        m_window->pdfsChanged(now);
        if (m_missing > 0) {
            m_talk->say(tr("It still isn't found."));
        }
    }
}

void PdfsModel::showFile(const QString& id)
{
    if (const QString path = m_app->notebook() ? m_app->notebook()->pdfPathForSource(id) : QString(); !path.isEmpty()) {
        PlatformServices::instance().showInFileManager(path);
    }
}

void PdfsModel::locateInFolder()
{
    struct Missing {
        QString id;
        QString hash;
        qint64 size = 0;
    };
    const Document* now = m_app->notebook();
    if (!now) {
        return;
    }
    QList<Missing> wanted;
    const QVector<PdfSourceHealth> all = now->pdfSourceHealthSnapshot();
    for (const PdfSourceHealth& one : all) {
        // Without a hash nobody can tell whether it is the same
        if (const PdfSource* source = now->pdfSourceById(one.sourceId); one.requiresRepair() && source && !source->hash.isEmpty()) {
            wanted.append({one.sourceId, source->hash, source->size});
        }
    }
    Shelf::chooseFolder(this, tr("Where are the PDFs?"), QDir::homePath(), [this, session = now->sessionId(), wanted](const QString& folder) {
        const int work = m_talk->beginWork(tr("Looking for the PDFs"));
        using Found = QHash<QString, QString>;
        auto* watcher = new QFutureWatcher<Found>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, session, work] {
            watcher->deleteLater();
            m_talk->endWork(work);
            Document* same = notebook(session);
            const Found found = watcher->result();
            int done = 0;
            if (same && !found.isEmpty()) {
                m_window->aboutToChangePdfs();
                for (auto it = found.cbegin(); it != found.cend(); ++it) {
                    done += same->locateSource(it.key(), it.value());
                }
                m_window->pdfsChanged(same);
            }
            m_talk->say(done > 0 ? tr("%n PDF(s) found.", nullptr, done) : tr("None of them is in this folder."));
        });
        // Files may be large, and there may be many
        watcher->setFuture(QtConcurrent::run([folder, wanted] {
            Found found;
            QHash<QString, QString> hashes;
            const QFileInfoList files = QDir(folder).entryInfoList({QStringLiteral("*.pdf")}, QDir::Files | QDir::Readable);
            for (const Missing& one : wanted) {
                for (const QFileInfo& file : files) {
                    if (one.size > 0 && one.size != file.size()) {
                        continue;
                    }
                    const QString path = file.absoluteFilePath();
                    if (!hashes.contains(path)) {
                        hashes.insert(path, Document::computePdfHash(path));
                    }
                    if (hashes.value(path) == one.hash) {
                        found.insert(one.id, path);
                        break;
                    }
                }
            }
            return found;
        }));
    });
}
