// ============================================================================
// FolderMerge - Implementation
// ============================================================================

#include "FolderMerge.h"

#include "ConflictFiles.h"

#include "../core/BundleAssets.h"
#include "../core/BundleSave.h"
#include "../core/ContainerFile.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookUpgrade.h"
#include "../library/PlaceNames.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

namespace {

const QString kMain = QString::fromLatin1(NotebookFile::kName);

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QJsonObject readMain(const QString& path) { return QJsonDocument::fromJson(readFile(path)).object(); }

QJsonObject readContainer(const QString& path)
{
    bool ok = true;
    const QJsonObject json = ContainerFile::withoutStrokes(readFile(path), ok);
    return ok ? json : QJsonObject();
}

bool isContainer(const QString& file)
{
    return (file.startsWith(QLatin1String("pages/")) || file.startsWith(QLatin1String("tiles/")))
        && file.endsWith(QLatin1String(".json")) && !file.endsWith(QLatin1String(".ocr.json"));
}

/// "pages/<id>.json" and "tiles/<x>,<y>.json" that should be there
QSet<QString> listed(const QJsonObject& main)
{
    QSet<QString> files;
    for (const char* list : {"pages", "tiles"}) {
        const QJsonArray entries = main.value(QLatin1String(list)).toArray();
        for (const auto& value : entries) {
            const QJsonObject entry = value.toObject();
            if (!entry.contains(QLatin1String("pdf_page")) || entry.value(QLatin1String("has_file")).toBool()) {
                files.insert(QLatin1String(list) + QLatin1Char('/') + entry.value(QLatin1String("id")).toString() + QStringLiteral(".json"));
            }
        }
    }
    return files;
}

QSet<QString> layersOf(const QJsonObject& json)
{
    QSet<QString> ids;
    const QJsonArray layers = json.value(QLatin1String("layers")).toArray();
    for (const auto& layer : layers) {
        ids.insert(layer.toObject().value(QLatin1String("id")).toString());
    }
    return ids;
}

/// Whether a page or tile belongs to the notebook. Tiles are called alike in all of them,
/// but the layers in them aren't.
bool belongs(const QString& file, const QString& path, const QJsonObject& main)
{
    if (!listed(main).contains(file)) {
        return false;
    }
    return file.startsWith(QLatin1String("pages/")) || layersOf(readMain(path)).intersects(layersOf(main));
}

/// Whether nothing has changed there for a while, and a sync program isn't at it.
bool isQuiet(const QString& folder)
{
    const QDateTime since = QDateTime::currentDateTime().addMSecs(-FolderMerge::quietMs);
    const auto changed = [](const QFileInfo& info) {
        // When it came here, not when it was written on the other device
        return std::max({info.metadataChangeTime(), info.lastModified(), info.birthTime()});
    };
    if (changed(QFileInfo(folder)) > since) {
        return false;
    }
    QDirIterator it(folder, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QString name = it.fileName();
        if (changed(it.fileInfo()) > since || name.startsWith(QLatin1String(".syncthing.")) || name.startsWith(QLatin1String("~syncthing~"))) {
            return false;
        }
    }
    return true;
}

/// So that the sync program takes it for changed here. See the header.
void touchAll(const QString& bundlePath)
{
    const QDateTime now = QDateTime::currentDateTime();
    const Merge::Copy copy = Merge::Copy::of(bundlePath);
    for (const QString& path : copy.files) {
        QFile file(path);
        if (file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
            file.setFileTime(now, QFileDevice::FileModificationTime);
        }
    }
}

/// With a page or tile, what it uses.
void addAssets(Merge::Copy& copy, const QJsonObject& container, const Merge::Copy& from)
{
    const QStringList assets = BundleAssets::of(container);
    for (const QString& file : assets) {
        if (const QString path = from.files.value(file); !path.isEmpty()) {
            copy.files.insert(file, path);
        }
    }
}

void removeIfEmpty(const QString& bundlePath)
{
    QDirIterator it(bundlePath, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        if (it.fileName() != QLatin1String(".snb_marker")) {
            return;
        }
    }
    QDir(bundlePath).removeRecursively();
}

} // namespace

/// Which notebooks there are, and where.
struct FolderMerge::Places {
    QMap<QString, QStringList> byId;
    QStringList strays;  ///< Called like a notebook, but without a main file

    void look(const QStringList& folders)
    {
        QSet<QString> seen;
        for (const QString& folder : folders) {
            const auto see = [&](const QString& path) {
                if (seen.contains(path)) {
                    return;
                }
                seen.insert(path);
                if (const NotebookFile::Contents contents = NotebookFile::read(path); contents.ok()) {
                    byId[contents.id()].append(path);
                } else if (contents.status == NotebookFile::Contents::Status::None) {
                    strays.append(path);
                }
            };
            if (NotebookFile::exists(folder)) {
                see(folder);
                continue;
            }
            // Not what sync programs keep for themselves, like .stversions, nor what is in notebooks
            QStringList open{folder};
            while (!open.isEmpty()) {
                const QString in = open.takeFirst();
                const QFileInfoList entries = QDir(in).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
                for (const QFileInfo& entry : entries) {
                    const QString path = entry.filePath();
                    if (PlaceNames::isHidden(entry.fileName())) {
                        continue;
                    }
                    if (path.endsWith(QLatin1String(".snb"), Qt::CaseInsensitive)) {
                        if (!NotebookUpgrade::isOldCopy(path) || NotebookUpgrade::isOldCopy(folder + QStringLiteral("/x"))) {
                            see(path);
                        }
                    } else {
                        open.append(path);
                    }
                }
            }
        }
        for (QStringList& paths : byId) {
            paths.sort();
        }
        strays.sort();
    }

    /// The one of these that lacks nothing. Empty: none does.
    static QString whole(const QStringList& paths)
    {
        for (const QString& path : paths) {
            if (!isPart(path)) {
                return path;
            }
        }
        return {};
    }
    static bool isPart(const QString& path)
    {
        const QSet<QString> files = listed(NotebookFile::read(path).json);
        return std::any_of(files.cbegin(), files.cend(), [&path](const QString& file) {
            return !QFileInfo::exists(path + QLatin1Char('/') + file);
        });
    }
};

/// Takes the files of other notebooks out of this one.
bool FolderMerge::separate(const QString& bundlePath, Places& places, bool dryRun, QList<SyncResult>& results)
{
    const Merge::Conflicts conflicts = Merge::Conflicts::of(bundlePath);
    const NotebookFile::Contents own = NotebookFile::read(bundlePath);
    QMap<QString, QStringList> others;  // by id: main files
    const QStringList mains = conflicts.versions.value(kMain);
    for (const QString& path : mains) {
        const QString id = readMain(path).value(QLatin1String("id")).toString();
        if (!id.isEmpty() && id != own.id()) {
            others[id].append(path);
        }
    }
    const bool isStray = own.status == NotebookFile::Contents::Status::None;
    if (others.isEmpty() || !(isStray || (own.ok() && !own.old && own.mayEdit)) || !isQuiet(bundlePath)) {
        return false;
    }
    SyncResult result;
    result.path = bundlePath;
    const NotebookLock::Held lock = NotebookLock::take(bundlePath);
    if (!lock) {
        result.state = SyncResult::State::InUse;
        results.append(result);
        return false;
    }
    if (dryRun) {
        result.state = SyncResult::State::Done;
        result.message = isStray ? tr("only a part of a notebook is there") : tr("two notebooks are mixed in it");
        results.append(result);
        return true;
    }
    if (!BundleSave::finish(bundlePath)) {
        return false;
    }

    // Which versions of the pages and tiles are whose
    const Merge::Copy all = Merge::Copy::of(bundlePath);
    QMap<QString, QStringList> versions;
    for (auto it = all.files.cbegin(); it != all.files.cend(); ++it) {
        if (isContainer(it.key())) {
            versions[it.key()].append(it.value());
        }
    }
    for (auto it = conflicts.versions.cbegin(); it != conflicts.versions.cend(); ++it) {
        if (isContainer(it.key())) {
            versions[it.key()] += *it;
        }
    }
    QSet<QString> going;                 // paths that are only another notebook's
    QMap<QString, QStringList> staying;  // the versions of this one
    const auto isTheirs = [&others](const QString& file, const QString& path) {
        return std::any_of(others.cbegin(), others.cend(), [&](const QStringList& paths) {
            return std::any_of(paths.cbegin(), paths.cend(), [&](const QString& main) { return belongs(file, path, readMain(main)); });
        });
    };
    for (auto it = versions.cbegin(); it != versions.cend(); ++it) {
        for (const QString& path : *it) {
            // Nobody's stays as well
            if (belongs(it.key(), path, own.json) || !isTheirs(it.key(), path)) {
                staying[it.key()].append(path);
            }
        }
    }

    for (auto other = others.cbegin(); other != others.cend(); ++other) {
        QList<Merge::Copy> copies;
        for (const QString& main : *other) {
            const QJsonObject json = readMain(main);
            Merge::Copy copy;
            copy.files.insert(kMain, main);
            addAssets(copy, json, all);
            const QJsonArray pdfs = json.value(QLatin1String("pdfs")).toArray();
            for (const auto& pdf : pdfs) {
                const QString file = pdf.toObject().value(QLatin1String("bundled_file")).toString();
                if (const QString path = all.files.value(file); !path.isEmpty()) {
                    copy.files.insert(file, path);
                }
            }
            qsizetype most = 1;
            QMap<QString, QStringList> pages;
            for (auto it = versions.cbegin(); it != versions.cend(); ++it) {
                for (const QString& path : *it) {
                    if (belongs(it.key(), path, json)) {
                        pages[it.key()].append(path);
                        addAssets(copy, readContainer(path), all);
                        if (!staying.value(it.key()).contains(path)) {
                            going.insert(path);
                        }
                    }
                }
                most = std::max(most, pages.value(it.key()).size());
            }
            for (qsizetype round = 0; round < most; ++round) {
                Merge::Copy one = copy;
                for (auto it = pages.cbegin(); it != pages.cend(); ++it) {
                    one.files.insert(it.key(), it->value(std::min(round, it->size() - 1)));
                }
                copies.append(one);
            }
            going.insert(main);
        }

        QStringList elsewhere = places.byId.value(other.key());
        elsewhere.removeAll(bundlePath);
        SyncResult made;
        made.state = SyncResult::State::Done;
        if (!elsewhere.isEmpty()) {
            const QString whole = Places::whole(elsewhere);
            LocalMerge merge(whole.isEmpty() ? elsewhere.first() : whole, false);
            made.path = whole.isEmpty() ? elsewhere.first() : whole;
            bool ok = merge.open();
            for (const Merge::Copy& copy : std::as_const(copies)) {
                ok = ok && merge.add(copy, true);
            }
            ok = ok && merge.save();
            merge.tell(made);
            if (ok) {
                touchAll(made.path);
            }
        } else {
            Merge::Chain chain;
            chain.start(copies.first(), {});
            bool ok = true;
            for (qsizetype i = 1; i < copies.size() && ok; ++i) {
                ok = chain.add(copies[i], true) == Merge::Result::Error::None;
            }
            const QString folder = QFileInfo(bundlePath).path();
            const QString name = readMain(other->first()).value(QLatin1String("name")).toString();
            made.path = PlaceNames::freePath(folder, name.isEmpty() ? QFileInfo(bundlePath).completeBaseName() : name);
            made.isNew = true;
            const QString part = folder + QStringLiteral("/.") + QFileInfo(made.path).fileName() + QStringLiteral(".part");
            QDir(part).removeRecursively();
            const QMap<QString, QString> files = chain.now().files;
            for (auto it = files.cbegin(); it != files.cend() && ok; ++it) {
                const QString to = part + QLatin1Char('/') + it.key();
                ok = QDir().mkpath(QFileInfo(to).path()) && BundleSave::copyFile(it.value(), to);
            }
            ok = ok && QDir().rename(part, made.path);
            if (!ok) {
                QDir(part).removeRecursively();
                made.state = SyncResult::State::Failed;
                made.message = tr("Two notebooks are mixed in one folder and can't be separated.");
            } else {
                places.byId[other.key()].append(made.path);
            }
        }
        if (made.state != SyncResult::State::Done) {
            made.path = bundlePath;
            results.append(made);
            return false;  // all of it stays as it is
        }
        made.message = (isStray ? tr("a part of it was left in %1") : tr("was mixed with %1")).arg(QFileInfo(bundlePath).fileName());
        results.append(made);
    }

    // What is theirs goes only now, when it is safe there
    BundleSave save(bundlePath);
    const QDir folder(bundlePath);
    for (const QString& path : std::as_const(going)) {
        const QString file = folder.relativeFilePath(path);
        const QStringList mine = isContainer(file) ? staying.value(file) : QStringList();
        if (mine.isEmpty()) {
            save.remove(file);
        } else {
            // A tile: this notebook's is the one with the conflict name
            save.copy(mine.first(), file);
            save.remove(folder.relativeFilePath(mine.first()));
        }
    }
    if (!save.commit()) {
        result.state = SyncResult::State::Failed;
        result.message = tr("Two notebooks are mixed in one folder and can't be separated.");
        results.append(result);
        return false;
    }
    if (isStray) {
        removeIfEmpty(bundlePath);
    }
    return true;
}

/// Parts of a notebook go into the whole one.
void FolderMerge::gather(const QString& id, Places& places, const Options& options, QList<SyncResult>& results)
{
    const QStringList paths = places.byId.value(id);
    if (paths.size() < 2 || (!options.join && !std::any_of(paths.cbegin(), paths.cend(), Places::isPart))
        || !std::all_of(paths.cbegin(), paths.cend(), isQuiet)) {
        return;
    }
    QString into = Places::whole(paths);
    if (into.isEmpty()) {
        into = paths.first();
    }
    for (const QString& part : paths) {
        const bool isPart = Places::isPart(part);
        if (part == into || (!isPart && !options.join)) {
            continue;
        }
        SyncResult result;
        result.path = into;
        const NotebookLock::Held lock = NotebookLock::take(part);
        LocalMerge merge(into, options.dryRun);
        bool ok = lock && merge.open();
        if (!lock) {
            result.state = SyncResult::State::InUse;
        } else if (ok) {
            Merge::Copy theirs = Merge::Copy::of(part);
            // What isn't there wasn't deleted by anybody
            const QSet<QString> files = listed(NotebookFile::read(part).json);
            for (const QString& file : files) {
                if (const QString path = merge.chain().now().files.value(file); !path.isEmpty() && !theirs.files.contains(file)) {
                    theirs.files.insert(file, path);
                }
            }
            ok = merge.add(theirs, true) && merge.save();
        }
        if (lock) {
            merge.tell(result);
        }
        if (ok) {
            result.state = SyncResult::State::Done;
            result.message = (isPart ? tr("a part of it was left in %1") : tr("was also in %1")).arg(QFileInfo(part).fileName());
            if (!options.dryRun) {
                touchAll(into);
                QDir(part).removeRecursively();
                places.byId[id].removeAll(part);
            }
        }
        results.append(result);
    }
}

/// Pages without a main file go to the notebook that lists them.
void FolderMerge::takeStrays(const QString& folder, Places& places, bool dryRun, QList<SyncResult>& results)
{
    const Merge::Conflicts conflicts = Merge::Conflicts::of(folder);
    QMap<QString, QStringList> versions = conflicts.versions;
    const Merge::Copy left = Merge::Copy::of(folder);
    for (auto it = left.files.cbegin(); it != left.files.cend(); ++it) {
        versions[it.key()].prepend(it.value());
    }
    versions.removeIf([](const auto& entry) { return !isContainer(entry.key()); });
    if (versions.isEmpty() || !isQuiet(folder)) {
        return;
    }
    for (auto book = places.byId.cbegin(); book != places.byId.cend() && !versions.isEmpty(); ++book) {
        const QString whole = Places::whole(*book);
        const QString path = whole.isEmpty() ? book->first() : whole;
        const QJsonObject main = NotebookFile::read(path).json;
        const QSet<QString> files = listed(main);
        QMap<QString, QStringList> its;
        for (auto it = versions.cbegin(); it != versions.cend(); ++it) {
            for (const QString& version : *it) {
                if (files.contains(it.key()) && belongs(it.key(), version, main)) {
                    its[it.key()].append(version);
                }
            }
        }
        if (its.isEmpty()) {
            continue;
        }
        SyncResult result;
        result.path = path;
        LocalMerge merge(path, dryRun);
        bool ok = merge.open();
        bool more = ok;
        for (qsizetype round = 0; more && ok; ++round) {
            more = false;
            Merge::Copy theirs = merge.chain().now();
            for (auto it = its.cbegin(); it != its.cend(); ++it) {
                if (round < it->size()) {
                    more = true;
                    theirs.files.insert(it.key(), it->at(round));
                    addAssets(theirs, readContainer(it->at(round)), left);
                }
            }
            ok = !more || merge.add(theirs, true);
        }
        ok = ok && merge.save();
        merge.tell(result);
        if (ok) {
            result.state = SyncResult::State::Done;
            result.message = tr("a part of it was left in %1").arg(QFileInfo(folder).fileName());
            if (!dryRun) {
                touchAll(path);
            }
            for (auto it = its.cbegin(); it != its.cend(); ++it) {
                for (const QString& version : *it) {
                    if (!dryRun) {
                        QFile::remove(version);
                    }
                    versions[it.key()].removeAll(version);
                }
                if (versions.value(it.key()).isEmpty()) {
                    versions.remove(it.key());
                }
            }
        }
        results.append(result);
    }
    if (!dryRun && versions.isEmpty()) {
        // Pictures and notes that nobody else has are still there: then it stays
        const Merge::Copy rest = Merge::Copy::of(folder);
        for (auto it = rest.files.cbegin(); it != rest.files.cend(); ++it) {
            const bool known = std::any_of(places.byId.cbegin(), places.byId.cend(), [&it](const QStringList& paths) {
                return std::any_of(paths.cbegin(), paths.cend(), [&it](const QString& path) {
                    return QFileInfo::exists(path + QLatin1Char('/') + it.key());
                });
            });
            if (known || it.key().endsWith(QLatin1String(".ocr.json"))) {
                QFile::remove(it.value());
            }
        }
        removeIfEmpty(folder);
    }
}

QList<QStringList> FolderMerge::run(const QStringList& folders, const Options& options,
                                    const std::function<bool(const SyncResult&)>& report)
{
    const bool dryRun = options.dryRun;
    Places places;
    places.look(folders);
    QList<SyncResult> results;
    const auto tell = [&] {
        bool goOn = true;
        for (const SyncResult& result : std::as_const(results)) {
            goOn = report(result) && goOn;
        }
        results.clear();
        return goOn;
    };

    const QMap<QString, QStringList> before = places.byId;
    for (const QStringList& paths : before) {
        for (const QString& path : paths) {
            separate(path, places, dryRun, results);
            if (!tell()) {
                return {};
            }
        }
    }
    QStringList strays;
    for (const QString& folder : std::as_const(places.strays)) {
        separate(folder, places, dryRun, results);
        if (!tell()) {
            return {};
        }
        if (QFileInfo::exists(folder)) {
            strays.append(folder);
        }
    }
    QStringList all;
    for (const QStringList& paths : std::as_const(places.byId)) {
        all += paths;
    }
    all.sort();
    for (const QString& path : std::as_const(all)) {
        if (!report(LocalMerge::run(path, dryRun))) {
            return {};
        }
    }
    for (const QString& folder : std::as_const(strays)) {
        takeStrays(folder, places, dryRun, results);
        if (!tell()) {
            return {};
        }
    }
    const QStringList ids = places.byId.keys();
    for (const QString& id : ids) {
        gather(id, places, options, results);
        if (!tell()) {
            return {};
        }
    }
    QList<QStringList> twice;
    for (const QStringList& paths : std::as_const(places.byId)) {
        if (paths.size() > 1 && std::none_of(paths.cbegin(), paths.cend(), Places::isPart)) {
            twice.append(paths);
        }
    }
    return twice;
}
