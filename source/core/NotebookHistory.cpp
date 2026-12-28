// ============================================================================
// NotebookHistory - Implementation
// ============================================================================

#include "NotebookHistory.h"

#include "BundleAssets.h"
#include "BundleSave.h"
#include "ChangeList.h"
#include "DeviceStore.h"
#include "NotebookFile.h"
#include "NotebookIndex.h"
#include "Page.h"
#include "Revision.h"
#include "StorageCare.h"
#include "../platform/Patiently.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMultiHash>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <map>
#include <utility>

namespace {

using Kind = NotebookHistory::Kind;
using Point = NotebookHistory::Point;

constexpr const char* kFiles = "files/";
constexpr qint64 kLeastFree = 50 * 1024 * 1024;  // of the disk
constexpr const char* kPacked = ".z";
constexpr const char* kPlain = ".raw";
constexpr const char* kNone = ".none";
constexpr const char* kUnfinished = ".part";

QMutex s_mutex;  // points.json: read, changed and written
QMultiHash<QString, qint64> s_pins;  // Id of the notebook -> Point::opened

constexpr std::pair<Kind, const char*> kKinds[] = {
    {Kind::Saved, "saved"},
    {Kind::Opened, "opened"},
    {Kind::BeforeRestore, "before restore"},
    {Kind::Elsewhere, "elsewhere"},
    {Kind::BeforeMerge, "before merge"},
    {Kind::OtherCopy, "other copy"},
};

struct Points {
    qint64 last = 0;   ///< The latest time that was given to a point or copy
    qint64 saved = 0;  ///< Of the last save, if that didn't make a point
    qint64 opened = 0; ///< The latest that has, or had, a point of its own
    QList<Point> list;

    static QString path(const QString& folder) { return folder + QStringLiteral("/points.json"); }

    static Points read(const QString& folder)
    {
        Points points;
        QFile file(path(folder));
        // Without this, a list that can't be read right now would be replaced by an empty one
        if (!patiently([&] { return !file.exists() || file.open(QIODevice::ReadOnly); }) || !file.isOpen()) {
            return points;
        }
        const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
        points.last = json.value(QLatin1String("last")).toInteger();
        points.saved = json.value(QLatin1String("saved")).toInteger();
        points.opened = json.value(QLatin1String("opened")).toInteger();
        const QJsonArray list = json.value(QLatin1String("points")).toArray();
        for (const auto& value : list) {
            const QJsonObject entry = value.toObject();
            Point point;
            point.time = entry.value(QLatin1String("time")).toInteger();
            point.opened = entry.value(QLatin1String("opened")).toInteger();
            const QString kind = entry.value(QLatin1String("kind")).toString();
            for (const auto& [known, name] : kKinds) {
                if (kind == QLatin1String(name)) {
                    point.kind = known;
                }
            }
            points.list.append(point);
            points.last = std::max(points.last, point.time);
        }
        return points;
    }

    bool write(const QString& folder) const
    {
        QJsonArray array;
        for (const Point& point : list) {
            QJsonObject entry{{QStringLiteral("time"), point.time}};
            for (const auto& [kind, name] : kKinds) {
                if (point.kind == kind) {
                    entry[QStringLiteral("kind")] = QLatin1String(name);
                }
            }
            if (point.opened > 0) {
                entry[QStringLiteral("opened")] = point.opened;
            }
            array.append(entry);
        }
        const QByteArray data = QJsonDocument(QJsonObject{{QStringLiteral("last"), last},
                                                          {QStringLiteral("saved"), saved},
                                                          {QStringLiteral("opened"), opened},
                                                          {QStringLiteral("points"), array}})
                                    .toJson(QJsonDocument::Compact);
        return patiently([&] {
            QSaveFile file(path(folder));
            return QDir().mkpath(folder) && file.open(QIODevice::WriteOnly)
                && file.write(data) == data.size() && file.commit();
        });
    }

    /// Never twice the same, nor an earlier one, also if the clock is set back.
    qint64 next() { return last = std::max(NotebookHistory::clock(), last + 1); }
    qint64 newest() const { return list.isEmpty() ? 0 : list.last().time; }
};

bool isDerived(const QString& file)
{
    return file.endsWith(QLatin1String(".ocr.json"));
}

/// Text is made smaller; pictures and PDFs are packed already.
bool isPacked(const QString& file)
{
    return file.endsWith(QLatin1String(".json")) || file.endsWith(QLatin1String(".md"));
}

QJsonObject readJson(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

/// The earlier version of a page or tile as the next change of the current one: other
/// devices must not take it for an old file, nor what is no longer on it for new.
QByteArray asNextChange(const QJsonObject& earlier, const QString& currentPath)
{
    QJsonObject json = earlier;
    QJsonObject current = readJson(currentPath);
    if (current.isEmpty()) {
        current = json;
    }
    Page::FileState state{Revision::read(current), current.value(QLatin1String("deleted")).toArray(),
                          current.value(QLatin1String("changed")).toArray(), Page::FileContent::of(current)};
    state.next(Page::FileContent::of(json));
    json.remove(QLatin1String(Revision::kKnown));
    state.revision.write(json);
    for (const auto& [name, list] : {std::pair{"deleted", state.deleted}, {"changed", state.changed}}) {
        json.remove(QLatin1String(name));
        if (!list.isEmpty()) {
            json[QLatin1String(name)] = list;
        }
    }
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}

QJsonObject entryOf(const QJsonObject& main, const QString& list, const QString& id)
{
    const QJsonArray entries = main.value(list).toArray();
    for (const auto& entry : entries) {
        if (entry.toObject().value(QLatin1String("id")).toString() == id) {
            return entry.toObject();
        }
    }
    return {};
}

/// The same for the main file: pages and tiles that aren't in the earlier one are
/// noted as deleted.
QJsonObject mainAsNextChange(QJsonObject json, const QJsonObject& current, const QString& bundle)
{
    Revision revision = Revision::read(current);
    revision.next();
    revision.write(json);
    QJsonObject deleted = current.value(QLatin1String("deleted")).toObject();
    for (const char* kind : {"pages", "tiles", "layers"}) {
        const QString list = QLatin1String(kind);
        QSet<QString> there;
        const QJsonArray entries = json.value(list).toArray();
        for (const auto& entry : entries) {
            there.insert(entry.toObject().value(QLatin1String("id")).toString());
        }
        QJsonArray gone;
        const QJsonArray before = deleted.value(list).toArray();
        for (const auto& entry : before) {
            if (!there.contains(entry.toObject().value(QLatin1String("id")).toString())) {
                gone.append(entry);
            }
        }
        const QJsonArray now = current.value(list).toArray();
        QString last;
        for (const auto& entry : now) {
            const QString after = std::exchange(last, entry.toObject().value(QLatin1String("id")).toString());
            const QString id = entry.toObject().value(QLatin1String("id")).toString();
            if (!there.contains(id)) {
                QJsonObject note{{QStringLiteral("id"), id},
                                 {QStringLiteral("deleted_by"), revision.by},
                                 {QStringLiteral("deleted_at"), revision.at}};
                if (list == QLatin1String("pages")) {
                    if (!after.isEmpty()) {
                        note[QStringLiteral("after")] = after;
                    }
                    const QJsonValue known = readJson(bundle + QStringLiteral("/pages/") + id + QStringLiteral(".json"))
                                                 .value(QLatin1String(Revision::kKnown));
                    if (known.isArray()) {
                        note[QLatin1String(Revision::kKnown)] = known;
                    }
                }
                gone.append(note);
            }
        }
        deleted.remove(list);
        if (!gone.isEmpty()) {
            deleted[list] = gone;
        }
    }
    json.remove(QStringLiteral("deleted"));
    if (!deleted.isEmpty()) {
        json[QStringLiteral("deleted")] = deleted;
    }
    const QJsonArray changed = ChangeList::next(current.value(QLatin1String("changed")).toArray(),
                                                NotebookFile::changes(current, json), revision.stamp(),
                                                [](const QString&) { return false; });
    json.remove(QStringLiteral("changed"));
    if (!changed.isEmpty()) {
        json[QStringLiteral("changed")] = changed;
    }
    return json;
}

} // namespace

// ============================================================================
// Keeping
// ============================================================================

qint64 (*NotebookHistory::clock)() = &QDateTime::currentMSecsSinceEpoch;

NotebookHistory::NotebookHistory(const QString& notebookId, const QString& bundlePath)
    : m_id(notebookId)
    , m_bundle(bundlePath)
{
    const QString folder = DeviceStore::folder(notebookId, bundlePath, true);
    if (!folder.isEmpty()) {
        m_folder = folder + QLatin1Char('/') + QLatin1String(kFolder);
    }
}

QList<NotebookHistory::Copy> NotebookHistory::copies(const QString& folder)
{
    QList<Copy> list;
    const QFileInfoList files = QDir(folder).entryInfoList(QDir::Files);
    for (const QFileInfo& file : files) {
        bool ok = false;
        const qint64 until = file.completeBaseName().toLongLong(&ok);
        if (ok && file.suffix() != QLatin1String(kUnfinished + 1)) {
            list.append({until, file.filePath(), file.suffix() == QLatin1String(kNone + 1)});
        }
    }
    std::sort(list.begin(), list.end(), [](const Copy& a, const Copy& b) { return a.until < b.until; });
    return list;
}

bool NotebookHistory::store(const QString& source, const QString& folder, qint64 until)
{
    const QString stem = folder + QLatin1Char('/') + QString::number(until);
    if (!QDir().mkpath(folder)) {
        return false;
    }
    QFile in(source);
    if (!in.exists()) {
        QFile none(stem + QLatin1String(kNone));
        return none.open(QIODevice::WriteOnly);
    }
    // Under another name until it is complete
    const QString unfinished = stem + QLatin1String(kUnfinished);
    const bool packed = isPacked(folder);
    if (packed) {
        QFile out(unfinished);
        if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly)) {
            return false;
        }
        const QByteArray data = qCompress(in.readAll(), 1);
        if (in.error() != QFileDevice::NoError || out.write(data) != data.size() || !out.flush()) {
            out.remove();
            return false;
        }
    } else if (!QFile::copy(source, unfinished)) {
        QFile::remove(unfinished);
        return false;
    }
    return patiently([&] { return QFile::rename(unfinished, stem + QLatin1String(packed ? kPacked : kPlain)); });
}

void NotebookHistory::replacing(const QStringList& files, const Before& before)
{
    if (m_folder.isEmpty()) {
        return;
    }
    // Rather than the notebook failing to be saved
    if (StorageCare::freeBytes(m_folder) < kLeastFree && !StorageCare::makeRoom(m_folder, 2 * kLeastFree)) {
        forget(0);
        return;
    }
    qint64 until = 0;
    QStringList needed;
    {
        const QMutexLocker lock(&s_mutex);
        Points points = Points::read(m_folder);
        const qsizetype count = points.list.size();
        const bool hadSaved = points.saved > 0;
        // The last save came too soon after a point, but what it left stayed for a while
        if (points.saved > points.newest() && clock() - points.saved >= everyMs) {
            points.list.append({points.saved, Kind::Saved, 0});
        }
        points.saved = 0;
        if (before.openedAt > points.opened) {
            points.opened = before.openedAt;
            points.last = std::max(points.last + 1, before.openedAt);
            points.list.append({points.last, Kind::Opened, before.openedAt});
        }
        if (before.kind) {
            points.list.append({points.next(), *before.kind, 0});
        }
        const qint64 newest = points.newest();
        if (newest == 0) {
            return;  // no point would need them
        }
        for (const QString& file : files) {
            if (isDerived(file)) {
                continue;
            }
            const QList<Copy> earlier = copies(copiesOf(file));
            if (earlier.isEmpty() || newest >= earlier.last().until) {
                needed.append(file);
            }
        }
        if (needed.isEmpty() && points.list.size() == count && !hadSaved) {
            return;
        }
        until = points.next();
        if (!points.write(m_folder)) {
            qWarning() << "NotebookHistory: cannot write to" << m_folder;
            QFile::remove(Points::path(m_folder));  // they would be wrong from now on
            return;
        }
    }
    for (const QString& file : std::as_const(needed)) {
        const QString source = m_bundle + QLatin1Char('/') + file;
        // Twice, as thinning out may just have removed the empty folder
        if (!store(source, copiesOf(file), until) && !store(source, copiesOf(file), until)) {
            qWarning() << "NotebookHistory: cannot copy" << file << "of" << m_bundle;
            const QList<Copy> earlier = copies(copiesOf(file));
            forget(earlier.isEmpty() ? 0 : earlier.last().until);
        }
    }
}

void NotebookHistory::forget(qint64 from)
{
    const QMutexLocker lock(&s_mutex);
    Points points = Points::read(m_folder);
    if (points.list.removeIf([from](const Point& point) { return point.time >= from; }) > 0
        && !points.write(m_folder)) {
        QFile::remove(Points::path(m_folder));
    }
}

void NotebookHistory::replaced()
{
    if (m_folder.isEmpty()) {
        return;
    }
    const QMutexLocker lock(&s_mutex);
    Points points = Points::read(m_folder);
    const qint64 newest = points.newest();
    const qint64 now = points.next();
    if (newest == 0 || now - newest >= everyMs) {
        points.list.append({now, Kind::Saved, 0});
        points.saved = 0;
    } else {
        points.saved = now;
    }
    points.write(m_folder);
}

void NotebookHistory::replacedByMerge(const QList<QMap<QString, QString>>& others)
{
    if (m_folder.isEmpty()) {
        return;
    }
    QList<qint64> until;
    {
        const QMutexLocker lock(&s_mutex);
        Points points = Points::read(m_folder);
        for (qsizetype i = 0; i < others.size(); ++i) {
            points.list.append({points.next(), Kind::OtherCopy, 0});
            until.append(points.next());
        }
        points.list.append({points.next(), Kind::Saved, 0});
        points.saved = 0;
        if (!points.write(m_folder)) {
            return;
        }
    }
    for (qsizetype i = 0; i < others.size(); ++i) {
        for (auto it = others[i].cbegin(); it != others[i].cend(); ++it) {
            if (!isDerived(it.key()) && !store(it.value(), copiesOf(it.key()), until[i])) {
                qWarning() << "NotebookHistory: cannot copy" << it.value();
            }
        }
    }
}

bool NotebookHistory::keep(const QString& file)
{
    if (m_folder.isEmpty() || points().isEmpty()) {
        return true;
    }
    qint64 until = 0;
    {
        const QMutexLocker lock(&s_mutex);
        Points points = Points::read(m_folder);
        until = points.next();
        if (!points.write(m_folder)) {
            return false;
        }
    }
    return store(m_bundle + QLatin1Char('/') + file, copiesOf(file), until);
}

// ============================================================================
// Looking
// ============================================================================

QList<Point> NotebookHistory::points() const
{
    const QMutexLocker lock(&s_mutex);  // on Windows, it can't be replaced while it is being read
    return m_folder.isEmpty() ? QList<Point>() : Points::read(m_folder).list;
}

NotebookHistory::Found NotebookHistory::look(qint64 point, const QString& file, QByteArray& data) const
{
    const QList<Copy> all = m_folder.isEmpty() ? QList<Copy>() : copies(copiesOf(file));
    const auto copy = std::find_if(all.cbegin(), all.cend(), [&](const Copy& c) { return c.until > point; });
    if (copy != all.cend() && copy->none) {
        return Found::No;
    }
    QFile in(copy != all.cend() ? copy->path : BundleSave::currentPath(m_bundle, file));
    if (copy == all.cend() && !in.exists()) {
        return Found::No;
    }
    if (!in.open(QIODevice::ReadOnly)) {
        return Found::Damaged;
    }
    data = in.readAll();
    if (copy != all.cend() && isPacked(file)) {
        data = qUncompress(data);
        return data.isEmpty() ? Found::Damaged : Found::Yes;
    }
    return in.error() == QFileDevice::NoError ? Found::Yes : Found::Damaged;
}

std::optional<QByteArray> NotebookHistory::at(qint64 point, const QString& file) const
{
    QByteArray data;
    return look(point, file, data) == Found::Yes ? std::optional<QByteArray>(data) : std::nullopt;
}

std::optional<QByteArray> NotebookHistory::latest(const QString& file,
                                                 const std::function<bool(const QByteArray&)>& fits) const
{
    const QList<Copy> all = m_folder.isEmpty() ? QList<Copy>() : copies(copiesOf(file));
    for (auto copy = all.crbegin(); copy != all.crend(); ++copy) {
        QFile in(copy->path);
        if (copy->none || !in.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray data = isPacked(file) ? qUncompress(in.readAll()) : in.readAll();
        if (!data.isEmpty() && fits(data)) {
            return data;
        }
    }
    return {};
}

QStringList NotebookHistory::filesIn(const QString& folder)
{
    // The folders in which the copies are, whose names are the files'
    const QDir all(folder + QLatin1Char('/') + QLatin1String(kFiles));
    QSet<QString> files;
    QDirIterator it(all.path(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        files.insert(all.relativeFilePath(it.fileInfo().path()));
    }
    return {files.cbegin(), files.cend()};
}

QStringList NotebookHistory::changedSince(qint64 point) const
{
    QStringList files = m_folder.isEmpty() ? QStringList() : filesIn(m_folder);
    files.removeIf([&](const QString& file) {
        const QList<Copy> all = copies(copiesOf(file));
        return all.isEmpty() || all.last().until <= point;
    });
    files.sort();
    return files;
}

QJsonObject NotebookHistory::mainFileAt(qint64 point) const
{
    if (const auto data = at(point, QLatin1String(NotebookFile::kName))) {
        return QJsonDocument::fromJson(*data).object();
    }
    QJsonObject view;
    const auto old = at(point, QLatin1String(NotebookFile::kOldName));
    return old ? NotebookFile::fromV3(QJsonDocument::fromJson(*old).object(), view) : QJsonObject();
}

QList<Point> NotebookHistory::pointsOf(const QString& stem) const
{
    QList<Point> found;
    const QList<Point> all = points();
    const QString list = stem.section(QLatin1Char('/'), 0, 0);
    const QString id = stem.section(QLatin1Char('/'), 1);
    const QList<Copy> versions = copies(copiesOf(stem + QStringLiteral(".json")));
    qint64 from = 0;
    for (const Copy& copy : versions) {
        const auto last = std::find_if(all.crbegin(), all.crend(), [&](const Point& p) { return p.time < copy.until; });
        // Without a file, it may have been a page of a PDF with nothing on it
        if (last != all.crend() && last->time >= from
            && (!copy.none || !entryOf(mainFileAt(last->time), list, id).isEmpty())) {
            found.append(*last);
        }
        from = copy.until;
    }
    return found;
}

// ============================================================================
// Going back
// ============================================================================

bool NotebookHistory::restore(qint64 point)
{
    IndexWork::stop(m_bundle);
    if (m_folder.isEmpty() || !BundleSave::finish(m_bundle)) {
        return false;
    }
    const QString main = QLatin1String(NotebookFile::kName);
    const QString oldMain = QLatin1String(NotebookFile::kOldName);
    const QJsonObject current = NotebookFile::read(m_bundle).json;
    const QJsonObject target = mainFileAt(point);
    if (current.isEmpty() || target.isEmpty()) {
        qWarning() << "NotebookHistory: no version of" << m_bundle << "at" << point;
        return false;
    }
    // From before the upgrade to format 4: all of it goes back to the old format
    const bool toOld = !at(point, main);

    BundleSave save(m_bundle);
    const QStringList files = changedSince(point);
    for (const QString& file : files) {
        if (file == main || file == oldMain) {
            continue;
        }
        const bool isContainer = file.startsWith(QLatin1String("pages/")) || file.startsWith(QLatin1String("tiles/"));
        const QString path = m_bundle + QLatin1Char('/') + file;
        QByteArray data;
        switch (look(point, file, data)) {
        case Found::Damaged:
            qWarning() << "NotebookHistory: a copy is damaged, nothing is restored:" << file;
            return false;
        case Found::Yes:
            save.write(file, [=] {
                return isContainer && !toOld ? asNextChange(QJsonDocument::fromJson(data).object(), path) : data;
            });
            break;
        case Found::No:
            // Other files that came since do no harm, and are cleaned up if nothing uses them
            if (isContainer && !toOld && file.startsWith(QLatin1String("tiles/")) && QFileInfo::exists(path)) {
                const QJsonObject empty{{QStringLiteral("empty"), true}, {QStringLiteral("layers"), QJsonArray()}};
                save.write(file, [=] { return asNextChange(empty, path); });  // see PageSnapshot::ofEmptyTile()
            } else if (isContainer) {
                save.remove(file);
            }
            break;
        }
        if (isContainer) {
            save.remove(file.chopped(5) + QStringLiteral(".ocr.json"));
        }
    }
    if (toOld) {
        save.write(oldMain, *at(point, oldMain));
        save.remove(main);
    } else {
        save.write(main, NotebookFile::toData(mainAsNextChange(target, current, m_bundle)));
        save.remove(oldMain);
    }
    save.setBeforeReplacing([this](const QStringList& replaced) {
        replacing(replaced, {0, Kind::BeforeRestore});
    });
    return save.commit();
}

bool NotebookHistory::restorePage(qint64 point, const QString& pageId)
{
    IndexWork::stop(m_bundle);
    if (m_folder.isEmpty() || !BundleSave::finish(m_bundle)) {
        return false;
    }
    const NotebookFile::Contents contents = NotebookFile::read(m_bundle);
    const QJsonObject before = mainFileAt(point);
    const QString list = QStringLiteral("pages");
    const QJsonObject entry = entryOf(before, list, pageId);
    if (!contents.ok() || contents.old || entry.isEmpty()) {
        return false;
    }
    QJsonObject main = contents.json;
    BundleSave save(m_bundle);

    // Its place: after the page it followed then
    QJsonArray pages = main.value(list).toArray();
    int index = -1;
    QHash<QString, int> places;
    for (int i = 0; i < pages.size(); ++i) {
        places.insert(pages.at(i).toObject().value(QLatin1String("id")).toString(), i);
    }
    if (places.contains(pageId)) {
        index = places.value(pageId);
        pages[index] = entry;
    } else {
        const QJsonArray then = before.value(list).toArray();
        index = 0;
        for (const auto& value : then) {
            const QString id = value.toObject().value(QLatin1String("id")).toString();
            if (id == pageId) {
                break;
            }
            if (places.contains(id)) {
                index = places.value(id) + 1;
            }
        }
        pages.insert(index, entry);
    }
    main[list] = pages;

    // Also what else it needs, if that is gone
    const auto bringBack = [&](const QString& file) {
        QByteArray data;
        if (!file.isEmpty() && !QFileInfo::exists(m_bundle + QLatin1Char('/') + file)
            && look(point, file, data) == Found::Yes) {
            save.write(file, data);
        }
    };
    if (const QString pdf = entry.value(QLatin1String("pdf")).toString(); entry.contains(QLatin1String("pdf_page"))) {
        const auto find = [&pdf](const QJsonObject& in) {
            const QJsonArray all = in.value(QLatin1String("pdfs")).toArray();
            for (const auto& value : all) {
                const QJsonObject source = value.toObject();
                if (pdf.isEmpty() ? source.value(QLatin1String("primary")).toBool()
                                  : source.value(QLatin1String("id")).toString() == pdf) {
                    return source;
                }
            }
            return QJsonObject();
        };
        if (const QJsonObject source = find(before); find(main).isEmpty() && !source.isEmpty()) {
            QJsonArray pdfs = main.value(QLatin1String("pdfs")).toArray();
            pdfs.append(source);
            main[QStringLiteral("pdfs")] = pdfs;
            bringBack(source.value(QLatin1String("bundled_file")).toString());
        }
    }
    const QString file = QStringLiteral("pages/") + pageId + QStringLiteral(".json");
    QByteArray data;
    switch (look(point, file, data)) {
    case Found::Damaged:
        return false;
    case Found::Yes: {
        const QStringList assets = BundleAssets::of(QJsonDocument::fromJson(data).object());
        for (const QString& asset : assets) {
            bringBack(asset);
        }
        save.write(file, asNextChange(QJsonDocument::fromJson(data).object(), m_bundle + QLatin1Char('/') + file));
        break;
    }
    case Found::No:
        save.remove(file);  // a page of a PDF with nothing on it
        break;
    }
    save.remove(file.chopped(5) + QStringLiteral(".ocr.json"));
    // It is what is there now with one more page, so nothing is noted as deleted
    save.write(QLatin1String(NotebookFile::kName), NotebookFile::toData(mainAsNextChange(main, contents.json, m_bundle)));
    save.setBeforeReplacing([this](const QStringList& replaced) {
        replacing(replaced, {0, Kind::BeforeRestore});
    });
    return save.commit();
}

// ============================================================================
// Limits
// ============================================================================

NotebookHistory::Pin::Pin(const QString& notebookId, qint64 openedAt)
    : m_pin(notebookId, openedAt)
{
    const QMutexLocker lock(&s_mutex);
    s_pins.insert(m_pin.first, m_pin.second);
}

NotebookHistory::Pin::~Pin()
{
    const QMutexLocker lock(&s_mutex);
    // Not remove(), which would take those of others with the same time as well
    if (const auto it = s_pins.constFind(m_pin.first, m_pin.second); it != s_pins.cend()) {
        s_pins.erase(it);
    }
}

template <typename Keep>
void NotebookHistory::reduce(const QString& folder, Keep keep)
{
    QList<Point> left;
    qint64 last = 0;
    {
        const QMutexLocker lock(&s_mutex);
        Points points = Points::read(folder);
        const QList<qint64> pinned = s_pins.values();
        const qsizetype before = points.list.size();
        last = points.last;
        QList<Point> all = points.list;
        points.list.clear();
        for (qsizetype i = 0; i < all.size(); ++i) {
            if (keep(all, i) || (all[i].opened > 0 && pinned.contains(all[i].opened))) {
                points.list.append(all[i]);
            }
        }
        left = points.list;
        if (left.size() != before && !points.write(folder)) {
            return;
        }
    }
    const QStringList files = filesIn(folder);
    for (const QString& file : files) {
        const QString place = folder + QLatin1Char('/') + QLatin1String(kFiles) + file;
        const QList<Copy> all = copies(place);
        qint64 from = 0;
        for (const Copy& copy : all) {
            const bool needed = std::any_of(left.cbegin(), left.cend(), [&](const Point& p) {
                return p.time >= from && p.time < copy.until;
            });
            // Later ones may be for a point made since the list was read
            if (!needed && copy.until <= last) {
                QFile::remove(copy.path);
            }
            from = copy.until;
        }
        const QFileInfoList rest = QDir(place).entryInfoList({QLatin1Char('*') + QLatin1String(kUnfinished)}, QDir::Files);
        for (const QFileInfo& unfinished : rest) {
            if (unfinished.lastModified() < QDateTime::currentDateTime().addSecs(-3600)) {
                QFile::remove(unfinished.filePath());
            }
        }
        QDir().rmdir(place);  // only if it is empty
    }
    if (left.isEmpty()) {
        // Without copies, there are only empty folders. Points may have come meanwhile.
        const QMutexLocker lock(&s_mutex);
        if (Points::read(folder).list.isEmpty() && filesIn(folder).isEmpty()) {
            QDir(folder).removeRecursively();
        }
    }
}

void NotebookHistory::thinOut(const QString& folder, qint64 now)
{
    constexpr qint64 kHour = 60 * 60 * 1000;
    constexpr qint64 kDay = 24 * kHour;
    reduce(folder, [&](const QList<Point>& all, qsizetype i) {
        const qint64 age = now - all[i].time;
        if (age < kHour) {
            return true;
        }
        if (age >= kDays * kDay) {
            return false;
        }
        if (all[i].kind != Kind::Saved && all[i].kind != Kind::Opened) {
            return true;  // few, and nobody knows when they are looked for
        }
        // The last one of each hour or day
        const qint64 step = age < kDay ? kHour : kDay;
        return i + 1 == all.size() || all[i].time / step != all[i + 1].time / step;
    });
}

QList<std::pair<qint64, qint64>> NotebookHistory::costs(const QString& folder)
{
    QList<Point> all;
    QSet<qint64> pinned;
    {
        const QMutexLocker lock(&s_mutex);
        all = Points::read(folder).list;
        const QList<qint64> pins = s_pins.values();
        for (const Point& point : std::as_const(all)) {
            if (point.opened > 0 && pins.contains(point.opened)) {
                pinned.insert(point.time);
            }
        }
    }
    std::map<qint64, qint64> bytes;
    for (const Point& point : std::as_const(all)) {
        if (!pinned.contains(point.time)) {
            bytes[point.time] = 0;
        }
    }
    const QStringList files = filesIn(folder);
    for (const QString& file : files) {
        qint64 from = 0;
        const QList<Copy> versions = copies(folder + QLatin1Char('/') + QLatin1String(kFiles) + file);
        for (const Copy& copy : versions) {
            qint64 last = 0;
            bool stays = false;
            for (const Point& point : std::as_const(all)) {
                if (point.time >= from && point.time < copy.until) {
                    last = point.time;
                    stays = stays || pinned.contains(point.time);
                }
            }
            if (last > 0 && !stays) {
                bytes[last] += QFileInfo(copy.path).size();
            }
            from = copy.until;
        }
    }
    return {bytes.cbegin(), bytes.cend()};
}

void NotebookHistory::dropUntil(const QString& folder, qint64 time)
{
    reduce(folder, [time](const QList<Point>& all, qsizetype i) { return all[i].time > time; });
}
