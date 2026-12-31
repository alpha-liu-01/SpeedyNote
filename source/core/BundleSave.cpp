// ============================================================================
// BundleSave - Implementation
// ============================================================================

#include "BundleSave.h"

#include "../platform/BundleFile.h"
#include "../platform/Patiently.h"

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <cstdio>
#endif
#if defined(Q_OS_DARWIN)
#include <sys/clonefile.h>
#elif defined(Q_OS_LINUX)
#include <linux/fs.h>
#include <sys/ioctl.h>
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

bool removeFile(const QString& path)
{
    return patiently([&] { return QFile::remove(path) || !QFile::exists(path); });
}

/// Moves @p source to @p target, replacing it.
bool replaceFile(const QString& source, const QString& target)
{
    if (!BundleSteps::allow(target)) {
        return false;
    }
#ifdef Q_OS_WIN
    const std::wstring from = windowsPath(source);
    const std::wstring to = windowsPath(target);
    if (patiently([&] {
            return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        })) {
        return true;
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
    if (!note.exists() || !patiently([&] { return note.open(QIODevice::ReadOnly); })) {
        return {};
    }
    return QJsonDocument::fromJson(note.readAll()).object();
}

/// Without copying a byte, where the file system can (btrfs, XFS, APFS). @p target mustn't exist.
bool clone(const QString& source, const QString& target)
{
#if defined(Q_OS_DARWIN)
    return ::clonefile(QFile::encodeName(source).constData(), QFile::encodeName(target).constData(), 0) == 0;
#elif defined(Q_OS_LINUX) && defined(FICLONE)
    QFile in(source), out(target);
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        return false;
    }
    if (::ioctl(out.handle(), FICLONE, in.handle()) == 0) {
        return true;
    }
    out.remove();
    return false;
#else
    Q_UNUSED(source)
    Q_UNUSED(target)
    return false;
#endif
}

} // namespace

bool BundleSave::copyFile(const QString& source, const QString& target, const Wrote& wrote)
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
        if (chunk.isEmpty() || !writeInPieces(out, chunk) || (wrote && !wrote(chunk.size()))) {
            out.cancelWriting();
            return false;
        }
    }
    return out.commit();
}

bool BundleSave::copyFolder(const QString& from, const QString& to,
                            const std::function<QString(const QString& file)>& choose, const Wrote& wrote)
{
    if (!QDir().mkpath(to)) {
        return false;
    }
    constexpr qint64 kLarge = 4 * 1024 * 1024;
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
        bool done = QDir().mkpath(QFileInfo(target).absolutePath());
        bool stopped = false;
        // The system copies a file as a whole: nobody could stop it, nor see how far it is
        if (const qint64 size = QFileInfo(source).size(); done && wrote && size > kLarge && !QFileInfo::exists(target)) {
            if (clone(source, target)) {
                stopped = !wrote(size);
            } else {
                done = copyFile(source, target, [&](qint64 bytes) {
                    stopped = !wrote(bytes);
                    return !stopped;
                });
            }
        } else {
            done = done && QFile::copy(source, target);
            stopped = done && wrote && !wrote(size);
        }
        if (stopped) {
            return false;
        }
        if (!done) {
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
    // Another way to write the same name, where capitals make no difference
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity capitals = Qt::CaseInsensitive;  // Qt doesn't look up how it is written on the disk
#else
    constexpr Qt::CaseSensitivity capitals = Qt::CaseSensitive;
#endif
    const bool isSame = QFileInfo::exists(to)
        && QFileInfo(from).canonicalFilePath().compare(QFileInfo(to).canonicalFilePath(), capitals) == 0;
    if ((QFileInfo::exists(to) && !isSame) || !finish(from)) {
        return false;
    }
    const QFileInfo target(to);
    const QString part = target.path() + QStringLiteral("/.") + target.fileName() + QStringLiteral(".part");
    if (isSame) {
        // On Windows, Qt says that it exists already
        if (!QDir().rename(from, part)) {
            return false;
        }
        const bool moved = patiently([&] { return QDir().rename(part, to); });
        return moved || (QDir().rename(part, from) && false);
    }
    if (QDir().rename(from, to)) {
        return true;
    }
    // To another disk. Under a hidden name first, as half a notebook must not have its name.
    QDir(part).removeRecursively();
    if (!copyFolder(from, part) || !QDir().rename(part, to)) {
        QDir(part).removeRecursively();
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
    QString error;
    const bool written = patiently([&] {
        BundleFile out(path);
        out.setDirectWriteFallback(false);
        const bool done = out.open(QIODevice::WriteOnly) && writeInPieces(out, *data) && out.commit();
        error = out.errorString();
        return done;
    });
    if (!written) {
        qWarning() << "BundleSave: cannot write" << path << error;
    }
    return written;
}

bool BundleSave::commit()
{
    if (m_files.empty() && m_removed.isEmpty()) {
        return true;
    }
    // A complete save has to be in place before the next one starts. Whatever
    // an incomplete one left is of no use.
    const QString staging = stagingPath(m_bundle);
    if (!finish(m_bundle)) {
        return false;
    }
    if (!patiently([&] { return !QFileInfo::exists(staging) || QDir(staging).removeRecursively(); })) {
        qWarning() << "BundleSave: cannot clear" << staging;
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
    if (!patiently([&] {
            BundleFile out(notePath(m_bundle));
            out.setDirectWriteFallback(false);
            return out.open(QIODevice::WriteOnly) && out.write(data) == data.size() && out.commit();
        })) {
        qWarning() << "BundleSave: cannot complete the save of" << m_bundle;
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
    QFile noteFile(notePath(bundlePath));
    if (!patiently([&] { return noteFile.open(QIODevice::ReadOnly); })) {
        qWarning() << "BundleSave: cannot read" << noteFile.fileName();
        return false;
    }
    const QJsonObject note = QJsonDocument::fromJson(noteFile.readAll()).object();
    noteFile.close();
    if (note.isEmpty()) {
        // Not written to its end (only where files cannot be renamed): the save never counted
        return true;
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
        if (QFile::exists(target) && (!BundleSteps::allow(target) || !removeFile(target))) {
            qWarning() << "BundleSave: cannot remove" << target;
            done = false;
        }
    }
    // The note goes first: without it, the rest is only leftovers
    if (!done || !BundleSteps::allow(notePath(bundlePath))) {
        return false;
    }
    if (!removeFile(notePath(bundlePath))) {
        qWarning() << "BundleSave: cannot remove" << notePath(bundlePath);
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
