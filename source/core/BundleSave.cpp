// ============================================================================
// BundleSave - Implementation
// ============================================================================

#include "BundleSave.h"

#include "../platform/BundleFile.h"

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QThread>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <cstdio>
#endif

namespace {

QString stagingPath(const QString& bundle)
{
    return bundle + QLatin1Char('/') + QLatin1String(BundleSave::kFolder);
}

QString notePath(const QString& bundle)
{
    return stagingPath(bundle) + QStringLiteral("/complete.json");
}

/// Moves @p source to @p target, replacing it.
bool replaceFile(const QString& source, const QString& target)
{
    if (!BundleSteps::allow(target)) {
        return false;
    }
#ifdef Q_OS_WIN
    const std::wstring from = QDir::toNativeSeparators(source).toStdWString();
    const std::wstring to = QDir::toNativeSeparators(target).toStdWString();
    // Virus scanners and sync programs keep files open for a moment
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        QThread::msleep(20);
    }
#else
    if (std::rename(QFile::encodeName(source).constData(),
                    QFile::encodeName(target).constData()) == 0) {
        return true;
    }
#endif
    // HarmonyOS refuses to rename in the user's folders. The source stays until
    // the copy is complete, so an interrupted one is made again.
    return BundleSave::copyFile(source, target) && QFile::remove(source);
}

QStringList toList(const QJsonValue& value)
{
    QStringList list;
    const QJsonArray array = value.toArray();
    for (const auto& entry : array) {
        const QString file = entry.toString();
        // The note may come from another device: stay inside the notebook
        if (!file.isEmpty() && QDir::isRelativePath(file)
            && !QDir::cleanPath(file).startsWith(QLatin1String(".."))) {
            list.append(file);
        }
    }
    return list;
}

/// What an unfinished save consists of. Empty without a (whole) note.
QJsonObject readNote(const QString& bundle)
{
    QFile note(notePath(bundle));
    if (!note.exists() || !note.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(note.readAll()).object();
}

} // namespace

bool BundleSave::copyFile(const QString& source, const QString& target)
{
    QFile in(source);
    BundleFile out(target);
    out.setDirectWriteFallback(false);
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly)) {
        return false;
    }
    constexpr qint64 kChunk = 1024 * 1024;
    while (!in.atEnd()) {
        const QByteArray chunk = in.read(kChunk);
        if (chunk.isEmpty() || out.write(chunk) != chunk.size()) {
            out.cancelWriting();
            return false;
        }
    }
    return out.commit();
}

bool BundleSave::copyFolder(const QString& from, const QString& to,
                            const std::function<QString(const QString& file)>& choose)
{
    if (!QDir().mkpath(to)) {
        return false;
    }
    const QDir folder(from);
    QDirIterator it(from, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString file = folder.relativeFilePath(it.next());
        if (file.startsWith(QLatin1String(kFolder) + QLatin1Char('/'))) {
            continue;
        }
        const QString source = choose ? choose(file) : from + QLatin1Char('/') + file;
        if (source.isEmpty()) {
            continue;
        }
        const QString target = to + QLatin1Char('/') + file;
        if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(source, target)) {
            qWarning() << "Cannot copy" << source << "to" << target;
            return false;
        }
        QFile copied(target);
        // A file without write permission would make a copy that can't be changed
        copied.setPermissions(copied.permissions() | QFileDevice::WriteOwner);
        if (!copied.open(QIODevice::ReadWrite)
            || !copied.setFileTime(QFileInfo(source).lastModified(), QFileDevice::FileModificationTime)) {
            qWarning() << "Cannot set the time of" << target;
        }
    }
    return true;
}

bool BundleSave::moveFolder(const QString& from, const QString& to)
{
    if (QFileInfo::exists(to) || !finish(from)) {
        return false;
    }
    if (QDir().rename(from, to)) {
        return true;
    }
    if (!copyFolder(from, to)) {
        QDir(to).removeRecursively();
        return false;
    }
    if (!QDir(from).removeRecursively()) {
        qWarning() << "Moved, but something is left at" << from;
    }
    return true;
}

BundleSave::BundleSave(const QString& bundlePath)
    : m_bundle(bundlePath)
{
}

void BundleSave::write(const QString& file, const QByteArray& data)
{
    m_files.push_back({file, [data] { return data; }, {}});
}

void BundleSave::write(const QString& file, Make make)
{
    m_files.push_back({file, std::move(make), {}});
}

void BundleSave::copy(const QString& source, const QString& file)
{
    m_files.push_back({file, {}, source});
}

void BundleSave::remove(const QString& file)
{
    m_removed.append(file);
}

QStringList BundleSave::files() const
{
    QStringList all = m_removed;
    for (const NewFile& file : m_files) {
        all.append(file.file);
    }
    all.removeDuplicates();
    return all;
}

bool BundleSave::stage(const NewFile& file) const
{
    const QString path = stagingPath(m_bundle) + QLatin1Char('/') + file.file;
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        qWarning() << "BundleSave: no folder for" << path;
        return false;
    }
    if (!file.make) {
        if (!copyFile(file.source, path)) {
            qWarning() << "BundleSave: cannot copy" << file.source << "to" << path;
            return false;
        }
        return true;
    }
    const std::optional<QByteArray> data = file.make();
    if (!data) {
        return false;
    }
    BundleFile out(path);
    out.setDirectWriteFallback(false);
    if (!out.open(QIODevice::WriteOnly) || out.write(*data) != data->size() || !out.commit()) {
        qWarning() << "BundleSave: cannot write" << path << out.errorString();
        return false;
    }
    return true;
}

bool BundleSave::commit()
{
    if (m_files.empty() && m_removed.isEmpty()) {
        return true;
    }
    // A complete save has to be in place before the next one starts. Whatever
    // an incomplete one left is of no use.
    const QString staging = stagingPath(m_bundle);
    if (!finish(m_bundle)
        || (QFileInfo::exists(staging) && !QDir(staging).removeRecursively())) {
        return false;
    }
    const auto fail = [&staging] {
        QDir(staging).removeRecursively();
        return false;
    };
    QJsonArray files;
    for (NewFile& file : m_files) {
        if (!stage(file)) {
            return fail();
        }
        files.append(file.file);
        file.make = nullptr;  // it may hold much memory
    }
    if (m_beforeReplacing) {
        QStringList changing;
        for (const QString& file : std::as_const(m_removed)) {
            if (QFileInfo::exists(m_bundle + QLatin1Char('/') + file)) {
                changing.append(file);
            }
        }
        for (const NewFile& file : m_files) {
            changing.append(file.file);
        }
        changing.removeDuplicates();
        m_beforeReplacing(changing);
    }
    QJsonObject note;
    note[QStringLiteral("files")] = files;
    note[QStringLiteral("removed")] = QJsonArray::fromStringList(m_removed);
    const QByteArray data = QJsonDocument(note).toJson(QJsonDocument::Compact);
    if (!QDir().mkpath(staging)) {  // nothing was staged if files are only removed
        return fail();
    }
    BundleFile out(notePath(m_bundle));
    out.setDirectWriteFallback(false);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit()) {
        qWarning() << "BundleSave: cannot complete the save of" << m_bundle << out.errorString();
        return fail();
    }
    return finish(m_bundle);
}

bool BundleSave::finish(const QString& bundlePath)
{
    // Batch exports open notebooks on their own thread
    static QMutex mutex;
    const QMutexLocker lock(&mutex);
    if (bundlePath.isEmpty() || !QFile::exists(notePath(bundlePath))) {
        return true;
    }
    const QJsonObject note = readNote(bundlePath);
    if (note.isEmpty()) {
        // Not written to its end (only where files cannot be renamed), or not
        // readable right now. In the first case the save never counted.
        QFile file(notePath(bundlePath));
        return file.open(QIODevice::ReadOnly);
    }

    const QString staging = stagingPath(bundlePath);
    bool done = true;
    const QStringList files = toList(note.value(QStringLiteral("files")));
    for (const QString& file : files) {
        const QString source = staging + QLatin1Char('/') + file;
        if (!QFile::exists(source)) {
            continue;  // in its place already
        }
        const QString target = bundlePath + QLatin1Char('/') + file;
        if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !replaceFile(source, target)) {
            qWarning() << "BundleSave: cannot put in place" << target;
            done = false;
        }
    }
    const QStringList removed = toList(note.value(QStringLiteral("removed")));
    for (const QString& file : removed) {
        const QString target = bundlePath + QLatin1Char('/') + file;
        if (QFile::exists(target) && (!BundleSteps::allow(target) || !QFile::remove(target))) {
            qWarning() << "BundleSave: cannot remove" << target;
            done = false;
        }
    }
    // The note goes first: without it, the rest is only leftovers
    if (!done || !BundleSteps::allow(notePath(bundlePath)) || !QFile::remove(notePath(bundlePath))) {
        return false;
    }
    QDir(staging).removeRecursively();
    return true;
}

QString BundleSave::currentPath(const QString& bundlePath, const QString& file)
{
    if (QFile::exists(notePath(bundlePath)) && !readNote(bundlePath).isEmpty()) {
        const QString staged = stagingPath(bundlePath) + QLatin1Char('/') + file;
        if (QFile::exists(staged)) {
            return staged;
        }
    }
    return bundlePath + QLatin1Char('/') + file;
}
