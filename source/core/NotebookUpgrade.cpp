// ============================================================================
// NotebookUpgrade - Implementation
// ============================================================================

#include "NotebookUpgrade.h"

#include "BundleSave.h"
#include "DeviceStore.h"
#include "Document.h"
#include "NotebookFile.h"

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStorageInfo>

namespace {

constexpr qint64 kReserveBytes = 50 * 1024 * 1024;
/// In a copy that isn't complete. Only those are ever deleted here.
constexpr const char* kIncomplete = ".incomplete";

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
constexpr bool kFolderIsHidden = true;
#else
constexpr bool kFolderIsHidden = false;
#endif

qint64 sizeOf(const QString& folder)
{
    qint64 bytes = 0;
    QDirIterator it(folder, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        bytes += it.fileInfo().size();
    }
    return bytes;
}

qint64 availableBytes(const QString& folder)
{
    const qint64 forTest = NotebookUpgrade::testAvailableBytes;
    return forTest >= 0 ? forTest : QStorageInfo(folder).bytesAvailable();
}

/// PDFs stay where they are, so their paths are different ones from the copy.
void moveRelativePath(QJsonObject& json, const QString& field, const QDir& from, const QDir& to)
{
    const QString path = json.value(field).toString();
    if (!path.isEmpty() && QDir::isRelativePath(path)) {
        json[field] = to.relativeFilePath(QDir::cleanPath(from.absoluteFilePath(path)));
    }
}

QJsonObject mainFileForCopy(const QString& bundlePath, const QString& copyPath)
{
    QFile file(bundlePath + QLatin1Char('/') + QLatin1String(NotebookFile::kOldName));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
    const QDir from(QFileInfo(bundlePath).absoluteFilePath());
    const QDir to(QFileInfo(copyPath).absoluteFilePath());
    moveRelativePath(json, QStringLiteral("pdf_relative_path"), from, to);
    QJsonArray sources = json.value(QStringLiteral("pdf_sources")).toArray();
    if (!sources.isEmpty()) {
        for (auto source : sources) {
            QJsonObject pdf = source.toObject();
            moveRelativePath(pdf, QStringLiteral("relative_path"), from, to);
            source = pdf;
        }
        json[QStringLiteral("pdf_sources")] = sources;
    }
    return json;
}

} // namespace

namespace NotebookUpgrade {

bool isOldCopy(const QString& bundlePath)
{
    const QString folder = QFileInfo(QDir::cleanPath(QFileInfo(bundlePath).absoluteFilePath()))
                               .dir().dirName();
    return folder == QLatin1String(kFolder) || folder == QLatin1String(DeviceStore::kOldCopyFolder);
}

Result makeOldCopy(const QString& bundlePath, Progress* progress, const QSet<QString>& onlyNew)
{
    Result result;
    if (!BundleSave::finish(bundlePath)) {
        return result;
    }
    const NotebookFile::Contents contents = NotebookFile::read(bundlePath);
    if (!contents.ok() || !contents.old) {
        return result;
    }

    const QFileInfo notebook(QDir::cleanPath(QFileInfo(bundlePath).absoluteFilePath()));
    QString folder = notebook.absolutePath() + QLatin1Char('/') + QLatin1String(kFolder);
    result.insideApp = kFolderIsHidden || !QDir().mkpath(folder) || !QFileInfo(folder).isWritable();
    if (result.insideApp) {
        folder = DeviceStore::folder(contents.id(), bundlePath, true);
        if (folder.isEmpty()) {
            return result;
        }
        folder += QLatin1Char('/') + QLatin1String(DeviceStore::kOldCopyFolder);
        if (!QDir().mkpath(folder)) {
            return result;
        }
    }

    const QString baseName = notebook.completeBaseName();
    QJsonObject mainFile;
    for (int number = 1; result.copy.isEmpty(); ++number) {
        const QString path = folder + QLatin1Char('/') + baseName
            + (number > 1 ? QStringLiteral(" %1").arg(number) : QString()) + QStringLiteral(".snb");
        mainFile = mainFileForCopy(bundlePath, path);
        if (mainFile.isEmpty()) {
            return result;
        }
        if (QFile::exists(path + QLatin1Char('/') + QLatin1String(kIncomplete))) {
            QDir(path).removeRecursively();
        }
        if (!QFileInfo::exists(path)) {
            result.copy = path;
            break;
        }
        QFile file(path + QLatin1Char('/') + QLatin1String(NotebookFile::kOldName));
        if (file.open(QIODevice::ReadOnly)
            && QJsonDocument::fromJson(file.readAll()).object() == mainFile) {
            // From an upgrade that got no further
            result.copy = path;
            result.status = Result::Status::Done;
            return result;
        }
    }

    const qint64 bytes = sizeOf(bundlePath);
    if (progress) {
        progress->allBytes = bytes;
    }
    const qint64 available = availableBytes(folder);
    if (available >= 0 && available < bytes + kReserveBytes) {
        result.status = Result::Status::NoSpace;
        result.neededBytes = bytes + kReserveBytes - available;
        QDir().rmdir(folder);  // if there is nothing else in it
        return result;
    }

    // The main file comes last: without it, this is no notebook
    const QString unsaved = bundlePath + QLatin1Char('/') + QLatin1String(Document::kUnsavedFolder)
        + QLatin1Char('/');
    const QString unsavedPrefix = QLatin1String(Document::kUnsavedFolder) + QLatin1Char('/');
    const auto choose = [&](const QString& file) -> QString {
        if ((progress && progress->cancel) || file.startsWith(unsavedPrefix)
            || file == QLatin1String(NotebookFile::kOldName) || onlyNew.contains(file)) {
            return {};
        }
        // Pages that left memory have been written already, see kUnsavedFolder
        const QString saved = unsaved + file;
        return QFile::exists(saved) ? saved : bundlePath + QLatin1Char('/') + file;
    };
    const auto wrote = [progress](qint64 bytes) {
        if (progress) {
            progress->doneBytes += bytes;
        }
        return !progress || !progress->cancel;
    };
    QFile incomplete(result.copy + QLatin1Char('/') + QLatin1String(kIncomplete));
    const bool started = QDir().mkpath(result.copy) && incomplete.open(QIODevice::WriteOnly);
    incomplete.close();
    bool copied = started && BundleSave::copyFolder(bundlePath, result.copy, choose, wrote);
    const bool cancelled = progress && progress->cancel;
    if (copied && !cancelled) {
        QFile file(result.copy + QLatin1Char('/') + QLatin1String(NotebookFile::kOldName));
        const QByteArray data = NotebookFile::toData(mainFile);
        copied = file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush();
        file.close();
        copied = copied && incomplete.remove();
    }
    if (!copied || cancelled) {
        qWarning() << "NotebookUpgrade: no copy of" << bundlePath << (cancelled ? "- cancelled" : "");
        if (started) {
            QDir(result.copy).removeRecursively();
        }
        QDir().rmdir(folder);
        result.copy.clear();
        result.status = cancelled ? Result::Status::Cancelled : Result::Status::Failed;
        return result;
    }
    result.status = Result::Status::Done;
    return result;
}

} // namespace NotebookUpgrade
