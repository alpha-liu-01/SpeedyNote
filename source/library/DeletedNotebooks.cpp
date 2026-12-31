// ============================================================================
// DeletedNotebooks - Implementation
// ============================================================================

#include "DeletedNotebooks.h"

#include "NotebookMover.h"
#include "PlaceNames.h"
#include "../core/DeviceStore.h"
#include "../core/NewId.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookIndex.h"
#include "../core/NotebookLock.h"
#include "../core/SandboxPdfOwnership.h"
#include "../platform/BundleFile.h"
#include "../platform/Patiently.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace DeletedNotebooks {

namespace {

constexpr const char* kInfo = "info.json";

QString appData() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation); }

/// With an update, iOS gives the app a new folder.
QString toRelative(const QString& path) { return QDir(appData()).relativeFilePath(path); }
QString toAbsolute(const QString& path) { return QDir::cleanPath(QDir(appData()).absoluteFilePath(path)); }

/// The folder and what is in it, if no notebook is
void tidy(const QString& place)
{
    if (QDir(place).entryList({QStringLiteral("*.snb"), QStringLiteral(".*.snb.*")}, QDir::Dirs | QDir::Hidden).isEmpty()) {
        QDir(place).removeRecursively();
    }
}

} // namespace

int Entry::daysLeft(const QDateTime& now) const { return qBound(0, int(now.daysTo(since.addDays(kDays))), kDays); }

QString folder() { return testFolder.isEmpty() ? appData() + QStringLiteral("/deleted") : testFolder; }

QList<Entry> list()
{
    QList<Entry> entries;
    const QFileInfoList places = QDir(folder()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& place : places) {
        const QStringList names = QDir(place.filePath()).entryList({QStringLiteral("*.snb")}, QDir::Dirs);
        QFile file(place.filePath() + QLatin1Char('/') + QLatin1String(kInfo));
        const QJsonObject info = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
        Entry entry;
        if (names.isEmpty()) {
            continue;
        }
        entry.book.bundlePath = place.filePath() + QLatin1Char('/') + names.first();
        if (!NotebookLibrary::describe(entry.book)) {
            entry.book.name = names.first().chopped(4);  // damaged, but the user may want it back
            entry.book.documentId = info.value(QLatin1String("id")).toString();
        }
        entry.from = info.isEmpty() ? QString() : toAbsolute(info.value(QLatin1String("from")).toString());
        entry.since = QDateTime::fromString(info.value(QLatin1String("since")).toString(), Qt::ISODate);
        if (!entry.since.isValid()) {
            entry.since = place.lastModified();
        }
        entry.book.lastAccessed = entry.since;
        entry.book.readClassification(info);
        entries.append(entry);
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.since > b.since; });
    return entries;
}

QString put(const NotebookInfo& book, const QSet<QString>& shared)
{
    const QString place = folder() + QLatin1Char('/') + NewId::make();
    QJsonObject info{{QStringLiteral("from"), toRelative(book.bundlePath)},
                     {QStringLiteral("id"), book.documentId},
                     {QStringLiteral("since"), QDateTime::currentDateTime().toString(Qt::ISODate)}};
    book.writeClassification(info);
    QSaveFile file(place + QLatin1Char('/') + QLatin1String(kInfo));
    if (!QDir().mkpath(place) || !file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(info).toJson()) < 0 || !file.commit()) {
        tidy(place);
        return NotebookMover::text(NotebookMover::Problem::Failed);
    }
    NotebookMover::Move move;
    move.from = book.bundlePath;
    move.to = place + QLatin1Char('/') + QFileInfo(book.bundlePath).fileName();
    move.shared = shared;
    const NotebookMover::Result result = NotebookMover::move(move);
    if (!result.ok()) {
        tidy(place);
    }
    return NotebookMover::text(result.problem);
}

QString putBack(const Entry& entry, QString& to)
{
    const QString place = QFileInfo(entry.book.bundlePath).path();
    const QString target = QFileInfo(entry.from).path();
    NotebookMover::Move move;
    move.from = entry.book.bundlePath;
    move.to = PlaceNames::freePath(target, QFileInfo(entry.book.bundlePath).fileName().chopped(4));
    const NotebookMover::Result result = NotebookMover::move(move);
    if (result.ok()) {
        to = result.path;
        tidy(place);
    }
    return NotebookMover::text(result.problem);
}

QSet<QString> pdfsOf(const QList<NotebookInfo>& books)
{
    QSet<QString> pdfs;
    for (const NotebookInfo& book : books) {
        pdfs.unite(QSet<QString>(book.pdfs.cbegin(), book.pdfs.cend()));
    }
    return pdfs;
}

bool remove(const QString& bundlePath, const QString& notebookId, const QList<NotebookInfo>& others)
{
    const NotebookLock::Held lock = NotebookLock::take(bundlePath, 5000);
    if (!lock) {
        return false;
    }
    IndexWork::stop(bundlePath);
    const NotebookFile::Contents contents = NotebookFile::read(bundlePath);
    QStringList pdfs = contents.ok() ? SandboxPdfOwnership::ownedPdfPaths(NotebookFile::pdfPaths(bundlePath, contents), appData())
                                     : QStringList();
    const QSet<QString> used = pdfsOf(others);
    pdfs.removeIf([&](const QString& pdf) { return used.contains(pdf); });
    // Half a notebook must not look like one
    const QString old = QFileInfo(bundlePath).path() + QStringLiteral("/.") + QFileInfo(bundlePath).fileName() + QStringLiteral(".old");
    QDir(old).removeRecursively();
    if (QFileInfo::exists(bundlePath) && !NotebookMover::renameFolder(bundlePath, old)) {
        return false;
    }
    if (!QDir(old).removeRecursively()) {
        qWarning() << "DeletedNotebooks: something is left at" << old;
    }
    for (const QString& pdf : std::as_const(pdfs)) {
        if (!QFile::remove(pdf) && QFile::exists(pdf)) {
            qWarning() << "DeletedNotebooks: cannot delete" << pdf;
        }
    }
    DeviceStore::remove(notebookId, bundlePath);
    if (const QString place = QFileInfo(bundlePath).path(); QFileInfo(place).path() == folder()) {
        tidy(place);
    }
    return true;
}

int removeExpired(const QDateTime& now, const QList<NotebookInfo>& others)
{
    int count = 0;
    const QList<Entry> entries = list();
    // A clock that was set back doesn't delete anything
    const auto goes = [&now](const Entry& entry) { return entry.since.daysTo(now) >= kDays; };
    // Those that stay may use the same PDFs
    QList<NotebookInfo> all = others;
    for (const Entry& entry : entries) {
        if (!goes(entry)) {
            all.append(entry.book);
        }
    }
    for (const Entry& entry : entries) {
        if (goes(entry)) {
            count += remove(entry.book.bundlePath, entry.book.documentId, all) ? 1 : 0;
        }
    }
    const QFileInfoList places = QDir(folder()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& place : places) {
        if (place.lastModified().secsTo(now) > 24 * 60 * 60) {
            tidy(place.filePath());  // what an interruption has left
        }
    }
    return count;
}

} // namespace DeletedNotebooks
