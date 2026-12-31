// ============================================================================
// CoverMaker - Implementation
// ============================================================================

#include "CoverMaker.h"

#include "../../app/Notebooks.h"
#include "../../core/NotebookLibrary.h"

#include <QFileInfo>
#include <QMetaObject>
#include <QTimer>

namespace {
/// A picture that is made when a notebook is closed may be a little older than the notebook
constexpr qint64 kSameTimeSecs = 60;
constexpr int kPauseMs = 40;
} // namespace

CoverMaker::CoverMaker(QObject* parent)
    : QObject(parent)
{
    m_thread.setMaxThreadCount(1);
    m_thread.setThreadPriority(QThread::LowPriority);
}

CoverMaker::~CoverMaker()
{
    m_wanted.clear();
    m_thread.waitForDone();
}

void CoverMaker::want(const NotebookInfo& book)
{
    if (book.documentId.isEmpty() || book.away) {
        return;
    }
    const QString state = book.documentId + QLatin1Char('/') + QString::number(book.lastModified.toSecsSinceEpoch());
    if (m_tried.contains(state)) {
        return;
    }
    const QFileInfo picture(NotebookLibrary::instance()->thumbnailFile(book.documentId));
    if (picture.exists() && picture.lastModified().secsTo(book.lastModified) <= kSameTimeSecs) {
        m_tried.insert(state);
        return;
    }
    for (const Wanted& wanted : std::as_const(m_wanted)) {
        if (wanted.id == book.documentId) {
            return;
        }
    }
    m_wanted.append({book.bundlePath, book.documentId, state});
    if (m_wanted.size() > kMost) {
        m_wanted.removeFirst();  // scrolled past long ago
    }
    if (!m_works) {
        m_works = true;
        QTimer::singleShot(kPauseMs, this, &CoverMaker::next);
    }
}

void CoverMaker::next()
{
    if (m_wanted.isEmpty()) {
        m_works = false;
        NotebookLibrary::instance()->trimThumbnails();
        return;
    }
    const Wanted wanted = m_wanted.takeLast();
    m_tried.insert(wanted.state);
    const QString file = NotebookLibrary::instance()->thumbnailFile(wanted.id);
    m_thread.start([this, wanted, file] {
        const bool done = Notebooks::makePreview(wanted.path, file);
        QMetaObject::invokeMethod(this, [this, wanted, done] {
            if (done) {
                emit made(wanted.path);
            }
            QTimer::singleShot(kPauseMs, this, &CoverMaker::next);
        }, Qt::QueuedConnection);
    });
}
