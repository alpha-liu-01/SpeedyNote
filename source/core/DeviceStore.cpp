// ============================================================================
// DeviceStore - Implementation
// ============================================================================

#include "DeviceStore.h"

#include "../platform/Patiently.h"
#include "NewId.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QRecursiveMutex>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QUuid>

namespace {

// Batch exports open notebooks on their own thread
QRecursiveMutex s_mutex;
QString s_root;
QString s_deviceId;

QJsonObject readJson(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object()
                                          : QJsonObject();
}

bool writeData(const QString& path, const QByteArray& data)
{
    const bool written = patiently([&] {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
    });
    if (!written) {
        qWarning() << "DeviceStore: cannot write" << path;
    }
    return written;
}

bool writeJson(const QString& path, const QJsonObject& json)
{
    return writeData(path, QJsonDocument(json).toJson(QJsonDocument::Indented));
}

QString shortHash(const QString& text)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
}

QString cleanPlace(const QString& bundlePath)
{
    return QDir::cleanPath(QFileInfo(bundlePath).absoluteFilePath());
}

QString folderOfId(const QString& notebookId)
{
    // The id comes from a file. As a folder name it has to be a harmless one.
    const QUuid uuid = QUuid::fromString(notebookId);
    return DeviceStore::root() + QLatin1Char('/')
        + (uuid.isNull() ? shortHash(notebookId) : uuid.toString(QUuid::WithoutBraces));
}

QString placeFile(const QString& folder)
{
    return folder + QStringLiteral("/place.json");
}

/// place.json for a notebook that is there.
QJsonObject placeOf(const QString& bundlePath)
{
    const QString place = cleanPlace(bundlePath);
    QString there = place;
    while (!QFileInfo::exists(there) && QFileInfo(there).path() != there) {
        there = QFileInfo(there).path();  // it is only about to be saved
    }
    return {{QStringLiteral("path"), place},
            {QStringLiteral("disk"), QStorageInfo(there).rootPath()},
            {QStringLiteral("home"), QDir::homePath()}};
}

QString pathOf(const QJsonObject& place)
{
    const QString path = place.value(QStringLiteral("path")).toString();
    // With an update, iOS gives the app a new folder
    const QString home = place.value(QStringLiteral("home")).toString();
    if (!home.isEmpty() && path.startsWith(home + QLatin1Char('/')) && !QFileInfo::exists(path)) {
        return QDir::homePath() + path.mid(home.size());
    }
    return path;
}

enum class Presence { There, Gone, Unknown };

/// Whether there is still something at that place.
Presence presenceOf(const QJsonObject& place)
{
    const QString path = pathOf(place);
    if (path.isEmpty()) {
        return Presence::Gone;
    }
    if (QFileInfo::exists(path)) {
        return Presence::There;
    }
    QString above = path;
    while (!QFileInfo::exists(above)) {
        const QString next = QFileInfo(above).path();
        if (next == above) {
            return Presence::Unknown;  // a drive letter, or a computer in the network
        }
        above = next;
    }
    const QString disk = place.value(QStringLiteral("disk")).toString();
    return disk.isEmpty() || QStorageInfo(above).rootPath() == disk ? Presence::Gone : Presence::Unknown;
}

} // namespace

namespace DeviceStore {

QString root()
{
    const QMutexLocker lock(&s_mutex);
    return !s_root.isEmpty()
        ? s_root
        : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/devicestore");
}

void setRoot(const QString& path)
{
    const QMutexLocker lock(&s_mutex);
    s_root = path;
    s_deviceId.clear();
}

QString deviceId()
{
    const QMutexLocker lock(&s_mutex);
    if (s_deviceId.isEmpty()) {
        const QString path = root() + QStringLiteral("/device.json");
        s_deviceId = readJson(path).value(QStringLiteral("id")).toString();
        if (s_deviceId.isEmpty()) {
            s_deviceId = NewId::make();
            QDir().mkpath(root());
            writeJson(path, {{QStringLiteral("id"), s_deviceId}});
        }
    }
    return s_deviceId;
}

QString folder(const QString& notebookId, const QString& bundlePath, bool create, bool mayHaveMoved)
{
    if (notebookId.isEmpty() || bundlePath.isEmpty()) {
        return {};
    }
    const QMutexLocker lock(&s_mutex);
    const QString place = cleanPlace(bundlePath);
    const QString all = folderOfId(notebookId);
    const QString path = all + QLatin1Char('/') + shortHash(place);
    if (QFileInfo::exists(path)) {
        return path;
    }
    // Moved by hand, or by an iOS update, which gives the app a new folder
    const QStringList others = mayHaveMoved ? QDir(all).entryList(QDir::Dirs | QDir::NoDotAndDotDot) : QStringList();
    for (const QString& name : others) {
        const QString other = all + QLatin1Char('/') + name;
        // Also if its drive isn't there: it may be the same one with another letter
        const QString otherPlace = pathOf(readJson(placeFile(other)));
        if ((otherPlace == place || !QFileInfo::exists(otherPlace)) && QDir().rename(other, path)) {
            writeJson(placeFile(path), placeOf(place));
            return path;
        }
    }
    if (!create) {
        return {};
    }
    if (!QDir().mkpath(path) || !writeJson(placeFile(path), placeOf(place))) {
        return {};
    }
    return path;
}

QJsonObject view(const QString& notebookId, const QString& bundlePath)
{
    const QMutexLocker lock(&s_mutex);
    const QString path = folder(notebookId, bundlePath, false);
    return path.isEmpty() ? QJsonObject() : readJson(path + QStringLiteral("/view.json"));
}

QDateTime viewTime(const QString& notebookId, const QString& bundlePath)
{
    const QMutexLocker lock(&s_mutex);
    const QString path = folder(notebookId, bundlePath, false);
    return QFileInfo(path + QStringLiteral("/view.json")).lastModified();
}

bool saveView(const QString& notebookId, const QString& bundlePath, const QJsonObject& view)
{
    const QMutexLocker lock(&s_mutex);
    const QString path = folder(notebookId, bundlePath, true);
    return !path.isEmpty() && writeJson(path + QStringLiteral("/view.json"), view);
}

// Reading and writing without the lock: these may be large, and the GUI thread
// must not wait for them.
QByteArray index(const QString& notebookId, const QString& bundlePath)
{
    const QString path = folder(notebookId, bundlePath, false);
    QFile file(path + QStringLiteral("/index.json"));
    return !path.isEmpty() && file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool saveIndex(const QString& notebookId, const QString& bundlePath, const QByteArray& data)
{
    const QString path = folder(notebookId, bundlePath, true);
    return !path.isEmpty() && writeData(path + QStringLiteral("/index.json"), data);
}

void moved(const QString& notebookId, const QString& from, const QString& to)
{
    const QMutexLocker lock(&s_mutex);
    const QString all = folderOfId(notebookId);
    const QString source = all + QLatin1Char('/') + shortHash(cleanPlace(from));
    const QString target = all + QLatin1Char('/') + shortHash(cleanPlace(to));
    if (notebookId.isEmpty() || source == target || !QFileInfo::exists(source)) {
        return;
    }
    QDir(target).removeRecursively();  // of a notebook that was there before
    if (QDir().rename(source, target)) {
        writeJson(placeFile(target), placeOf(to));
    } else {
        qWarning() << "DeviceStore: cannot move" << source << "to" << target;
    }
}

bool isGone(const QString& notebookId, const QString& bundlePath)
{
    const QString place = cleanPlace(bundlePath);
    QJsonObject known = readJson(placeFile(folderOfId(notebookId) + QLatin1Char('/') + shortHash(place)));
    if (known.isEmpty()) {
        // Never opened here
        return QFileInfo::exists(QFileInfo(place).path()) && !QFileInfo::exists(place);
    }
    return presenceOf(known) == Presence::Gone;
}

void remove(const QString& notebookId, const QString& bundlePath)
{
    if (notebookId.isEmpty() || bundlePath.isEmpty()) {
        return;
    }
    const QMutexLocker lock(&s_mutex);
    const QString all = folderOfId(notebookId);
    QDir(all + QLatin1Char('/') + shortHash(cleanPlace(bundlePath))).removeRecursively();
    QDir().rmdir(all);  // only if nothing else is in it
}

QString oldCopy(const QString& notebookId, const QString& bundlePath)
{
    const QMutexLocker lock(&s_mutex);
    const QString path = folder(notebookId, bundlePath, false);
    if (path.isEmpty()) {
        return {};
    }
    const QDir copies(path + QLatin1Char('/') + QLatin1String(kOldCopyFolder));
    const QStringList names = copies.entryList({QStringLiteral("*.snb")}, QDir::Dirs, QDir::Name);
    return names.isEmpty() ? QString() : copies.filePath(names.last());
}

QStringList allFolders()
{
    QStringList folders;
    const QDir all(root());
    const QStringList ids = all.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& id : ids) {
        const QDir places(all.filePath(id));
        const QStringList names = places.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString& name : names) {
            folders.append(places.filePath(name));
        }
    }
    return folders;
}

void removeGone(qint64 now)
{
    const QString kSince = QStringLiteral("missing_since");
    const QStringList folders = allFolders();
    for (const QString& folder : folders) {
        // Without the lock: a drive in the network may take its time to answer
        const Presence presence = presenceOf(readJson(placeFile(folder)));
        const QMutexLocker lock(&s_mutex);
        QJsonObject place = readJson(placeFile(folder));
        const qint64 since = place.value(kSince).toInteger();
        if (presence != Presence::Gone) {
            if (since != 0) {
                place.remove(kSince);
                writeJson(placeFile(folder), place);
            }
        } else if (since == 0 || since > now) {  // the clock was set back
            if (QFileInfo::exists(folder)) {
                place[kSince] = now;
                writeJson(placeFile(folder), place);
            }
        } else if (now - since >= qint64(kGoneDays) * 24 * 60 * 60 * 1000
                   && presenceOf(place) == Presence::Gone) {
            QDir(folder).removeRecursively();
            QDir().rmdir(QFileInfo(folder).path());  // only if nothing else is in it
        }
    }
}

void removeExpiredCopies()
{
    // Without the lock, as deleting may take a while
    const QDateTime limit = QDateTime::currentDateTime().addDays(-kOldCopyDays);
    const QStringList folders = allFolders();
    for (const QString& folder : folders) {
        const QDir copies(folder + QLatin1Char('/') + QLatin1String(kOldCopyFolder));
        const QFileInfoList found = copies.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo& copy : found) {
            // The folder's own time is when it was made
            if (copy.lastModified() < limit) {
                QDir(copy.filePath()).removeRecursively();
            }
        }
        if (!found.isEmpty()) {
            QDir().rmdir(copies.path());
        }
    }
}

} // namespace DeviceStore
