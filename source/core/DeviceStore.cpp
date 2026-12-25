// ============================================================================
// DeviceStore - Implementation
// ============================================================================

#include "DeviceStore.h"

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
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        qWarning() << "DeviceStore: cannot write" << path << file.errorString();
        return false;
    }
    return true;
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
            s_deviceId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            QDir().mkpath(root());
            writeJson(path, {{QStringLiteral("id"), s_deviceId}});
        }
    }
    return s_deviceId;
}

QString folder(const QString& notebookId, const QString& bundlePath, bool create)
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
    const QStringList others = QDir(all).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& name : others) {
        const QString other = all + QLatin1Char('/') + name;
        const QString otherPlace = readJson(placeFile(other)).value(QStringLiteral("path")).toString();
        if (!QFileInfo::exists(otherPlace) && QDir().rename(other, path)) {
            writeJson(placeFile(path), {{QStringLiteral("path"), place}});
            return path;
        }
    }
    if (!create) {
        return {};
    }
    if (!QDir().mkpath(path) || !writeJson(placeFile(path), {{QStringLiteral("path"), place}})) {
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
        writeJson(placeFile(target), {{QStringLiteral("path"), cleanPlace(to)}});
    } else {
        qWarning() << "DeviceStore: cannot move" << source << "to" << target;
    }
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

void removeExpiredCopies()
{
    // Without the lock, as deleting may take a while
    const QDateTime limit = QDateTime::currentDateTime().addDays(-kOldCopyDays);
    const QDir all(root());
    const QStringList ids = all.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& id : ids) {
        const QDir places(all.filePath(id));
        const QStringList names = places.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString& name : names) {
            const QDir copies(places.filePath(name) + QLatin1Char('/') + QLatin1String(kOldCopyFolder));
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
}

} // namespace DeviceStore
