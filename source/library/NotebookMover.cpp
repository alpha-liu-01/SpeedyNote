// ============================================================================
// NotebookMover - Implementation
// ============================================================================

#include "NotebookMover.h"

#include "PlaceNames.h"
#include "../core/BundleSave.h"
#include "../core/DeviceStore.h"
#include "../core/Document.h"
#include "../core/NewId.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookIndex.h"
#include "../core/NotebookLock.h"
#include "../platform/BundleFile.h"
#include "../platform/Patiently.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStorageInfo>

#include <algorithm>
#include <functional>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <unistd.h>
#endif

namespace NotebookMover {

namespace {

constexpr int kWaitForSyncMs = 10 * 1000;
constexpr qint64 kReserveBytes = 50 * 1024 * 1024;
constexpr int kForgetDays = 30;

/// A PDF that goes along. Only those for which nothing is at the new place yet.
struct Pdf {
    QString from;
    QString to;
    bool stays = false;  ///< Another notebook needs it where it is
};

struct Job {
    QString file;   ///< Where it is written down
    bool isCopy = false;
    QString id;     ///< Of the notebook
    QString from;
    QString to;
    QList<Pdf> pdfs;
};

QString folderOf(const QString& path) { return QFileInfo(path).path(); }
QString hidden(const QString& path, const char* end)
{
    return folderOf(path) + QStringLiteral("/.") + QFileInfo(path).fileName() + QLatin1String(end);
}
QString partOf(const QString& path) { return hidden(path, ".part"); }
QString oldOf(const QString& path) { return hidden(path, ".old"); }
QString clean(const QString& path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); }

// ----- Changes to the disk, each of which a test can stop -----

bool removeFolder(const QString& path)
{
    return !QFileInfo::exists(path) || (BundleSteps::allow(path) && patiently([&] { return QDir(path).removeRecursively(); }));
}

bool removeFile(const QString& path)
{
    return !QFileInfo::exists(path) || (BundleSteps::allow(path) && patiently([&] { return QFile::remove(path); }));
}

bool renameFile(const QString& from, const QString& to)
{
    return BundleSteps::allow(to) && !QFileInfo::exists(to) && patiently([&] { return QFile::rename(from, to); });
}

/// Tells how far it is, and whether to go on
BundleSave::Wrote meter(Progress* progress)
{
    if (!progress) {
        return {};
    }
    return [progress](qint64 bytes) {
        progress->doneBytes += bytes;
        return !progress->cancel;
    };
}

bool isStopped(const Progress* progress) { return progress && progress->cancel; }

/// Also false if @p read stops it
bool sameContent(const QString& one, const QString& other, const BundleSave::Wrote& read = {})
{
    QFile a(one), b(other);
    if (!a.open(QIODevice::ReadOnly) || !b.open(QIODevice::ReadOnly) || a.size() != b.size()) {
        return false;
    }
    constexpr qint64 kPiece = 1024 * 1024;
    while (!a.atEnd()) {
        const QByteArray piece = a.read(kPiece);
        if (piece.isEmpty() || piece != b.read(piece.size()) || (read && !read(piece.size()))) {
            return false;
        }
    }
    return b.atEnd();
}

/// Written through to the disk, and it keeps its time
bool copyWhole(const QString& from, const QString& to, const BundleSave::Wrote& wrote = {})
{
    if (!BundleSave::copyFile(from, to, wrote)) {
        return false;
    }
    QFile copied(to);
    if (!copied.open(QIODevice::ReadWrite)
        || !copied.setFileTime(QFileInfo(from).lastModified(), QFileDevice::FileModificationTime)) {
        qWarning() << "NotebookMover: cannot set the time of" << to;
    }
    return true;
}

QStringList filesIn(const QString& folder)
{
    QStringList files;
    const QDir dir(folder);
    QDirIterator it(folder, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        files.append(dir.relativeFilePath(it.next()));
    }
    files.sort();
    return files;
}

qint64 sizeOf(const QString& folder)
{
    qint64 size = 0;
    QDirIterator it(folder, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        size += it.fileInfo().size();
    }
    return size;
}

QString existing(QString path)
{
    while (!QFileInfo::exists(path) && folderOf(path) != path) {
        path = folderOf(path);
    }
    return path;
}

bool onSameDisk(const QString& one, const QString& other)
{
    return !testOtherDisk && QStorageInfo(existing(one)).rootPath() == QStorageInfo(existing(other)).rootPath();
}

bool hasRoom(const QString& folder, qint64 bytes)
{
    const QStorageInfo disk(existing(folder));
    return !disk.isValid() || disk.bytesAvailable() < 0 || disk.bytesAvailable() > bytes + kReserveBytes;
}

/// What has got a name in this folder, or lost one, stays so even if the power fails now.
void settleFolder(const QString& folder)
{
#ifdef Q_OS_UNIX
    if (const int handle = ::open(QFile::encodeName(folder).constData(), O_RDONLY); handle >= 0) {
        ::fsync(handle);
        ::close(handle);
    }
#else
    Q_UNUSED(folder)
#endif
}

void settleFolders(const QString& top)
{
    QDirIterator it(top, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        settleFolder(it.next());
    }
    settleFolder(top);
}

/// Of each file: how large, and when it was written
QHash<QString, QPair<qint64, QDateTime>> stateOf(const QString& folder)
{
    QHash<QString, QPair<qint64, QDateTime>> state;
    const QDir dir(folder);
    QDirIterator it(folder, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        state.insert(dir.relativeFilePath(it.filePath()), {it.fileInfo().size(), it.fileInfo().lastModified()});
    }
    return state;
}

/// @p whole has everything that is in @p folder
bool isIn(const QString& folder, const QString& whole)
{
    const QStringList files = filesIn(folder);
    return std::all_of(files.cbegin(), files.cend(), [&](const QString& file) {
        return sameContent(folder + QLatin1Char('/') + file, whole + QLatin1Char('/') + file);
    });
}

// ----- What is going on, written down -----

QString jobFolder() { return DeviceStore::root() + QStringLiteral("/moving"); }

bool writeDown(Job& job)
{
    QJsonArray pdfs;
    for (const Pdf& pdf : std::as_const(job.pdfs)) {
        pdfs.append(QJsonObject{{QStringLiteral("from"), pdf.from}, {QStringLiteral("to"), pdf.to}, {QStringLiteral("stays"), pdf.stays}});
    }
    job.file = jobFolder() + QLatin1Char('/') + NewId::make() + QStringLiteral(".json");
    QDir().mkpath(jobFolder());
    QSaveFile file(job.file);
    const QByteArray data = QJsonDocument(QJsonObject{
        {QStringLiteral("copy"), job.isCopy}, {QStringLiteral("id"), job.id}, {QStringLiteral("from"), job.from},
        {QStringLiteral("to"), job.to}, {QStringLiteral("pdfs"), pdfs}}).toJson();
    return BundleSteps::allow(job.file) && file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

Job readJob(const QString& path)
{
    Job job;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return job;
    }
    const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
    job.file = path;
    job.isCopy = json.value(QLatin1String("copy")).toBool();
    job.id = json.value(QLatin1String("id")).toString();
    job.from = json.value(QLatin1String("from")).toString();
    job.to = json.value(QLatin1String("to")).toString();
    const QJsonArray pdfs = json.value(QLatin1String("pdfs")).toArray();
    for (const auto& value : pdfs) {
        const QJsonObject pdf = value.toObject();
        job.pdfs.append({pdf.value(QLatin1String("from")).toString(), pdf.value(QLatin1String("to")).toString(),
                         pdf.value(QLatin1String("stays")).toBool()});
    }
    return job;
}

// ----- PDFs -----

/// The PDF is in the notebook's folder, or in "embedded" there, where imported ones go.
bool isNextTo(const QString& pdf, const QString& bundlePath)
{
    const QString folder = folderOf(clean(bundlePath));
    const QString place = folderOf(pdf);
    return place == folder || place == folder + QStringLiteral("/embedded");
}

/// Where the PDFs of the notebook are, by their id
QHash<QString, QString> pdfsOf(const QString& bundlePath, const NotebookFile::Contents& contents)
{
    QHash<QString, QString> found;
    const QJsonObject here = DeviceStore::view(contents.id(), bundlePath).value(QLatin1String("pdf_paths")).toObject();
    const QJsonObject there = contents.view.value(QLatin1String("pdf_paths")).toObject();
    const QJsonArray pdfs = contents.json.value(QLatin1String("pdfs")).toArray();
    for (const auto& value : pdfs) {
        const QJsonObject pdf = value.toObject();
        const QString id = pdf.value(QLatin1String("id")).toString();
        const QString relative = pdf.value(QLatin1String("relative_path")).toString();
        for (const QString& path : {here.value(id).toString(), there.value(id).toString(),
                                    relative.isEmpty() ? QString() : QDir(bundlePath).absoluteFilePath(relative)}) {
            if (!path.isEmpty() && QFileInfo(path).isFile()) {
                found.insert(id, clean(path));
                break;
            }
        }
    }
    return found;
}

/// What becomes of each PDF. @p all: also those that are where they should be already
QList<Pdf> planPdfs(const QHash<QString, QString>& pdfs, const QString& from, const QString& to, const QSet<QString>& shared,
                    QHash<QString, QString>& all)
{
    QList<Pdf> plan;
    if (folderOf(from) == folderOf(to)) {
        return plan;
    }
    QStringList taken;
    for (const QString& pdf : pdfs) {
        if (!isNextTo(pdf, from) || all.contains(pdf)) {
            continue;
        }
        const QString folder = folderOf(to) + (folderOf(pdf) == folderOf(from) ? QString() : QStringLiteral("/embedded"));
        const QString there = PlaceNames::existing(folder, QFileInfo(pdf).fileName());
        if (!there.isEmpty() && sameContent(pdf, folder + QLatin1Char('/') + there)) {
            all.insert(pdf, folder + QLatin1Char('/') + there);
            continue;
        }
        const QString target = PlaceNames::freePath(folder, QFileInfo(pdf).completeBaseName(),
                                                    QLatin1Char('.') + QFileInfo(pdf).suffix(), taken);
        taken.append(target);
        all.insert(pdf, target);
        plan.append({pdf, target, shared.contains(pdf)});
    }
    return plan;
}

/// Before the notebook: those that can move do, others are copied.
bool bringPdfs(const QList<Pdf>& pdfs, bool sameDisk, Progress* progress)
{
    const BundleSave::Wrote count = meter(progress);
    for (const Pdf& pdf : pdfs) {
        if (QFileInfo::exists(pdf.to)) {
            continue;  // after an interruption
        }
        if (!QDir().mkpath(folderOf(pdf.to))) {
            return false;
        }
        // On Windows it can't move while it is open: then it is copied, and the old one goes later
        if (!pdf.stays && sameDisk && renameFile(pdf.from, pdf.to)) {
            continue;
        }
        const QString part = partOf(pdf.to);
        if (!removeFile(part) || !copyWhole(pdf.from, part, count) || !sameContent(pdf.from, part, count) || !renameFile(part, pdf.to)) {
            removeFile(part);
            return false;
        }
    }
    return true;
}

/// The notebook is at its new place. @return false if something is left. @p later: not right after
/// they were copied. Then somebody may have written into the old one meanwhile, and it stays.
bool leavePdfs(const QList<Pdf>& pdfs, bool later)
{
    bool done = true;
    for (const Pdf& pdf : pdfs) {
        if (!pdf.stays && QFileInfo::exists(pdf.to) && QFileInfo::exists(pdf.from) && (!later || sameContent(pdf.from, pdf.to))) {
            done = removeFile(pdf.from) && done;
        }
        if (QFileInfo(folderOf(pdf.from)).fileName() == QLatin1String("embedded")) {
            QDir().rmdir(folderOf(pdf.from));  // if nothing else is in it
        }
    }
    return done;
}

/// The notebook is at its old place, and stays there. @p later: as for leavePdfs()
bool returnPdfs(const QList<Pdf>& pdfs, bool later = false)
{
    bool done = true;
    for (const Pdf& pdf : pdfs) {
        removeFile(partOf(pdf.to));
        if (!QFileInfo::exists(pdf.to)) {
            continue;
        }
        if (later && QFileInfo::exists(pdf.from) && !sameContent(pdf.from, pdf.to)) {
            continue;
        }
        done = (QFileInfo::exists(pdf.from) ? removeFile(pdf.to) : renameFile(pdf.to, pdf.from) || copyWhole(pdf.to, pdf.from)) && done;
    }
    return done;
}

/// Where the PDFs are now, by their id
QHash<QString, QString> placesNow(QHash<QString, QString> byId, const QHash<QString, QString>& moved)
{
    for (QString& path : byId) {
        path = moved.value(path, path);
    }
    return byId;
}

/// This device knows where they are.
void notePdfs(const QString& notebookId, const QString& bundlePath, const QHash<QString, QString>& pdfs)
{
    QJsonObject view = DeviceStore::view(notebookId, bundlePath);
    const QJsonObject before = view.value(QLatin1String("pdf_paths")).toObject();
    QJsonObject paths = before;
    for (auto it = pdfs.cbegin(); it != pdfs.cend(); ++it) {
        paths[it.key()] = it.value();
    }
    if (paths != before) {
        view[QLatin1String("pdf_paths")] = paths;
        DeviceStore::saveView(notebookId, bundlePath, view);
    }
}

/// What is written and compared, for the progress
qint64 workWith(const QList<Pdf>& pdfs, bool sameDisk)
{
    qint64 bytes = 0;
    for (const Pdf& pdf : pdfs) {
        bytes += pdf.stays || !sameDisk ? 2 * QFileInfo(pdf.from).size() : 0;
    }
    return bytes;
}

Problem problemWith(const QString& path)
{
    return QFileInfo(existing(path)).isWritable() ? Problem::Failed : Problem::NoPermission;
}

/// Copies the notebook to a hidden name beside @p to. @p choose may leave files out.
Problem copyToPart(const QString& from, const QString& to, bool compare, Progress* progress,
                   const std::function<bool(const QString& file)>& choose = {})
{
    const QString part = partOf(to);
    const QStringList files = filesIn(from);
    const qint64 bytes = sizeOf(from);
    const BundleSave::Wrote count = meter(progress);
    if (!removeFolder(part)) {
        return Problem::InUse;
    }
    if (!hasRoom(folderOf(to), bytes)) {
        return Problem::NoSpace;
    }
    const auto undone = [&](Problem problem) {
        removeFolder(part);
        return problem;
    };
    if (!QDir().mkpath(part)) {
        return problemWith(folderOf(to));
    }
    for (const QString& file : files) {
        if (isStopped(progress)) {
            return undone(Problem::Stopped);
        }
        if (choose && !choose(file)) {
            continue;
        }
        const QString source = from + QLatin1Char('/') + file;
        const QString target = part + QLatin1Char('/') + file;
        if (!QDir().mkpath(folderOf(target)) || !copyWhole(source, target, count) || (compare && !sameContent(source, target, count))) {
            return undone(isStopped(progress) ? Problem::Stopped : hasRoom(folderOf(to), QFileInfo(source).size()) ? problemWith(part) : Problem::NoSpace);
        }
    }
    if (compare && filesIn(part) != filesIn(from)) {
        return undone(Problem::Failed);  // somebody has changed it meanwhile
    }
    return Problem::None;
}

/// The folder of the notebook, whose PDFs are there already
Problem moveFolder(const QString& from, const QString& to, bool sameDisk, bool onlyHere, Progress* progress)
{
    const QString there = PlaceNames::existing(folderOf(to), QFileInfo(to).fileName());
    const bool sameName = folderOf(from) == folderOf(to) && there == QFileInfo(from).fileName();
    if (!there.isEmpty() && !sameName) {
        return Problem::Exists;
    }
    if (sameName) {
        // Only capitals change. Where these make no difference, it "exists" already.
        if (!renameFolder(from, oldOf(from))) {
            return Problem::InUse;
        }
        if (renameFolder(oldOf(from), to)) {
            return Problem::None;
        }
        renameFolder(oldOf(from), from);
        return Problem::Failed;
    }
    if (sameDisk && renameFolder(from, to)) {
        return Problem::None;
    }
    if (sameDisk && !QFileInfo(folderOf(from)).isWritable()) {
        return Problem::NoPermission;
    }
    if (onlyHere) {
        return sameDisk ? Problem::InUse : Problem::OtherDisk;
    }
    const auto before = stateOf(from);
    if (const Problem problem = copyToPart(from, to, true, progress); problem != Problem::None) {
        return problem;
    }
    settleFolders(partOf(to));
    // If it can't be renamed, it can't be deleted either: there would be two
    if (!renameFolder(from, oldOf(from))) {
        removeFolder(partOf(to));
        return QFileInfo(folderOf(from)).isWritable() ? Problem::InUse : Problem::NoPermission;
    }
    // A sync program may have written into it while it was copied
    const bool same = stateOf(oldOf(from)) == before;
    if (!same || !renameFolder(partOf(to), to)) {
        renameFolder(oldOf(from), from);
        removeFolder(partOf(to));
        return same ? Problem::Failed : Problem::Busy;
    }
    settleFolder(folderOf(to));  // before the original goes
    return Problem::None;
}

/// What is left to do when the notebook is at its new place. @p later: by recover()
bool finishMove(const Job& job, bool later)
{
    DeviceStore::moved(job.id, job.from, job.to);
    const bool folderGone = removeFolder(oldOf(job.from));
    return leavePdfs(job.pdfs, later) && folderGone;
}

} // namespace

// ============================================================================

bool renameFolder(const QString& from, const QString& to)
{
    return BundleSteps::allow(to) && !QFileInfo::exists(to) && patiently([&] { return QDir().rename(from, to); });
}

bool isSame(const QString& folder, const QString& other)
{
    const QStringList files = filesIn(folder);
    return files == filesIn(other) && std::all_of(files.cbegin(), files.cend(), [&](const QString& file) {
        return sameContent(folder + QLatin1Char('/') + file, other + QLatin1Char('/') + file);
    });
}

QStringList companions(const QString& bundlePath)
{
    const NotebookFile::Contents contents = NotebookFile::read(bundlePath);
    QStringList pdfs = contents.ok() ? pdfsOf(bundlePath, contents).values() : QStringList();
    pdfs.removeIf([&](const QString& pdf) { return !isNextTo(pdf, bundlePath); });
    pdfs.removeDuplicates();
    return pdfs;
}

Result move(const Move& what, Progress* progress)
{
    Job job;
    job.from = clean(what.from);
    job.to = clean(what.to);
    const auto stays = [&job](Problem problem) { return Result{problem, job.from, {}}; };
    if (!QFileInfo(job.from).isDir()) {
        return stays(Problem::Gone);
    }
    const auto rename = [&](const QString& path) {
        if (!what.name.isEmpty() && !what.open && !Document::rename(path, what.name)) {
            qWarning() << "NotebookMover: the name in the notebook stays:" << path;  // the file's is shown
        }
    };
    if (job.from == job.to) {
        rename(job.from);
        return {Problem::None, job.to, {}};
    }
    if (PlaceNames::isTooLong(job.to)) {
        return stays(Problem::TooLong);
    }
    const NotebookLock::Held lock = NotebookLock::take(job.from, what.waitMs);
    const NotebookLock::Held lockThere = NotebookLock::take(job.to);
    if (!lock) {
        return stays(Problem::Busy);
    }
    IndexWork::stop(job.from);  // on Windows its open files would prevent it
    if (!BundleSave::finish(job.from)) {
        return stays(Problem::InUse);
    }
    const NotebookFile::Contents contents = NotebookFile::read(job.from);
    job.id = contents.id();
    if (!PlaceNames::existing(folderOf(job.to), QFileInfo(job.to).fileName()).isEmpty()
        && !(folderOf(job.from) == folderOf(job.to)
             && PlaceNames::key(QFileInfo(job.from).fileName()) == PlaceNames::key(QFileInfo(job.to).fileName()))) {
        return stays(Problem::Exists);
    }
    const bool sameDisk = onSameDisk(job.from, folderOf(job.to));
    if (what.onlyHere && !sameDisk) {
        return stays(Problem::OtherDisk);
    }
    if (!QDir().mkpath(folderOf(job.to))) {
        return stays(problemWith(folderOf(job.to)));
    }
    const QHash<QString, QString> pdfs = pdfsOf(job.from, contents);
    QHash<QString, QString> moved;
    job.pdfs = planPdfs(pdfs, job.from, job.to, what.shared, moved);
    if (!writeDown(job)) {
        return stays(hasRoom(DeviceStore::root(), 0) ? Problem::Failed : Problem::NoSpace);
    }
    if (progress) {
        progress->allBytes = workWith(job.pdfs, sameDisk) + (sameDisk ? 0 : 2 * sizeOf(job.from));
        progress->doneBytes = 0;
    }
    Problem problem = bringPdfs(job.pdfs, sameDisk, progress) ? Problem::None
                    : isStopped(progress)                     ? Problem::Stopped
                                                              : problemWith(folderOf(job.to));
    if (problem == Problem::None) {
        problem = moveFolder(job.from, job.to, sameDisk, what.onlyHere, progress);
    }
    if (problem != Problem::None) {
        // If even the way back failed, the next start finds it by this
        if (returnPdfs(job.pdfs) && QFileInfo::exists(job.from)) {
            removeFile(job.file);
        }
        return stays(problem);
    }
    const bool done = finishMove(job, false);
    if (!what.open) {
        const QHash<QString, QString> now = placesNow(pdfs, moved);
        notePdfs(job.id, job.to, now);
        Document::setPdfPlaces(job.to, now);
    }
    rename(job.to);
    if (done) {
        removeFile(job.file);  // else the next start tries again
    }
    return {Problem::None, job.to, moved};
}

Result copy(const QString& given, const QString& target, const QString& name, Progress* progress)
{
    Job job;
    job.isCopy = true;
    job.from = clean(given);
    job.to = clean(target);
    const auto none = [](Problem problem) { return Result{problem, QString(), {}}; };
    if (!NotebookFile::exists(job.from)) {
        return none(Problem::Gone);
    }
    if (PlaceNames::isTooLong(job.to)) {
        return none(Problem::TooLong);
    }
    if (!PlaceNames::existing(folderOf(job.to), QFileInfo(job.to).fileName()).isEmpty()) {
        return none(Problem::Exists);
    }
    const NotebookLock::Held lock = NotebookLock::take(job.from, kWaitForSyncMs);
    if (!lock) {
        return none(Problem::Busy);
    }
    IndexWork::stop(job.from);
    if (!BundleSave::finish(job.from)) {
        return none(Problem::InUse);
    }
    if (!QDir().mkpath(folderOf(job.to))) {
        return none(problemWith(folderOf(job.to)));
    }
    const NotebookFile::Contents contents = NotebookFile::read(job.from);
    const QHash<QString, QString> pdfs = pdfsOf(job.from, contents);
    QSet<QString> all;
    for (const QString& pdf : pdfs) {
        all.insert(pdf);
    }
    QHash<QString, QString> copied;
    job.pdfs = planPdfs(pdfs, job.from, job.to, all, copied);
    if (!writeDown(job)) {
        return none(hasRoom(DeviceStore::root(), 0) ? Problem::Failed : Problem::NoSpace);
    }
    // What isn't saved belongs to the open one
    const QString unsaved = QLatin1String(Document::kUnsavedFolder) + QLatin1Char('/');
    const QString part = partOf(job.to);
    if (progress) {
        progress->allBytes = workWith(job.pdfs, false) + sizeOf(job.from);
        progress->doneBytes = 0;
    }
    Problem problem = copyToPart(job.from, job.to, false, progress, [&](const QString& file) { return !file.startsWith(unsaved); });
    const QHash<QString, QString> now = placesNow(pdfs, copied);
    if (problem == Problem::None
        && (!Document::giveNewId(part, name) || !bringPdfs(job.pdfs, false, progress) || !Document::setPdfPlaces(part, now)
            || !renameFolder(part, job.to))) {
        problem = isStopped(progress) ? Problem::Stopped : problemWith(folderOf(job.to));
    }
    if (problem != Problem::None) {
        const bool clean = removeFolder(part);
        if (returnPdfs(job.pdfs) && clean) {
            removeFile(job.file);
        }
        return none(problem);
    }
    const QString newId = Document::peekBundleId(job.to);
    if (const QJsonObject view = DeviceStore::view(contents.id(), job.from); !view.isEmpty()) {
        DeviceStore::saveView(newId, job.to, view);
    }
    notePdfs(newId, job.to, now);
    removeFile(job.file);
    return {Problem::None, job.to, copied};
}

void recover()
{
    const QFileInfoList files = QDir(jobFolder()).entryInfoList({QStringLiteral("*.json")}, QDir::Files);
    for (const QFileInfo& file : files) {
        const Job job = readJob(file.filePath());
        const bool usable = !job.from.isEmpty() && !job.to.isEmpty();
        if (usable && (!QFileInfo::exists(folderOf(job.from)) || !QFileInfo::exists(folderOf(job.to)))
            && file.lastModified().daysTo(QDateTime::currentDateTime()) < kForgetDays) {
            continue;  // the disk may come back
        }
        bool done = true;
        if (usable) {
            qInfo() << "NotebookMover: was interrupted:" << job.from << "to" << job.to;
            const QString part = partOf(job.to), old = oldOf(job.from);
            const bool wasThere = !job.isCopy && !QFileInfo::exists(job.to) && !QFileInfo::exists(job.from)
                && QFileInfo::exists(part) && QFileInfo::exists(old);
            bool partIsMore = false;
            if (wasThere && isIn(old, part)) {
                // The disk has forgotten its name there. The original may be half gone already.
                renameFolder(part, job.to);
            } else if (wasThere) {
                partIsMore = !isIn(part, old);
            }
            const bool arrived = QFileInfo::exists(job.to);
            if (job.isCopy) {
                done = removeFolder(partOf(job.to)) && (arrived || returnPdfs(job.pdfs));
            } else if (arrived && (!QFileInfo::exists(job.from) || PlaceNames::isSamePath(job.from, job.to))) {
                done = removeFolder(partOf(job.to)) && bringPdfs(job.pdfs, true, nullptr);
                const NotebookFile::Contents contents = NotebookFile::read(job.to);
                DeviceStore::moved(job.id, job.from, job.to);
                QHash<QString, QString> moved;
                QHash<QString, QString> pdfs = contents.ok() ? pdfsOf(job.to, contents) : QHash<QString, QString>();
                const QJsonObject known = DeviceStore::view(job.id, job.to).value(QLatin1String("pdf_paths")).toObject();
                for (const Pdf& pdf : job.pdfs) {
                    moved.insert(pdf.from, pdf.to);
                    for (auto it = known.begin(); it != known.end(); ++it) {
                        if (clean(it.value().toString()) == pdf.from) {
                            pdfs.insert(it.key(), pdf.from);
                        }
                    }
                }
                done = done && finishMove(job, true);
                pdfs = placesNow(pdfs, moved);
                notePdfs(job.id, job.to, pdfs);
                Document::setPdfPlaces(job.to, pdfs);
            } else {
                if (QFileInfo::exists(old) && !QFileInfo::exists(job.from)) {
                    done = renameFolder(old, job.from);
                }
                // If it is at neither place, somebody has moved it on, maybe with the PDFs
                done = done && (!QFileInfo::exists(job.from) || ((partIsMore || removeFolder(part)) && returnPdfs(job.pdfs, true)));
                if (partIsMore) {
                    qWarning() << "NotebookMover: neither is whole. The other one is kept:" << part;
                }
            }
        }
        if (done) {
            removeFile(file.filePath());
        }
    }
}

void folderMoved(const QString& from, const QString& to, const QHash<QString, QString>& ids)
{
    for (auto it = ids.cbegin(); it != ids.cend(); ++it) {  // by the old path
        DeviceStore::moved(it.value(), it.key(), clean(to) + it.key().mid(clean(from).size()));
    }
}

QString text(Problem problem)
{
    const auto tr = [](const char* text) { return QCoreApplication::translate("NotebookMover", text); };
    switch (problem) {
    case Problem::None: return {};
    case Problem::Gone: return tr("It isn't there any more.");
    case Problem::Exists: return tr("There is something with this name already.");
    case Problem::TooLong: return tr("The path would be too long for Windows. Use a shorter name, or a folder further up.");
    case Problem::Busy: return tr("It is being synced right now. Try again in a moment.");
    case Problem::InUse: return tr("Another program is using its files.");
    case Problem::NoPermission: return tr("SpeedyNote may not write to this folder.");
    case Problem::NoSpace: return tr("There is not enough space there.");
    case Problem::OtherDisk:
    case Problem::Stopped: return tr("It was stopped. Nothing has changed.");
    case Problem::Failed: break;
    }
    return tr("It could not be written there. Nothing has changed.");
}

} // namespace NotebookMover
