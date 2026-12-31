// ============================================================================
// StorageCare - Implementation
// ============================================================================

#include "StorageCare.h"

#include "DeviceStore.h"
#include "NotebookFile.h"
#include "NotebookHistory.h"
#include "../platform/BackgroundThread.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QMutex>
#include <QMutexLocker>
#include <QStorageInfo>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <limits>
#include <vector>

namespace {

constexpr qint64 kMB = 1024 * 1024;
constexpr int kStartMs = 20 * 1000;  // not while the app starts
constexpr int kEveryMs = 60 * 60 * 1000;

QMutex s_mutex;  // one at a time

qint64 sizeOf(const QString& folder)
{
    qint64 size = 0;
    QDirIterator it(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        size += it.fileInfo().size();
    }
    return size;
}

QStringList historyFolders()
{
    QStringList folders;
    const QStringList places = DeviceStore::allFolders();
    for (const QString& place : places) {
        const QString folder = place + QLatin1Char('/') + QLatin1String(NotebookHistory::kFolder);
        if (QFileInfo::exists(folder)) {
            folders.append(folder);
        }
    }
    return folders;
}

/// Drops the oldest versions, whichever notebook they are of. Returns how much that freed.
qint64 shrinkHistory(qint64 bytes)
{
    const QStringList folders = historyFolders();
    std::vector<std::pair<qint64, qint64>> costs;
    for (const QString& folder : folders) {
        const auto some = NotebookHistory::costs(folder);
        costs.insert(costs.end(), some.cbegin(), some.cend());
    }
    std::sort(costs.begin(), costs.end());
    qint64 until = 0;
    qint64 freed = 0;
    for (const auto& [time, size] : costs) {
        if (freed >= bytes) {
            break;
        }
        until = time;
        freed += size;
    }
    if (freed > 0) {
        for (const QString& folder : folders) {
            NotebookHistory::dropUntil(folder, until);
        }
    }
    return freed;
}

/// The nearest folder above that exists: the disk is asked for it.
QString existing(QString path)
{
    while (!path.isEmpty() && !QFileInfo::exists(path)) {
        const QString above = QFileInfo(path).path();
        if (above == path) {
            break;
        }
        path = above;
    }
    return path;
}

} // namespace

namespace StorageCare {

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_HARMONY)
Limits limits{200 * kMB, 300 * kMB};
#else
Limits limits{500 * kMB, 300 * kMB};
#endif

std::function<qint64(const QString&)> freeBytes = [](const QString& path) {
    const QStorageInfo storage(existing(path));
    // Unknown on some network drives
    return storage.isValid() && storage.bytesAvailable() >= 0 ? storage.bytesAvailable()
                                                              : std::numeric_limits<qint64>::max();
};

void clean(qint64 now)
{
    const QMutexLocker lock(&s_mutex);
    DeviceStore::removeExpiredCopies();
    DeviceStore::removeGone(now);
    const QStringList folders = historyFolders();
    for (const QString& folder : folders) {
        NotebookHistory::thinOut(folder, now);
    }
    const qint64 tooMuch = std::max(sizeOf(DeviceStore::root()) - limits.most,
                                    limits.leastFree - freeBytes(DeviceStore::root()));
    if (tooMuch > 0) {
        shrinkHistory(tooMuch);
    }
}

bool makeRoom(const QString& path, qint64 bytes)
{
    if (QStorageInfo(existing(path)).device() != QStorageInfo(existing(DeviceStore::root())).device()) {
        return false;
    }
    const QMutexLocker lock(&s_mutex);
    return shrinkHistory(bytes) > 0;
}

Sizes sizes()
{
    Sizes sizes;
    const QStringList places = DeviceStore::allFolders();
    for (const QString& place : places) {
        sizes.history += sizeOf(place + QLatin1Char('/') + QLatin1String(NotebookHistory::kFolder));
        sizes.oldCopies += sizeOf(place + QLatin1Char('/') + QLatin1String(DeviceStore::kOldCopyFolder));
    }
    sizes.other = sizeOf(DeviceStore::root()) - sizes.history - sizes.oldCopies;
    return sizes;
}

void clearHistory()
{
    const QMutexLocker lock(&s_mutex);
    const QStringList folders = historyFolders();
    for (const QString& folder : folders) {
        NotebookHistory::dropUntil(folder, std::numeric_limits<qint64>::max());
    }
}

void start()
{
    static QTimer* timer = nullptr;
    if (timer) {
        return;
    }
    timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, qApp, [] {
        static QThread* running = nullptr;
        if (running) {
            return;
        }
        timer->start(kEveryMs);
        running = QThread::create([] {
            BackgroundThread::giveWay();
            clean(QDateTime::currentMSecsSinceEpoch());
        });
        QObject::connect(running, &QThread::finished, qApp, [] {
            running->deleteLater();
            running = nullptr;
        });
        // The app doesn't quit in the middle of it
        QObject::connect(qApp, &QCoreApplication::aboutToQuit, running,
                         [thread = running] { thread->wait(); }, Qt::DirectConnection);
        running->start(QThread::LowPriority);
    });
    timer->start(kStartMs);
}

QStringList leftovers(const QString& folder, const QDateTime& before)
{
    QStringList found;
    const uint owner = QFileInfo(QDir::homePath()).ownerId();
    const QFileInfoList folders = QDir(folder).entryInfoList(
        {QStringLiteral("speedynote_edgeless_*"), QStringLiteral("speedynote_paged_*")},
        QDir::Dirs | QDir::NoSymLinks | QDir::Writable);
    for (const QFileInfo& info : folders) {
        const QString path = info.absoluteFilePath();
        // On Linux, everybody uses the same folder. And 1.x may just be running.
        if (info.ownerId() != owner || info.lastModified() > before || NotebookFile::lastChanged(path) > before) {
            continue;
        }
        const NotebookFile::Contents contents = NotebookFile::read(path);
        // Damaged is not the same as empty
        const bool isEmpty = contents.status == NotebookFile::Contents::Status::None
            || (contents.ok() && contents.json.value(QLatin1String("pdfs")).toArray().isEmpty());
        const auto has = [&path](const char* name) {
            return QDirIterator(path + QLatin1Char('/') + QLatin1String(name), QDir::Files,
                                QDirIterator::Subdirectories).hasNext();
        };
        if (isEmpty && !has("tiles") && !has("pages") && !has("assets")) {
            QDir(path).removeRecursively();
        } else if (contents.ok()) {
            found.append(path);
        }
    }
    return found;
}

} // namespace StorageCare
