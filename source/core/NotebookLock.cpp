// ============================================================================
// NotebookLock - Implementation
// ============================================================================

#include "NotebookLock.h"

#include "DeviceStore.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QLockFile>
#include <QMutex>
#include <QMutexLocker>

struct NotebookLock::File {
    explicit File(const QString& path) : lock(path) { lock.setStaleLockTime(0); }  // it may be open for days
    QLockFile lock;
};

namespace {

QMutex s_mutex;
QHash<QString, std::weak_ptr<NotebookLock>> s_held;  // by the path of the lock

/// The same for all ways to write the path, also if there is nothing yet.
QString lockPath(const QString& bundlePath)
{
    const QFileInfo info(QDir::cleanPath(QFileInfo(bundlePath).absoluteFilePath()));
    QString place = info.canonicalFilePath();
    if (place.isEmpty()) {
        const QString folder = QFileInfo(info.path()).canonicalFilePath();
        place = (folder.isEmpty() ? info.path() : folder) + QLatin1Char('/') + info.fileName();
    }
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    place = place.toLower();
#endif
    const QByteArray hash = QCryptographicHash::hash(place.toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
    return DeviceStore::root() + QStringLiteral("/locks/") + QString::fromLatin1(hash) + QStringLiteral(".lock");
}

} // namespace

NotebookLock::Held NotebookLock::take(const QString& bundlePath, int waitMs)
{
    const QString path = lockPath(bundlePath);
    const auto held = [&path]() -> Held {
        const QMutexLocker lock(&s_mutex);
        return s_held.value(path).lock();
    };
    if (Held own = held()) {
        return own;
    }
    Held lock(new NotebookLock);
    QDir().mkpath(QFileInfo(path).path());
    lock->m_file = std::make_unique<File>(path);
    // Without the mutex, as this may wait
    if (!lock->m_file->lock.tryLock(waitMs)) {
        if (lock->m_file->lock.error() == QLockFile::LockFailedError) {
            lock->m_file.reset();
            return held();  // another thread may have been faster
        }
        qWarning() << "NotebookLock: cannot lock" << bundlePath << lock->m_file->lock.error();
    }
    const QMutexLocker guard(&s_mutex);
    s_held.removeIf([](const auto& entry) { return entry.value().expired(); });
    s_held.insert(path, lock);
    return lock;
}

NotebookLock::~NotebookLock() = default;
