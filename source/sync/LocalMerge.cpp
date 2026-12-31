// ============================================================================
// LocalMerge - Implementation
// ============================================================================

#include "LocalMerge.h"

#include "ConflictFiles.h"

#include "../core/BundleSave.h"
#include "../core/ContainerFile.h"
#include "../core/DeviceStore.h"
#include "../core/MarkdownNote.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookHistory.h"
#include "../core/Revision.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <optional>
#include <tuple>

namespace {

const QString kMain = QString::fromLatin1(NotebookFile::kName);

std::optional<QByteArray> readFile(const QString& path)
{
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

bool writeFile(const QString& path, const QByteArray& data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush();
}

/// Null if it can't be read, or never had one.
Revision revisionOf(const QString& file, const QByteArray& data)
{
    if (file.endsWith(QLatin1String(".md"))) {
        return MarkdownNote::fromData(QString(), data).revision;
    }
    bool ok = true;
    const Revision revision = Revision::read(ContainerFile::withoutStrokes(data, ok));
    return ok ? revision : Revision();
}

/// Up to which version of the history has everything been merged.
QString mergedPath(const QString& id, const QString& bundlePath, bool create)
{
    const QString folder = DeviceStore::folder(id, bundlePath, create);
    return folder.isEmpty() ? QString() : folder + QStringLiteral("/merged.json");
}

qint64 mergedUntil(const QString& id, const QString& bundlePath)
{
    const auto data = readFile(mergedPath(id, bundlePath, false));
    return data ? QJsonDocument::fromJson(*data).object().value(QLatin1String("until")).toInteger() : 0;
}

QList<NotebookHistory::Point> pointsToMerge(const NotebookHistory& history, qint64 after)
{
    QList<NotebookHistory::Point> points = history.points();
    points.removeIf([after](const NotebookHistory::Point& point) {
        return point.kind != NotebookHistory::Kind::Elsewhere || point.time <= after;
    });
    return points;
}

} // namespace

namespace Merge {

// ============================================================================
// Chain
// ============================================================================

void Chain::start(const Copy& mine, const Earlier& earlier)
{
    m_first = m_now = mine;
    m_earlier = earlier;
}

namespace {

// Another device in name, for as long as two copies are merged that one device has written
const QString kApart = QStringLiteral("apart:");

/// Calls @p change for each object with a time and a device: what was deleted, changed.
template <typename Change>
QJsonValue withStamps(const QJsonValue& value, const Change& change)
{
    if (value.isArray()) {
        QJsonArray array = value.toArray();
        for (qsizetype i = 0; i < array.size(); ++i) {
            array[i] = withStamps(array.at(i), change);
        }
        return array;
    }
    if (!value.isObject()) {
        return value;
    }
    QJsonObject object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.value().isArray() || it.value().isObject()) {
            it.value() = withStamps(it.value(), change);
        }
    }
    if (object.contains(QLatin1String("by")) && object.contains(QLatin1String("at"))) {
        ChangeStamp stamp{object.value(QLatin1String("by")).toString(), object.value(QLatin1String("at")).toString()};
        change(stamp);
        object[QLatin1String("by")] = stamp.by;
    }
    return object;
}

void sortRows(QList<Revision::Row>& rows)
{
    std::sort(rows.begin(), rows.end(), [](const Revision::Row& a, const Revision::Row& b) {
        return std::tie(a.from, a.by, a.to) < std::tie(b.from, b.by, b.to);
    });
}

/// "Theirs" as if another device had made what both copies don't have in common.
/// Nothing if no device has written in both.
std::optional<Revision> asOfAnother(const Revision& mine, const Revision& theirs, QHash<QString, QString>& since)
{
    Revision other = theirs;
    other.known.clear();
    for (const Revision::Row& row : theirs.known) {
        const bool both = std::any_of(mine.known.cbegin(), mine.known.cend(), [&row](const Revision::Row& r) {
            return r.by == row.by && r.to != row.to && r.from <= row.to && row.from <= r.to;
        });
        if (!both || row.from == row.to) {
            other.known.append(row);
            continue;
        }
        // Only its beginning is sure to be the same
        other.known.append({row.by, row.from, row.from});
        other.known.append({kApart + row.by, row.to, row.to});
        since.insert(row.by, row.from);
    }
    if (since.isEmpty()) {
        return {};
    }
    sortRows(other.known);
    if (since.contains(other.by) && other.at > since.value(other.by) && !(theirs.stamp() == mine.stamp())) {
        other.by = kApart + other.by;
    }
    return other;
}

QByteArray toApart(const QString& file, const QByteArray& mine, const QByteArray& theirs)
{
    QHash<QString, QString> since;
    if (file.endsWith(QLatin1String(".md"))) {
        MarkdownNote note = MarkdownNote::fromData(QString(), theirs);
        const auto other = asOfAnother(MarkdownNote::fromData(QString(), mine).revision, note.revision, since);
        if (!other) {
            return theirs;
        }
        note.revision = *other;
        return note.toData();
    }
    QJsonObject json = QJsonDocument::fromJson(theirs).object();
    const QJsonObject own = QJsonDocument::fromJson(mine).object();
    const auto other = asOfAnother(Revision::read(own), Revision::read(json), since);
    if (!other) {
        return theirs;
    }
    QSet<QString> common;
    withStamps(own, [&common](ChangeStamp& stamp) { common.insert(stamp.by + stamp.at); });
    json = withStamps(json, [&](ChangeStamp& stamp) {
        if (since.contains(stamp.by) && stamp.at > since.value(stamp.by) && !common.contains(stamp.by + stamp.at)) {
            stamp.by = kApart + stamp.by;
        }
    }).toObject();
    other->write(json);
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}

Revision fromApart(Revision revision)
{
    const auto real = [](QString& by) {
        if (by.startsWith(kApart)) {
            by = by.mid(kApart.size());
        }
    };
    real(revision.by);
    for (Revision::Row& row : revision.known) {
        real(row.by);
    }
    revision.known = Revision::united(revision.known);
    sortRows(revision.known);
    return revision;
}

QByteArray fromApart(const QString& file, const QByteArray& data)
{
    if (!data.contains(kApart.toUtf8())) {
        return data;
    }
    if (file.endsWith(QLatin1String(".md"))) {
        MarkdownNote note = MarkdownNote::fromData(QString(), data);
        note.revision = fromApart(note.revision);
        return note.toData();
    }
    QJsonObject json = withStamps(QJsonDocument::fromJson(data).object(), [](ChangeStamp& stamp) {
        if (stamp.by.startsWith(kApart)) {
            stamp.by = stamp.by.mid(kApart.size());
        }
    }).toObject();
    fromApart(Revision::read(json)).write(json);
    return file == kMain ? NotebookFile::toData(json) : QJsonDocument(json).toJson(QJsonDocument::Compact);
}

} // namespace

/// In a file that is there as long as the chain is. Empty if there is no space.
QString Chain::keep(const QByteArray& data)
{
    if (!m_made) {
        m_made = std::make_unique<QTemporaryDir>();
    }
    const QString path = m_made->filePath(QString::number(m_count++));
    return m_made->isValid() && writeFile(path, data) ? path : QString();
}

Result::Error Chain::add(const Copy& given, bool apart)
{
    Copy theirs = given;
    QHash<QString, QString> original;  // of files that were written for this only
    for (auto it = theirs.files.begin(); apart && it != theirs.files.end(); ++it) {
        const QString& file = it.key();
        const QString ours = m_now.files.value(file);
        if (ours.isEmpty() || ours == it.value() || file.endsWith(QLatin1String(".ocr.json"))
            || !(file.endsWith(QLatin1String(".json")) || file.endsWith(QLatin1String(".md")))) {
            continue;
        }
        const QByteArray data = readFile(it.value()).value_or(QByteArray());
        const QByteArray other = toApart(file, readFile(ours).value_or(QByteArray()), data);
        if (other != data) {
            const QString path = keep(other);
            if (path.isEmpty()) {
                return Result::Error::NoSpace;
            }
            original.insert(path, it.value());
            it.value() = path;
        }
    }
    const auto real = [&original](const QString& path) { return original.value(path, path); };

    const Result result = merge(m_now, theirs, m_earlier);
    if (!result.ok()) {
        return result.error;
    }
    QMap<QString, QString> others;
    Copy next = m_now;
    for (auto it = result.write.cbegin(); it != result.write.cend(); ++it) {
        const QByteArray data = apart ? fromApart(it.key(), it.value()) : it.value();
        const QString path = keep(data);
        if (path.isEmpty()) {
            return Result::Error::NoSpace;
        }
        const QString other = real(theirs.files.value(it.key()));
        if (!other.isEmpty() && other != m_now.files.value(it.key()) && readFile(other) != data) {
            others.insert(it.key(), other);
        }
        next.files[it.key()] = path;
    }
    for (auto it = result.copy.cbegin(); it != result.copy.cend(); ++it) {
        next.files[it.key()] = real(it.value());
    }
    for (const QString& file : result.remove) {
        next.files.remove(file);
    }
    m_now = next;
    if (!others.isEmpty()) {
        m_others.append(others);
    }

    m_justDamaged = result.report.damaged;
    for (QString& path : m_justDamaged) {
        path = real(path);
    }
    m_report.add(result.report);
    return Result::Error::None;
}

Result Chain::result() const
{
    Result result;
    result.report = m_report;
    result.others = m_others;
    const QString made = m_made ? m_made->path() + QLatin1Char('/') : QString();
    for (auto it = m_now.files.cbegin(); it != m_now.files.cend(); ++it) {
        const QString before = m_first.files.value(it.key());
        if (it.value() == before) {
            continue;
        }
        if (!made.isEmpty() && it.value().startsWith(made)) {
            const std::optional<QByteArray> data = readFile(it.value());
            if (!data) {
                result.error = Result::Error::NoSpace;
            } else if (data != readFile(before)) {
                result.write.insert(it.key(), *data);
            }
        } else {
            result.copy.insert(it.key(), it.value());
        }
    }
    for (auto it = m_first.files.cbegin(); it != m_first.files.cend(); ++it) {
        if (!m_now.files.contains(it.key())) {
            result.remove.append(it.key());
        }
    }
    return result;
}

// ============================================================================
// Conflicts
// ============================================================================

Conflicts Conflicts::of(const QString& bundlePath)
{
    Conflicts found;
    const QDir folder(QDir(bundlePath).absolutePath());
    QDirIterator it(folder.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString file = folder.relativeFilePath(path);
        const QString original = ConflictFiles::isLeftover(file) ? QString() : ConflictFiles::originalOf(file);
        if (original.endsWith(QLatin1String(".ocr.json"))) {
            found.derived.append(path);
        } else if (!original.isEmpty() && original != QLatin1String(NotebookFile::kOldName)) {
            found.versions[original].append(path);
        }
    }
    // Every device takes them in the same order. Else merging makes new conflicts.
    for (QStringList& paths : found.versions) {
        paths.sort();
    }
    return found;
}

int Conflicts::count() const
{
    int count = int(derived.size());
    for (const QStringList& paths : versions) {
        count += int(paths.size());
    }
    return count;
}

} // namespace Merge

// ============================================================================
// LocalMerge
// ============================================================================

LocalMerge::LocalMerge(const QString& bundlePath, bool dryRun)
    : m_path(QDir::cleanPath(QFileInfo(bundlePath).absoluteFilePath()))
    , m_dryRun(dryRun)
{
}

QString LocalMerge::text(Merge::Result::Error error)
{
    using Error = Merge::Result::Error;
    switch (error) {
    case Error::None: break;
    case Error::NotANotebook: return tr("The notebook can't be read.");
    case Error::OtherNotebook: return tr("This is another notebook with the same name.");
    case Error::OldFormat: return tr("The notebook is from SpeedyNote 1.x. Open it and change something first.");
    case Error::TooNew: return tr("A newer SpeedyNote is needed to change this notebook.");
    case Error::NoSpace: return tr("There is no space left on the disk.");
    }
    return {};
}

bool LocalMerge::fail(State state, const QString& message)
{
    m_state = state;
    m_message = message;
    return false;
}

bool LocalMerge::isNeeded(const QString& bundlePath)
{
    if (!Merge::Conflicts::of(bundlePath).isEmpty()) {
        return true;
    }
    const QString id = NotebookFile::read(bundlePath).id();
    // Without making a place for a notebook that has none
    return !DeviceStore::folder(id, bundlePath, false).isEmpty()
        && !pointsToMerge(NotebookHistory(id, bundlePath), mergedUntil(id, bundlePath)).isEmpty();
}

bool LocalMerge::open()
{
    m_lock = NotebookLock::take(m_path);
    if (!m_lock) {
        return fail(State::InUse, tr("The notebook is open."));
    }
    if (m_dryRun) {
        if (QFileInfo::exists(m_path + QLatin1Char('/') + QLatin1String(BundleSave::kFolder))) {
            return fail(State::Skipped, tr("Its last save was interrupted. That is finished first."));
        }
    } else if (!BundleSave::finish(m_path)) {
        return fail(State::Failed, tr("Its last save was interrupted and can't be finished."));
    }
    const NotebookFile::Contents contents = NotebookFile::read(m_path);
    if (!contents.ok()) {
        return fail(State::Failed, contents.error.isEmpty() ? text(Merge::Result::Error::NotANotebook) : contents.error);
    }
    if (contents.old) {
        return fail(State::Skipped, text(Merge::Result::Error::OldFormat));
    }
    if (!contents.mayEdit) {
        return fail(State::Skipped, text(Merge::Result::Error::TooNew));
    }
    m_id = contents.id();
    m_chain.start(Merge::Copy::of(m_path), Merge::fromHistory(m_id, m_path));
    return true;
}

bool LocalMerge::fromHistoryToMerge(QMap<QString, QStringList>& versions)
{
    // Another device changed a page while it was open here, and the app wrote over it
    const NotebookHistory history(m_id, m_path);
    const QList<NotebookHistory::Point> points = pointsToMerge(history, mergedUntil(m_id, m_path));
    for (const NotebookHistory::Point& point : points) {
        m_historyUntil = std::max(m_historyUntil, point.time);
        const QStringList files = history.changedSince(point.time);
        for (const QString& file : files) {
            // A page that was deleted since may have to come back: its deletion says of which
            // version it knew
            const bool isHere = m_chain.now().files.contains(file);
            const bool isPage = file.startsWith(QLatin1String("pages/")) && !file.endsWith(QLatin1String(".ocr.json"));
            if ((!file.endsWith(QLatin1String(".json")) && !file.endsWith(QLatin1String(".md"))) || (!isHere && !isPage)) {
                continue;
            }
            const std::optional<QByteArray> then = history.at(point.time, file);
            const std::optional<QByteArray> now = readFile(m_chain.now().files.value(file));
            const ChangeStamp stamp = then ? revisionOf(file, *then).stamp() : ChangeStamp();
            if (stamp.isNull() || (isHere && (!now || revisionOf(file, *now).knows(stamp)))) {
                continue;
            }
            if (!m_versions) {
                m_versions = std::make_unique<QTemporaryDir>();
            }
            const QString path = m_versions->filePath(QString::number(m_fromHistory++));
            if (!writeFile(path, *then)) {
                return fail(State::Failed, text(Merge::Result::Error::NoSpace));
            }
            versions[file].append(path);
        }
    }
    return true;
}

bool LocalMerge::addConflicts()
{
    const Merge::Conflicts conflicts = Merge::Conflicts::of(m_path);
    m_done = conflicts.derived;
    const QDir folder(m_path);

    const auto addAll = [&](const QMap<QString, QStringList>& versions, bool areFiles) {
        qsizetype most = 0;
        for (const QStringList& paths : versions) {
            most = std::max(most, paths.size());
        }
        for (qsizetype round = 0; round < most; ++round) {
            Merge::Copy theirs = m_chain.now();
            QMap<QString, QString> taken;
            for (auto it = versions.cbegin(); it != versions.cend(); ++it) {
                if (round < it->size()) {
                    taken.insert(it.key(), it->at(round));
                    theirs.files[it.key()] = it->at(round);
                }
            }
            Merge::Result::Error error = m_chain.add(theirs);
            if (error != Merge::Result::Error::None && error != Merge::Result::Error::NoSpace && taken.contains(kMain)) {
                // The rest may be fine without its main file
                if (areFiles) {
                    m_left.append(folder.relativeFilePath(taken.value(kMain)));
                }
                taken.remove(kMain);
                theirs.files[kMain] = m_chain.now().files.value(kMain);
                error = m_chain.add(theirs);
            }
            if (error != Merge::Result::Error::None) {
                return fail(State::Failed, text(error));
            }
            for (auto it = taken.cbegin(); areFiles && it != taken.cend(); ++it) {
                const bool damaged = m_chain.justDamaged().contains(it.value());
                damaged ? m_left.append(folder.relativeFilePath(it.value())) : m_done.append(it.value());
                m_conflictFiles += !damaged;
            }
        }
        return true;
    };
    QMap<QString, QStringList> fromHistory;
    return addAll(conflicts.versions, true) && fromHistoryToMerge(fromHistory) && addAll(fromHistory, false);
}

bool LocalMerge::add(const Merge::Copy& theirs, bool apart)
{
    const Merge::Result::Error error = m_chain.add(theirs, apart);
    switch (error) {
    case Merge::Result::Error::None: return true;
    case Merge::Result::Error::OldFormat:
    case Merge::Result::Error::TooNew: return fail(State::Skipped, text(error));
    default: return fail(State::Failed, text(error));
    }
}

bool LocalMerge::save()
{
    const Merge::Result result = m_chain.result();
    m_changed = !result.changesNothing();
    if (m_dryRun) {
        return true;
    }
    if (!result.ok() || !result.applyTo(m_path)) {
        return fail(State::Failed, tr("The merged notebook can't be saved."));
    }
    // Only now
    for (const QString& path : std::as_const(m_done)) {
        if (!QFile::remove(path) && QFileInfo::exists(path)) {
            m_left.append(QDir(m_path).relativeFilePath(path));
        }
    }
    m_done.clear();
    if (m_historyUntil > 0) {
        writeFile(mergedPath(m_id, m_path, true),
                  QJsonDocument(QJsonObject{{QStringLiteral("until"), m_historyUntil}}).toJson(QJsonDocument::Compact));
    }
    return true;
}

void SyncResult::add(const SyncResult& earlier)
{
    report.add(earlier.report);
    conflictFiles += earlier.conflictFiles;
    fromHistory += earlier.fromHistory;
    left += earlier.left;
    left.removeDuplicates();
    fetched += earlier.fetched;
    sent += earlier.sent;
    deletedThere += earlier.deletedThere;
}

void LocalMerge::tell(SyncResult& result) const
{
    result.report = m_chain.report();
    for (QString& path : result.report.damaged) {
        path = path.startsWith(m_path + QLatin1Char('/')) ? path.mid(m_path.size() + 1) : path;
    }
    result.conflictFiles = m_conflictFiles;
    result.fromHistory = m_fromHistory;
    result.left = m_left;
    result.message = m_message;
    switch (m_state) {
    case State::Ok: break;
    case State::InUse: result.state = SyncResult::State::InUse; break;
    case State::Skipped: result.state = SyncResult::State::Skipped; break;
    case State::Failed: result.state = SyncResult::State::Failed; break;
    }
}

SyncResult LocalMerge::run(const QString& bundlePath, bool dryRun)
{
    SyncResult result;
    LocalMerge merge(bundlePath, dryRun);
    result.path = merge.m_path;
    if (!isNeeded(bundlePath)) {
        return result;
    }
    if (merge.open() && merge.addConflicts() && merge.save()) {
        result.state = SyncResult::State::Done;
    }
    merge.tell(result);
    return result;
}
