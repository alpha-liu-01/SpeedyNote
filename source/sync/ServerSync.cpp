// ============================================================================
// ServerSync - Implementation
// ============================================================================

#include "ServerSync.h"

#include "ConflictFiles.h"

#include "../batch/BundleDiscovery.h"
#include "../core/BundleSave.h"
#include "../core/DeviceStore.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookUpgrade.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QTimer>

#include <algorithm>

namespace {

const QString kMain = QString::fromLatin1(NotebookFile::kName);
constexpr qint64 kJustNowMs = 3000;

QJsonObject readJson(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

bool writeJson(const QString& path, const QJsonObject& json)
{
    QSaveFile file(path);
    const QByteArray data = QJsonDocument(json).toJson(QJsonDocument::Compact);
    return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) && file.write(data) == data.size()
        && file.commit();
}

QString shortHash(const QString& text)
{
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
}

/// Empty if it can't be read
QByteArray hashOf(const QString& path)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result().toHex() : QByteArray();
}

QString folderOf(const QString& path)
{
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    return slash < 0 ? QString() : path.left(slash);
}

bool isContainer(const QString& file)
{
    return file.startsWith(QLatin1String("pages/")) || file.startsWith(QLatin1String("tiles/"));
}

bool isText(const QString& file)
{
    return file.endsWith(QLatin1String(".json")) || file.endsWith(QLatin1String(".md"));
}

/// Of a page or tile
QString idOf(const QString& file)
{
    return file.section(QLatin1Char('/'), 1).section(QLatin1Char('.'), 0, 0);
}

QSet<QString> idsIn(const QJsonValue& list)
{
    QSet<QString> ids;
    const QJsonArray array = list.toArray();
    for (const auto& value : array) {
        ids.insert(value.toObject().value(QLatin1String("id")).toString());
    }
    return ids;
}

/// What the main file says about pages and tiles
struct Listed {
    QSet<QString> withFile;  ///< Those that should have one
    QSet<QString> deleted;

    explicit Listed(const QJsonObject& main)
    {
        const QJsonArray pages = main.value(QLatin1String("pages")).toArray();
        for (const auto& value : pages) {
            const QJsonObject page = value.toObject();
            if (!page.contains(QLatin1String("pdf_page")) || page.value(QLatin1String("has_file")).toBool()) {
                withFile.insert(page.value(QLatin1String("id")).toString());
            }
        }
        withFile.unite(idsIn(main.value(QLatin1String("tiles"))));
        const QJsonObject gone = main.value(QLatin1String("deleted")).toObject();
        deleted = idsIn(gone.value(QLatin1String("pages")));
    }
};

/// Those of @p assets that something in the notebook names.
QSet<QString> mentioned(const QStringList& assets, const QStringList& texts)
{
    QSet<QString> found;
    for (const QString& path : texts) {
        QFile file(path);
        if (found.size() == assets.size() || !file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray data = file.readAll();
        for (const QString& asset : assets) {
            if (!found.contains(asset) && data.contains(QFileInfo(asset).completeBaseName().toUtf8())) {
                found.insert(asset);
            }
        }
    }
    return found;
}

QStringList textsOf(const QMap<QString, QString>& files)
{
    QStringList paths;
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        if (it.key().endsWith(QLatin1String(".json")) && !it.key().endsWith(QLatin1String(".ocr.json"))) {
            paths.append(it.value());
        }
    }
    return paths;
}

/// Not in a folder of a sync program, or for 1.x
bool isWanted(const QString& path)
{
    const QStringList names = path.split(QLatin1Char('/'));
    return std::none_of(names.cbegin(), names.cend(), [](const QString& name) { return name.startsWith(QLatin1Char('.')); })
        && !NotebookUpgrade::isOldCopy(QStringLiteral("/x/") + path);
}

bool isNotebook(const QString& path)
{
    return path.endsWith(QLatin1String(".snb"), Qt::CaseInsensitive);
}

void before(const char* step)
{
    if (ServerSync::s_before) {
        ServerSync::s_before(step);
    }
}

} // namespace

ServerSync::ServerSync(const Options& options)
    : m_options(options)
    , m_dav(options.login, options.cancelled)
    , m_folder(QDir::cleanPath(QFileInfo(options.folder).absoluteFilePath()))
{
}

ServerSync::~ServerSync() = default;

bool ServerSync::stop(WebDav::Error error, const QString& message)
{
    m_error = error;
    m_message = message;
    return false;
}

ServerSync::Next ServerSync::failed(const WebDav::Job& job, SyncResult& result)
{
    switch (job.error) {
    case WebDav::Error::Changed:
    case WebDav::Error::NotFound:
        // Another device was faster
        result.message = job.text;
        return Next::Again;
    case WebDav::Error::Cancelled:
    case WebDav::Error::Network:
    case WebDav::Error::Encryption:
    case WebDav::Error::Login:
    case WebDav::Error::Disk:
        result.state = SyncResult::State::Failed;
        result.message = job.text;
        stop(job.error, job.text);
        return Next::Stop;
    default:
        result.state = SyncResult::State::Failed;
        result.message = job.text;
        // Once, it may be about this file. But not with one notebook after the other.
        if (job.error == WebDav::Error::Server && ++m_troubles == 3) {
            stop(job.error, job.text);
            return Next::Stop;
        }
        return Next::Done;
    }
}

void ServerSync::wait(int ms)
{
    QElapsedTimer time;
    time.start();
    while (time.elapsed() < ms && !(m_options.cancelled && m_options.cancelled->load())) {
        QEventLoop loop;
        QTimer::singleShot(std::min<qint64>(100, ms - time.elapsed() + 1), &loop, &QEventLoop::quit);
        loop.exec();
    }
}

// ============================================================================
// Notes
// ============================================================================

QString ServerSync::stateFile(const QString& path) const
{
    return m_store + QStringLiteral("/notebooks/") + shortHash(path) + QStringLiteral(".json");
}

QString ServerSync::workFolder(const QString& path) const
{
    return m_store + QStringLiteral("/work/") + shortHash(path);
}

ServerSync::State ServerSync::readState(const QString& path) const
{
    const QJsonObject json = readJson(stateFile(path));
    State state;
    state.path = path;
    state.id = json.value(QLatin1String("id")).toString();
    state.folderTag = json.value(QLatin1String("folder")).toString();
    const QJsonObject files = json.value(QLatin1String("files")).toObject();
    for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
        const QJsonArray file = it.value().toArray();
        state.files.insert(it.key(), {file.at(0).toString(), file.at(1).toString().toLatin1(),
                                      qint64(file.at(2).toDouble()), qint64(file.at(3).toDouble())});
    }
    return state;
}

void ServerSync::writeState(const State& state)
{
    if (m_options.dryRun) {
        return;
    }
    QJsonObject files;
    for (auto it = state.files.cbegin(); it != state.files.cend(); ++it) {
        files[it.key()] = QJsonArray{it->signature, QString::fromLatin1(it->hash), double(it->size), double(it->modified)};
    }
    const QJsonObject json{{QStringLiteral("path"), state.path}, {QStringLiteral("id"), state.id},
                           {QStringLiteral("folder"), state.folderTag}, {QStringLiteral("files"), files}};
    if (!writeJson(stateFile(state.path), json)) {
        // Without it, everything is looked at again
        qWarning() << "ServerSync: cannot write" << stateFile(state.path);
        QFile::remove(stateFile(state.path));
    }
    m_known.insert(state.path, state.id);
}

void ServerSync::forgetState(const QString& path)
{
    m_known.remove(path);
    if (!m_options.dryRun) {
        QFile::remove(stateFile(path));
        QDir(workFolder(path)).removeRecursively();
    }
}

void ServerSync::readFetched(const QString& path)
{
    m_fetched.clear();
    const QJsonObject json = readJson(workFolder(path) + QStringLiteral("/fetched.json"));
    for (auto it = json.constBegin(); it != json.constEnd(); ++it) {
        const QJsonArray file = it.value().toArray();
        if (QFileInfo::exists(workFolder(path) + QStringLiteral("/files/") + it.key())) {
            m_fetched.insert(it.key(), {file.at(0).toString(), file.at(1).toString(), file.at(2).toString().toLatin1()});
        }
    }
}

void ServerSync::writeFetched(const QString& path) const
{
    QJsonObject json;
    for (auto it = m_fetched.cbegin(); it != m_fetched.cend(); ++it) {
        json[it.key()] = QJsonArray{it->signature, it->tag, QString::fromLatin1(it->hash)};
    }
    writeJson(workFolder(path) + QStringLiteral("/fetched.json"), json);
}

ServerSync::Known ServerSync::lookHere(const QString& path, const Known& before)
{
    const QFileInfo info(path);
    Known now;
    now.size = info.size();
    now.modified = info.lastModified().toMSecsSinceEpoch();
    now.hash = before.modified != 0 && before.modified == now.modified && before.size == now.size && !before.hash.isEmpty()
        ? before.hash : hashOf(path);
    // It may change once more without getting another time
    if (now.modified > QDateTime::currentMSecsSinceEpoch() - kJustNowMs) {
        now.modified = 0;
    }
    return now;
}

bool ServerSync::isAsKnown(const QString& path, const State& state) const
{
    const QMap<QString, QString> files = Merge::Copy::of(here(path)).files;
    return files.size() == state.files.size()
        && std::all_of(files.keyValueBegin(), files.keyValueEnd(), [&](const auto& file) {
               const auto known = state.files.constFind(file.first);
               return known != state.files.cend() && !known->hash.isEmpty()
                   && lookHere(file.second, *known).hash == known->hash;
           });
}

// ============================================================================
// All of it
// ============================================================================

bool ServerSync::prepare()
{
    if (const QString problem = WebDav::problemOf(m_options.login); !problem.isEmpty()) {
        return stop(WebDav::Error::NotWebDav, problem);
    }
    if (!QFileInfo(m_folder).isDir()) {
        return stop(WebDav::Error::Disk, tr("There is no folder %1").arg(m_folder));
    }
    QString address = m_options.login.folder.toString(QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::RemoveUserInfo
                                                      | QUrl::StripTrailingSlash | QUrl::NormalizePathSegments);
    // Another folder begins with nothing known, also if the one before is gone: what was
    // synced there says nothing about the files here
    m_store = DeviceStore::folder(QStringLiteral("sync with ") + address, m_folder, true, false);
    if (m_store.isEmpty()) {
        return stop(WebDav::Error::Disk, tr("Can't write to %1").arg(DeviceStore::root()));
    }
    m_lock = std::make_unique<QLockFile>(m_store + QStringLiteral("/lock"));
    m_lock->setStaleLockTime(0);
    if (!m_lock->tryLock(0)) {
        return stop(WebDav::Error::Disk, tr("This folder is being synced already."));
    }
    const QStringList names = QDir(m_store + QStringLiteral("/notebooks")).entryList({QStringLiteral("*.json")}, QDir::Files);
    for (const QString& name : names) {
        const QJsonObject json = readJson(m_store + QStringLiteral("/notebooks/") + name);
        const QString path = json.value(QLatin1String("path")).toString();
        // Without the main file, sending it was only begun
        if (!path.isEmpty() && json.value(QLatin1String("files")).toObject().contains(kMain)) {
            m_known.insert(path, json.value(QLatin1String("id")).toString());
        }
    }
    return true;
}

bool ServerSync::lookAround()
{
    const QStringList found = BatchOps::discoverBundles(m_folder, {true, false});
    for (const QString& path : found) {
        const QString relative = QDir(m_folder).relativeFilePath(path);
        if (isWanted(relative)) {
            m_here.append(relative);
        }
    }

    QList<WebDav::Job> jobs;
    const auto look = [&jobs](const QString& folder) {
        WebDav::Job job;
        job.path = folder;
        jobs.append(job);
    };
    look(m_options.only.isEmpty() ? QString() : folderOf(m_options.only));
    bool top = true;
    while (!jobs.isEmpty()) {
        m_dav.run(jobs);
        QList<WebDav::Job> looked;
        looked.swap(jobs);
        for (const WebDav::Job& job : std::as_const(looked)) {
            if (job.error == WebDav::Error::NotFound && top) {
                if (!m_known.isEmpty() && m_options.only.isEmpty()) {
                    return stop(job.error, tr("The folder isn't on the server any more: %1").arg(m_options.login.folder.path()));
                }
                if (m_options.dryRun) {
                    return true;
                }
                WebDav::Job make;
                make.kind = WebDav::Job::MakeFolder;
                make = m_dav.run(make);
                if (!make.ok()) {
                    return stop(make.error, make.text);
                }
                continue;
            }
            if (job.error == WebDav::Error::NotFound) {
                continue;  // it has just been deleted
            }
            if (!job.ok()) {
                return stop(job.error, job.text);
            }
            m_foldersThere.insert(job.path);
            for (const QString& name : job.refused) {
                m_notes.append(tr("Left out, as this device can't have a file with this name: %1").arg(name));
            }
            for (const WebDav::Entry& entry : job.entries) {
                if (!entry.folder) {
                    m_otherFiles.insert(entry.path, entry);
                } else if (!isWanted(entry.path + QStringLiteral("/x"))) {
                    continue;
                } else if (isNotebook(entry.path)) {
                    m_there.insert(entry.path, entry);
                } else if (m_options.only.isEmpty()) {
                    look(entry.path);
                }
            }
        }
        top = false;
    }
    return true;
}

bool ServerSync::probe()
{
    const QString file = m_store + QStringLiteral("/server.json");
    if (const QJsonObject json = readJson(file); json.contains(QLatin1String("checks"))) {
        m_checkFirst = !json.value(QLatin1String("checks")).toBool();
        return true;
    }
    if (m_options.dryRun) {
        return true;
    }
    // Whether the server only replaces a file if it is told the right version of it
    const QString text = m_store + QStringLiteral("/test");
    writeJson(text, {{QStringLiteral("test"), true}});
    WebDav::Job put;
    put.kind = WebDav::Job::Put;
    put.path = QStringLiteral(".speedynote-test-") + shortHash(DeviceStore::deviceId()).left(8);
    put.file = text;
    WebDav::Job first = put;
    first.onlyIfNew = true;
    first = m_dav.run(first);
    // If it is there, this was interrupted before
    if (!first.ok() && first.error != WebDav::Error::Changed) {
        return stop(first.error, first.error == WebDav::Error::NotFound || first.error == WebDav::Error::Forbidden
                                     ? tr("Can't write to the folder on the server: %1").arg(m_options.login.folder.path())
                                     : first.text);
    }
    const auto attempt = [&](const QString& tag, bool isNew) {
        WebDav::Job job = put;
        job.onlyIf = tag;
        job.onlyIfNew = isNew;
        return m_dav.run(job).error;
    };
    bool checks = attempt(QStringLiteral("not-this-one"), false) == WebDav::Error::Changed
        && attempt(QString(), true) == WebDav::Error::Changed;
    WebDav::Job look;
    look.kind = WebDav::Job::LookAtOne;
    look.path = put.path;
    for (int i = 0; checks && i < 3; ++i) {
        // Some don't trust the tag of a file that is only a second old
        wait(i * 3 * WebDav::s_waitMs / 2);
        const WebDav::Job seen = m_dav.run(look);
        const QString tag = seen.ok() && !seen.entries.isEmpty() ? seen.entries.first().tag : QString();
        if (!tag.isEmpty() && attempt(tag, false) == WebDav::Error::None) {
            break;
        }
        checks = !tag.isEmpty() && i < 2;
    }
    WebDav::Job remove;
    remove.kind = WebDav::Job::Delete;
    remove.path = put.path;
    remove = m_dav.run(remove);
    if (!remove.ok()) {
        return stop(remove.error, remove.text);
    }
    QFile::remove(text);
    m_checkFirst = !checks;
    if (m_checkFirst) {
        m_notes.append(tr("This server replaces files without checking whether another device has changed them. "
                          "SpeedyNote looks right before it sends one. Don't sync two devices in the same second."));
    }
    writeJson(file, {{QStringLiteral("checks"), checks}});
    return true;
}

bool ServerSync::run(const Report& report)
{
    before("start");
    if (!prepare() || !lookAround() || !probe() || !followRenamed(report)) {
        return false;
    }
    QSet<QString> all(m_here.cbegin(), m_here.cend());
    for (auto it = m_there.cbegin(); it != m_there.cend(); ++it) all.insert(it.key());
    for (auto it = m_known.cbegin(); it != m_known.cend(); ++it) all.insert(it.key());
    QStringList paths(all.cbegin(), all.cend());
    paths.sort(Qt::CaseInsensitive);
    if (!m_options.dryRun && m_options.only.isEmpty()) {
        removeOldWork(all);
    }
    for (const QString& path : std::as_const(paths)) {
        if (m_leaveOut.contains(path) || (!m_options.only.isEmpty() && path != m_options.only)) {
            continue;
        }
        SyncResult result = sync(path);
        result.path = here(path);
        if (const auto moved = m_moved.constFind(path); moved != m_moved.cend()) {
            result.movedFrom = moved->movedFrom;
            result.movedHere = moved->movedHere;
            if (result.state == SyncResult::State::Nothing) {
                result.state = SyncResult::State::Done;
            }
        }
        report(result);
        if (m_error != WebDav::Error::None) {
            return false;
        }
    }
    return syncPdfs();
}

/// What was fetched for a notebook that is gone on both sides.
void ServerSync::removeOldWork(const QSet<QString>& paths) const
{
    QSet<QString> wanted;
    for (const QString& path : paths) {
        wanted.insert(QFileInfo(workFolder(path)).fileName());
    }
    const QDir work(m_store + QStringLiteral("/work"));
    const QStringList folders = work.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& folder : folders) {
        if (!wanted.contains(folder)) {
            QDir(work.filePath(folder)).removeRecursively();
        }
    }
}

// ============================================================================
// Renamed notebooks
// ============================================================================

bool ServerSync::followRenamed(const Report& report)
{
    const QSet<QString> hereNow(m_here.cbegin(), m_here.cend());
    if (!m_options.only.isEmpty()) {
        return true;
    }
    // New names, by id. If there are several, none of them is the renamed one for sure.
    QMap<QString, QStringList> newHere;
    for (const QString& path : std::as_const(m_here)) {
        if (!m_known.contains(path) && !m_there.contains(path)) {
            newHere[NotebookFile::read(here(path)).id()].append(path);
        }
    }
    // Renamed, and another one has got the old name
    QSet<QString> replaced;
    for (auto it = m_known.cbegin(); it != m_known.cend(); ++it) {
        if (hereNow.contains(it.key()) && newHere.contains(*it) && NotebookFile::read(here(it.key())).id() != *it) {
            replaced.insert(it.key());
        }
    }
    const auto isLost = [&](const QString& path) {
        return !hereNow.contains(path) || !m_there.contains(path) || replaced.contains(path);
    };
    if (std::none_of(m_known.keyBegin(), m_known.keyEnd(), isLost)) {
        return true;
    }
    QMap<QString, QStringList> newThere;
    if (std::any_of(m_known.keyBegin(), m_known.keyEnd(), [&](const QString& path) { return !m_there.contains(path); })) {
        QList<WebDav::Job> jobs;
        for (auto it = m_there.cbegin(); it != m_there.cend(); ++it) {
            if (!m_known.contains(it.key()) && !hereNow.contains(it.key())) {
                WebDav::Job job;
                job.kind = WebDav::Job::Get;
                job.path = it.key() + QLatin1Char('/') + kMain;
                job.file = m_store + QStringLiteral("/work/ids/") + shortHash(it.key());
                jobs.append(job);
            }
        }
        m_dav.run(jobs);
        for (const WebDav::Job& job : std::as_const(jobs)) {
            if (job.ok()) {
                newThere[readJson(job.file).value(QLatin1String("id")).toString()].append(folderOf(job.path));
                QFile::remove(job.file);
            } else if (job.error != WebDav::Error::NotFound) {
                return stop(job.error, job.text);
            }
        }
    }

    const QMap<QString, QString> known = m_known;
    for (auto it = known.cbegin(); it != known.cend(); ++it) {
        const QString path = it.key();
        const auto nowAt = [&](bool stillThere, const QMap<QString, QStringList>& others) {
            const QStringList names = it->isEmpty() ? QStringList() : others.value(*it);
            return stillThere ? path : names.size() == 1 ? names.first() : QString();
        };
        const QString mine = nowAt(hereNow.contains(path) && !replaced.contains(path), newHere);
        const QString theirs = nowAt(m_there.contains(path), newThere);
        if (mine.isEmpty() || theirs.isEmpty() || mine == theirs) {
            if (!mine.isEmpty() && mine == theirs && mine != path) {
                forgetState(path);  // both have moved it to the same place
            }
            continue;
        }
        SyncResult result;
        result.state = SyncResult::State::Done;
        State state = readState(path);
        if (theirs == path) {
            // Renamed here
            result.path = here(mine);
            result.movedFrom = here(path);
            if (!m_options.dryRun) {
                WebDav::Job move;
                move.kind = WebDav::Job::Move;
                move.path = path;
                move.to = mine;
                Next next = makeFolders({folderOf(mine)}, result);
                if (next == Next::GoOn) {
                    move = m_dav.run(move);
                    next = move.ok() ? Next::GoOn : failed(move, result);
                }
                if (next != Next::GoOn) {
                    result.state = SyncResult::State::Failed;
                    m_leaveOut << path << mine;
                    report(result);
                    if (next == Next::Stop) {
                        return false;
                    }
                    continue;
                }
            }
            WebDav::Entry entry = m_there.take(path);
            entry.path = mine;
            entry.tag.clear();
            m_there.insert(mine, entry);
        } else {
            // Renamed there. If both have, that name counts: other devices may have it already.
            result.path = here(theirs);
            result.movedFrom = here(mine);
            result.movedHere = true;
            const NotebookLock::Held lock = NotebookLock::take(here(mine));
            const NotebookLock::Held newLock = NotebookLock::take(here(theirs));
            if (!lock || !newLock) {
                result.state = SyncResult::State::InUse;
                result.message = tr("The notebook is open.");
            } else if (!m_options.dryRun
                       && (!QDir().mkpath(QFileInfo(here(theirs)).path()) || !BundleSave::moveFolder(here(mine), here(theirs)))) {
                result.state = SyncResult::State::Failed;
                result.message = tr("Can't rename it to %1").arg(theirs);
            }
            if (result.state != SyncResult::State::Done) {
                m_leaveOut << path << mine << theirs;
                report(result);
                continue;
            }
            if (!m_options.dryRun) {
                DeviceStore::moved(state.id, here(mine), here(theirs));
            }
            m_here.removeOne(mine);
            m_here.append(theirs);
        }
        if (m_options.dryRun) {
            report(result);
            m_leaveOut << path << mine << theirs;
            continue;
        }
        m_moved.insert(theirs == path ? mine : theirs, result);
        forgetState(path);
        state.path = theirs == path ? mine : theirs;
        state.folderTag.clear();
        writeState(state);
    }
    return true;
}

// ============================================================================
// One notebook
// ============================================================================

SyncResult ServerSync::sync(const QString& path)
{
    SyncResult result;
    const bool isHere = m_here.contains(path);
    const bool isThere = m_there.contains(path);
    const bool wasBoth = m_known.contains(path);
    if (!isHere && !isThere) {
        forgetState(path);
        return result;
    }
    if (wasBoth && isHere != isThere) {
        if (!m_options.bringBack) {
            result.state = isThere ? SyncResult::State::DeletedHere : SyncResult::State::DeletedThere;
            return result;
        }
        forgetState(path);
    }
    m_refused.clear();
    m_changedHere = false;
    Next next = Next::Again;
    for (int i = 0; next == Next::Again; ++i) {
        if (i == kTries) {
            result.state = SyncResult::State::Failed;
            result.message = tr("Other devices keep changing it. Next time.");
            break;
        }
        if (i > 0) {
            wait(3 * WebDav::s_waitMs / 2);
        }
        const SyncResult before = std::exchange(result, SyncResult());
        next = QFileInfo::exists(here(path)) ? attempt(path, result, i == 0) : arrive(path, result);
        // What was done before another device was faster
        result.add(before);
    }
    if (next == Next::GoOn) {
        result.message.clear();
        const bool did = result.fetched > 0 || result.sent > 0 || result.deletedThere > 0 || result.conflictFiles > 0
            || result.fromHistory > 0 || m_changedHere;
        result.state = did ? SyncResult::State::Done : SyncResult::State::Nothing;
        if (!m_options.dryRun) {
            QDir(workFolder(path)).removeRecursively();
        }
    }
    return result;
}

ServerSync::Next ServerSync::lookInto(const QString& path, const QString& id, SyncResult& result)
{
    m_files.clear();
    m_isBeingSent = false;
    // The main file is in the first folder, so what it lists is there when the others are looked at
    QStringList folders{path};
    while (!folders.isEmpty()) {
        QList<WebDav::Job> jobs;
        for (const QString& folder : std::as_const(folders)) {
            WebDav::Job job;
            job.path = folder;
            jobs.append(job);
        }
        folders.clear();
        m_dav.run(jobs);
        for (const WebDav::Job& job : std::as_const(jobs)) {
            if (!job.ok()) {
                return failed(job, result);
            }
            m_foldersThere.insert(job.path);
            for (const WebDav::Entry& entry : job.entries) {
                const QString file = entry.path.mid(path.size() + 1);
                if (file == QLatin1String(kSending)) {
                    m_isBeingSent = true;
                } else if (entry.folder && !file.startsWith(QLatin1Char('.'))) {
                    folders.append(entry.path);
                } else if (!entry.folder && !ConflictFiles::isLeftover(file) && ConflictFiles::originalOf(file).isEmpty()) {
                    m_files.insert(file, entry);
                }
            }
        }
    }
    if (m_files.contains(kMain)) {
        return Next::GoOn;
    }
    result.state = SyncResult::State::Skipped;
    if (m_files.contains(QLatin1String(NotebookFile::kOldName))) {
        result.message = tr("On the server, it is from SpeedyNote 1.x.");
        return Next::Done;
    }
    if (m_isBeingSent) {
        WebDav::Job job;
        job.kind = WebDav::Job::Get;
        job.path = path + QLatin1Char('/') + QLatin1String(kSending);
        job.file = workFolder(path) + QStringLiteral("/sending");
        job = m_dav.run(job);
        if (!job.ok()) {
            return failed(job, result);
        }
        if (!id.isEmpty() && readJson(job.file).value(QLatin1String("id")).toString() == id) {
            return Next::GoOn;  // by this device before it was interrupted, or by one that has it too
        }
        result.message = id.isEmpty() ? tr("Another device is still sending it.")
                                      : tr("Another device is sending a different notebook with the same name.");
        return Next::Done;
    }
    if (m_files.isEmpty() && !id.isEmpty()) {
        return Next::GoOn;
    }
    result.message = tr("On the server, there is a folder with this name that isn't a notebook.");
    return Next::Done;
}

ServerSync::Next ServerSync::fetch(const QString& path, QStringList files, SyncResult& result)
{
    // The main file first: what it lists is there by then, and is at least as new
    if (files.removeOne(kMain)) {
        if (const Next next = fetchSome(path, {kMain}, result); next != Next::GoOn) {
            return next;
        }
    }
    return fetchSome(path, files, result);
}

ServerSync::Next ServerSync::fetchSome(const QString& path, const QStringList& files, SyncResult& result)
{
    QList<WebDav::Job> jobs;
    for (const QString& file : files) {
        const auto before = m_fetched.constFind(file);
        const WebDav::Entry entry = m_files.value(file);
        if (before != m_fetched.cend() && !entry.signature().isEmpty() && before->signature == entry.signature()) {
            continue;  // last time, before it was interrupted
        }
        m_fetched.remove(file);
        WebDav::Job job;
        job.kind = WebDav::Job::Get;
        job.path = entry.path;
        job.file = workFolder(path) + QStringLiteral("/files/") + file;
        jobs.append(job);
    }
    if (jobs.isEmpty()) {
        return Next::GoOn;
    }
    QElapsedTimer noted;
    noted.start();
    QStringList unsure;
    m_dav.run(jobs, [&](WebDav::Job& job) {
        if (!job.ok()) {
            return false;
        }
        const QString file = job.path.mid(path.size() + 1);
        const WebDav::Entry entry = m_files.value(file);
        const bool sameSize = entry.size < 0 || entry.size == job.size;
        const bool sameTag = job.tag.isEmpty() || job.tag == entry.tag;
        m_fetched.insert(file, {entry.signature(), entry.tag, hashOf(job.file)});
        if (!sameSize || !sameTag) {
            unsure.append(file);
        }
        ++result.fetched;
        if (noted.elapsed() > 2000) {
            writeFetched(path);
            noted.restart();
        }
        return true;
    });
    // Another one than was seen: a newer version, or the server gives it two different tags
    if (!unsure.isEmpty()) {
        const Next next = checkFirst(path, unsure, result);
        for (const QString& file : std::as_const(unsure)) {
            const bool cut = m_files.value(file).size >= 0
                && QFileInfo(workFolder(path) + QStringLiteral("/files/") + file).size() != m_files.value(file).size;
            if (next != Next::GoOn || cut) {
                m_fetched.remove(file);
                result.message = tr("It has changed on the server: %1").arg(file);
            }
        }
        writeFetched(path);
        if (next != Next::GoOn) {
            return next;
        }
        if (std::any_of(unsure.cbegin(), unsure.cend(), [this](const QString& file) { return !m_fetched.contains(file); })) {
            return Next::Again;
        }
    }
    writeFetched(path);
    for (const WebDav::Job& job : std::as_const(jobs)) {
        if (!job.ok() && job.error != WebDav::Error::Cancelled) {
            return failed(job, result);
        }
    }
    const auto cancelled = std::find_if(jobs.cbegin(), jobs.cend(), [](const WebDav::Job& job) { return !job.ok(); });
    return cancelled == jobs.cend() ? Next::GoOn : failed(*cancelled, result);
}

ServerSync::Next ServerSync::checkFirst(const QString& path, const QStringList& files, SyncResult& result)
{
    QList<WebDav::Job> jobs;
    for (const QString& file : files) {
        WebDav::Job job;
        job.kind = WebDav::Job::LookAtOne;
        job.path = path + QLatin1Char('/') + file;
        jobs.append(job);
    }
    m_dav.run(jobs);
    for (qsizetype i = 0; i < jobs.size(); ++i) {
        const auto entry = m_files.constFind(files[i]);
        if (jobs[i].error == WebDav::Error::NotFound && entry == m_files.cend()) {
            continue;
        }
        if (!jobs[i].ok()) {
            return failed(jobs[i], result);
        }
        if (entry == m_files.cend() || jobs[i].entries.first().signature() != entry->signature()) {
            result.message = tr("It has changed on the server: %1").arg(files[i]);
            return Next::Again;
        }
    }
    return Next::GoOn;
}

ServerSync::Next ServerSync::arrive(const QString& path, SyncResult& result)
{
    if (const Next next = lookInto(path, QString(), result); next != Next::GoOn) {
        return next;
    }
    readFetched(path);
    if (const Next next = fetch(path, m_files.keys(), result); next != Next::GoOn) {
        return next;
    }
    const QString work = workFolder(path) + QStringLiteral("/files");
    // Not what was fetched before it was deleted there
    const QStringList fetched = m_fetched.keys();
    for (const QString& file : fetched) {
        if (!m_files.contains(file)) {
            QFile::remove(work + QLatin1Char('/') + file);
            m_fetched.remove(file);
        }
    }
    const NotebookFile::Contents contents = NotebookFile::read(work);
    if (!contents.ok()) {
        result.state = contents.status == NotebookFile::Contents::Status::TooNew ? SyncResult::State::Skipped : SyncResult::State::Failed;
        result.message = contents.error.isEmpty() ? LocalMerge::text(Merge::Result::Error::NotANotebook) : contents.error;
        return Next::Done;
    }
    if (m_options.dryRun) {
        return Next::GoOn;
    }
    before("move in");
    const NotebookLock::Held lock = NotebookLock::take(here(path));
    if (!lock || QFileInfo::exists(here(path))) {
        return Next::Again;
    }
    if (!QDir().mkpath(QFileInfo(here(path)).path()) || !BundleSave::moveFolder(work, here(path))) {
        result.state = SyncResult::State::Failed;
        result.message = tr("Can't write to %1").arg(here(path));
        return Next::Done;
    }
    State state;
    state.path = path;
    state.id = contents.id();
    for (auto it = m_fetched.cbegin(); it != m_fetched.cend(); ++it) {
        Known known = lookHere(here(path) + QLatin1Char('/') + it.key(), {});
        known.signature = it->signature;
        if (known.hash == it->hash) {
            state.files.insert(it.key(), known);
        }
    }
    writeState(state);
    result.isNew = true;
    m_changedHere = true;
    return Next::GoOn;
}

ServerSync::Next ServerSync::attempt(const QString& path, SyncResult& result, bool first)
{
    State state = readState(path);
    const WebDav::Entry folder = m_there.value(path);
    if (first && folder.deepTag && !folder.tag.isEmpty() && folder.tag == state.folderTag && isAsKnown(path, state)
        && !LocalMerge::isNeeded(here(path))) {
        return Next::GoOn;
    }
    const NotebookFile::Contents contents = NotebookFile::read(here(path));
    if (!contents.ok() || contents.old || !contents.mayEdit) {
        result.state = contents.ok() || contents.status == NotebookFile::Contents::Status::TooNew
            ? SyncResult::State::Skipped : SyncResult::State::Failed;
        result.message = !contents.ok() ? contents.error
            : LocalMerge::text(contents.old ? Merge::Result::Error::OldFormat : Merge::Result::Error::TooNew);
        return Next::Done;
    }
    if (!state.id.isEmpty() && state.id != contents.id()) {
        // Another notebook with the name of one that is gone: nothing is known about it, so
        // it can't take the place of that one on the server
        state = State();
        state.path = path;
    }

    // ----- What is on this device -----

    // First, and saved by itself. The rest compares single files with those on the server.
    if (!m_options.dryRun && LocalMerge::isNeeded(here(path))) {
        const SyncResult local = LocalMerge::run(here(path), false);
        result.add(local);
        if (local.state != SyncResult::State::Done) {
            result.state = local.state;
            result.message = local.message;
            return Next::Done;
        }
    }

    // ----- Look -----

    before("look");
    m_files.clear();
    m_isBeingSent = false;
    if (m_there.contains(path) || !first) {
        const Next next = lookInto(path, contents.id(), result);
        if (next == Next::Again && state.files.isEmpty()) {
            m_there.remove(path);  // not there yet
            m_files.clear();
        } else if (next != Next::GoOn) {
            return next;
        }
        result.message.clear();
        result.state = SyncResult::State::Nothing;
    }
    const auto isChanged = [&](const QString& file) {
        const QString signature = m_files.value(file).signature();
        return signature.isEmpty() || signature != state.files.value(file).signature;
    };
    const bool mainIsThere = m_files.contains(kMain);
    const bool mainChanged = mainIsThere && isChanged(kMain);
    const auto isPicture = [](const QString& file) { return file.startsWith(QLatin1String("assets/images/")); };

    // ----- Fetch -----

    const QMap<QString, QString> filesNow = Merge::Copy::of(here(path)).files;
    const Listed listed(contents.json);
    QStringList wanted;
    QStringList missing;  // here, though it was here once
    for (auto it = m_files.cbegin(); it != m_files.cend(); ++it) {
        const QString& file = it.key();
        const QString mine = filesNow.value(file);
        if (isPicture(file) && !mine.isEmpty() && it->size >= 0 && QFileInfo(mine).size() == it->size) {
            continue;  // its name says what is in it
        }
        const Known sent = state.files.value(file);
        if (!isText(file) && !mine.isEmpty() && !sent.hash.isEmpty() && sent.signature.isEmpty() && sent.size == it->size
            && lookHere(mine, sent).hash == sent.hash) {
            continue;  // sent from here, but the server didn't say its tag. These may be large.
        }
        if (isChanged(file)) {
            wanted.append(file);
        } else if (mainChanged && isContainer(file) && lookHere(mine, sent).hash != sent.hash) {
            // Only changed here. But if the other one has deleted its page or layer, the
            // merge has to see that this is new.
            wanted.append(file);
        } else if (mine.isEmpty() && isContainer(file)) {
            if (listed.withFile.contains(idOf(file))) {
                wanted.append(file);
            }
        } else if (mine.isEmpty()) {
            missing.append(file);
        }
    }
    readFetched(path);
    if (const Next next = fetch(path, wanted, result); next != Next::GoOn) {
        return next;
    }
    const QString work = workFolder(path) + QStringLiteral("/files/");
    if (!missing.isEmpty()) {
        QStringList texts = textsOf(filesNow);
        for (const QString& file : std::as_const(wanted)) {
            if (file.endsWith(QLatin1String(".json"))) {
                texts.append(work + file);
            }
        }
        const QSet<QString> needed = mentioned(missing, texts);
        const QStringList more(needed.cbegin(), needed.cend());
        if (const Next next = fetch(path, more, result); next != Next::GoOn) {
            return next;
        }
        wanted += more;
    }

    // ----- Merge -----

    before("merge");
    QMap<QString, Known> local;
    QStringList toSend;
    QStringList toDelete;
    {
        LocalMerge merge(here(path), m_options.dryRun);
        const auto tell = [&] {
            SyncResult now;
            merge.tell(now);
            result.add(now);
            result.state = now.state;
            result.message = now.message;
        };
        if (!merge.open() || !merge.addConflicts()) {
            tell();
            return Next::Done;
        }
        if (mainIsThere || !wanted.isEmpty()) {
            const QMap<QString, QString> mine = merge.chain().now().files;
            Merge::Copy theirs;
            bool differs = false;
            for (auto it = m_files.cbegin(); it != m_files.cend(); ++it) {
                const QString& file = it.key();
                if (wanted.contains(file)) {
                    theirs.files.insert(file, work + file);
                    differs = differs || !mine.contains(file) || hashOf(mine.value(file)) != m_fetched.value(file).hash;
                } else if (mine.contains(file)) {
                    if (mainChanged && isContainer(file) && !m_options.dryRun
                        && lookHere(mine.value(file), state.files.value(file)).hash != state.files.value(file).hash) {
                        return Next::Again;  // written on just now, so theirs is needed as well
                    }
                    theirs.files.insert(file, mine.value(file));
                } else if (mainChanged && isContainer(file)) {
                    return Next::Again;  // it was here a moment ago
                }
            }
            if (!mainIsThere) {
                theirs.files.insert(kMain, mine.value(kMain));  // somebody is still sending this notebook
            }
            if (differs && !merge.add(theirs)) {
                tell();
                return Next::Done;
            }
        }
        const bool saved = merge.save();
        m_changedHere = m_changedHere || merge.changedAnything();
        tell();
        if (!saved) {
            return Next::Done;
        }

        // ----- What is different now -----

        const QMap<QString, QString> files = m_options.dryRun ? merge.chain().now().files : Merge::Copy::of(here(path)).files;
        const Listed after(readJson(files.value(kMain)));
        QStringList cleanedUp;
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            const QString& file = it.key();
            if (!m_files.contains(file) && state.files.contains(file) && file.startsWith(QLatin1String("assets/"))) {
                cleanedUp.append(file);
            }
        }
        const QSet<QString> needed = cleanedUp.isEmpty() ? QSet<QString>() : mentioned(cleanedUp, textsOf(files));
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            const QString& file = it.key();
            if (!WebDav::isSafeName(file.section(QLatin1Char('/'), -1))) {
                continue;
            }
            const Known known = state.files.value(file);
            Known now = lookHere(it.value(), known);
            if (now.hash.isEmpty()) {
                result.state = SyncResult::State::Failed;
                result.message = tr("Can't read %1").arg(it.value());
                return Next::Done;
            }
            if (m_files.contains(file)) {
                const QString signature = m_files.value(file).signature();
                const QByteArray there = m_fetched.contains(file) && wanted.contains(file) ? m_fetched.value(file).hash
                    : signature == known.signature && !signature.isEmpty() ? known.hash : now.hash;
                if (there == now.hash) {
                    now.signature = signature;
                    state.files.insert(file, now);
                    continue;
                }
            } else if (cleanedUp.contains(file) && !needed.contains(file)) {
                continue;  // on another device. Here as well, sooner or later.
            }
            local.insert(file, now);
            toSend.append(file);
        }
        for (auto it = m_files.cbegin(); it != m_files.cend(); ++it) {
            const QString& file = it.key();
            const bool isKnown = state.files.contains(file) && !isChanged(file);
            if (!files.contains(file) && mainIsThere
                && (isContainer(file) ? !after.withFile.contains(idOf(file)) && (isKnown || after.deleted.contains(idOf(file)))
                                      : isKnown)) {
                toDelete.append(file);
            }
        }
        const QStringList knownFiles = state.files.keys();
        for (const QString& file : knownFiles) {
            if (!files.contains(file) && !m_files.contains(file)) {
                state.files.remove(file);
            }
        }
        if (m_options.dryRun) {
            result.sent += int(toSend.size());
            result.deletedThere += int(toDelete.size());
            return Next::GoOn;
        }
        // The app may go on writing to them while they are sent
        const QString out = workFolder(path) + QStringLiteral("/out/");
        QDir(out).removeRecursively();
        for (const QString& file : std::as_const(toSend)) {
            if (isText(file)
                && (!QDir().mkpath(QFileInfo(out + file).path()) || !QFile::copy(files.value(file), out + file))) {
                result.state = SyncResult::State::Failed;
                result.message = tr("Can't write to %1").arg(out);
                return Next::Done;
            }
        }
    }

    // ----- Send -----

    state.path = path;
    state.id = contents.id();
    state.folderTag.clear();
    if (toSend.isEmpty() && toDelete.isEmpty() && !m_isBeingSent) {
        // What the folder's tag was before it was looked into
        if (first && folder.deepTag) {
            state.folderTag = folder.tag;
        }
        writeState(state);
        return Next::GoOn;
    }
    writeState(state);
    before("send");
    return send(path, state, toSend, toDelete, local, result);
}

// ============================================================================
// Sending
// ============================================================================

ServerSync::Next ServerSync::makeFolders(const QStringList& folders, SyncResult& result)
{
    QStringList all;
    for (QString folder : folders) {
        for (; !folder.isEmpty() && !m_foldersThere.contains(folder); folder = folderOf(folder)) {
            if (!all.contains(folder)) {
                all.append(folder);
            }
        }
    }
    std::sort(all.begin(), all.end(), [](const QString& a, const QString& b) { return a.size() < b.size(); });
    for (const QString& folder : std::as_const(all)) {
        WebDav::Job job;
        job.kind = WebDav::Job::MakeFolder;
        job.path = folder;
        job = m_dav.run(job);
        if (!job.ok()) {
            return failed(job, result);
        }
        m_foldersThere.insert(folder);
    }
    return Next::GoOn;
}

ServerSync::Next ServerSync::putAll(const QString& path, State& state, const QStringList& files,
                                    const QMap<QString, Known>& local, SyncResult& result)
{
    const QString out = workFolder(path) + QStringLiteral("/out/");
    m_checkFirst = m_checkFirst || std::any_of(files.cbegin(), files.cend(), [this](const QString& file) {
        return m_files.contains(file) && m_files.value(file).tag.isEmpty();
    });
    const qsizetype most = m_checkFirst ? WebDav::kAtOnce : std::max<qsizetype>(files.size(), 1);
    for (qsizetype from = 0; from < files.size(); from += most) {
        const QStringList some = files.mid(from, most);
        if (m_checkFirst) {
            if (const Next next = checkFirst(path, some, result); next != Next::GoOn) {
                return next;
            }
        }
        QList<WebDav::Job> jobs;
        for (const QString& file : some) {
            WebDav::Job job;
            job.kind = WebDav::Job::Put;
            job.path = path + QLatin1Char('/') + file;
            job.file = isText(file) ? out + file : here(path) + QLatin1Char('/') + file;
            if (!m_checkFirst) {
                job.onlyIf = m_files.value(file).tag;
                job.onlyIfNew = !m_files.contains(file);
            }
            jobs.append(job);
        }
        QElapsedTimer noted;
        noted.start();
        m_dav.run(jobs, [&](WebDav::Job& job) {
            const QString file = job.path.mid(path.size() + 1);
            if (!job.ok()) {
                return false;
            }
            Known known = local.value(file);
            // Without a tag, nobody knows whether it is still this one: pages are fetched the next time
            known.signature = job.tag.isEmpty() ? QString() : WebDav::Entry::signature(job.tag, job.size, QString());
            job.size != known.size || (known.signature.isEmpty() && isText(file)) ? void(state.files.remove(file))
                                                                                  : void(state.files.insert(file, known));
            ++result.sent;
            if (noted.elapsed() > 2000) {
                writeState(state);
                noted.restart();
            }
            return true;
        });
        writeState(state);
        const WebDav::Job* bad = nullptr;
        for (const WebDav::Job& job : std::as_const(jobs)) {
            if (job.ok()) {
                continue;
            }
            if (!bad || bad->error == WebDav::Error::Cancelled) {
                bad = &job;
            }
            if (job.error == WebDav::Error::Changed) {
                const QString file = job.path.mid(path.size() + 1);
                const QString signature = m_files.value(file).signature();
                if (m_files.contains(file) && m_refused.value(file) == signature) {
                    // It hasn't changed, and is refused again
                    m_checkFirst = true;
                }
                m_refused.insert(file, signature);
            }
        }
        if (bad) {
            return failed(*bad, result);
        }
    }
    return Next::GoOn;
}

ServerSync::Next ServerSync::send(const QString& path, State& state, const QStringList& files, const QStringList& gone,
                                  const QMap<QString, Known>& local, SyncResult& result)
{
    QStringList folders{path};
    for (const QString& file : files) {
        const QString folder = folderOf(path + QLatin1Char('/') + file);
        if (!folders.contains(folder)) {
            folders.append(folder);
        }
    }
    if (const Next next = makeFolders({path}, result); next != Next::GoOn) {
        return next;
    }
    const QString sending = path + QLatin1Char('/') + QLatin1String(kSending);
    if (!m_files.contains(kMain) && !m_isBeingSent) {
        WebDav::Job claim;
        claim.kind = WebDav::Job::Put;
        claim.path = sending;
        claim.file = workFolder(path) + QStringLiteral("/claim");
        claim.onlyIfNew = !m_checkFirst;
        writeJson(claim.file, {{QStringLiteral("id"), state.id}});
        claim = m_dav.run(claim);
        if (!claim.ok()) {
            return failed(claim, result);
        }
        m_isBeingSent = true;
    }
    if (const Next next = makeFolders(folders, result); next != Next::GoOn) {
        return next;
    }

    // As in a save: what is listed, before the list
    QStringList order[3];
    for (const QString& file : files) {
        order[file == kMain ? 2 : isContainer(file) ? 1 : 0].append(file);
    }
    static constexpr const char* kSteps[] = {"send assets", "send pages", "send main"};
    for (int i = 0; i < 3; ++i) {
        before(kSteps[i]);
        if (const Next next = putAll(path, state, order[i], local, result); next != Next::GoOn) {
            return next;
        }
    }

    before("delete");
    if (m_checkFirst && !gone.isEmpty()) {
        if (const Next next = checkFirst(path, gone, result); next != Next::GoOn) {
            return next;
        }
    }
    QList<WebDav::Job> jobs;
    for (const QString& file : gone) {
        WebDav::Job job;
        job.kind = WebDav::Job::Delete;
        job.path = path + QLatin1Char('/') + file;
        if (!m_checkFirst) {
            job.onlyIf = m_files.value(file).tag;
        }
        jobs.append(job);
    }
    if (m_isBeingSent) {
        WebDav::Job job;
        job.kind = WebDav::Job::Delete;
        job.path = sending;
        jobs.append(job);
    }
    m_dav.run(jobs, [&](WebDav::Job& job) {
        if (job.ok() && job.path != sending) {
            state.files.remove(job.path.mid(path.size() + 1));
            ++result.deletedThere;
        }
        return true;
    });
    writeState(state);
    for (const WebDav::Job& job : std::as_const(jobs)) {
        if (!job.ok()) {
            return failed(job, result);
        }
    }
    return Next::GoOn;
}

// ============================================================================
// PDFs next to notebooks
// ============================================================================

bool ServerSync::syncPdfs()
{
    // A notebook made for a PDF only says where that is, as seen from the notebook
    QSet<QString> pdfs;
    const QStringList notebooks = m_known.keys();
    for (const QString& path : notebooks) {
        if (!m_options.only.isEmpty() && path != m_options.only) {
            continue;
        }
        const QStringList paths = NotebookFile::pdfPaths(here(path), NotebookFile::read(here(path)));
        for (const QString& pdf : paths) {
            const QString relative = QDir(m_folder).relativeFilePath(pdf);
            const bool inNotebook = relative.contains(QLatin1String(".snb/"), Qt::CaseInsensitive);
            if (QDir::isRelativePath(relative) && !relative.startsWith(QLatin1String("..")) && !inNotebook && isWanted(relative)) {
                pdfs.insert(relative);
            }
        }
    }
    QStringList order(pdfs.cbegin(), pdfs.cend());
    order.sort();
    if (!m_options.only.isEmpty()) {
        // Only the folder of the notebook was looked into
        QList<WebDav::Job> jobs;
        for (const QString& pdf : std::as_const(order)) {
            if (!m_otherFiles.contains(pdf) && folderOf(pdf) != folderOf(m_options.only)) {
                WebDav::Job job;
                job.kind = WebDav::Job::LookAtOne;
                job.path = pdf;
                jobs.append(job);
            }
        }
        m_dav.run(jobs);
        for (const WebDav::Job& job : std::as_const(jobs)) {
            if (job.ok() && !job.entries.isEmpty()) {
                m_otherFiles.insert(job.path, job.entries.first());
            } else if (!job.ok() && job.error != WebDav::Error::NotFound) {
                m_notes.append(job.text);
                order.removeAll(job.path);
            }
        }
    }
    for (const QString& pdf : std::as_const(order)) {
        const bool isHere = QFileInfo::exists(here(pdf));
        const auto there = m_otherFiles.constFind(pdf);
        if (isHere == (there != m_otherFiles.cend())) {
            if (isHere && there->size >= 0 && there->size != QFileInfo(here(pdf)).size()) {
                m_notes.append(tr("This PDF isn't the same here and on the server, and stays as it is: %1").arg(pdf));
            }
            continue;
        }
        if (m_options.dryRun) {
            m_notes.append((isHere ? tr("PDF to send: %1") : tr("PDF to fetch: %1")).arg(pdf));
            continue;
        }
        SyncResult result;
        WebDav::Job job;
        job.path = pdf;
        if (isHere) {
            if (makeFolders({folderOf(pdf)}, result) != Next::GoOn) {
                m_notes.append(result.message);
                continue;
            }
            job.kind = WebDav::Job::Put;
            job.file = here(pdf);
            job.onlyIfNew = !m_checkFirst;
        } else {
            job.kind = WebDav::Job::Get;
            job.file = m_store + QStringLiteral("/work/pdf");
        }
        job = m_dav.run(job);
        if (job.ok() && !isHere) {
            if ((there->size >= 0 && job.size != there->size) || !QDir().mkpath(QFileInfo(here(pdf)).path())
                || (!QFile::rename(job.file, here(pdf)) && !BundleSave::copyFile(job.file, here(pdf)))) {
                job.error = WebDav::Error::Server;
                job.text = tr("Can't fetch %1").arg(pdf);
            }
        }
        if (job.ok()) {
            m_notes.append((isHere ? tr("Sent the PDF %1") : tr("Fetched the PDF %1")).arg(pdf));
        } else if (job.error != WebDav::Error::Changed) {
            m_notes.append(job.text);
            if (failed(job, result) == Next::Stop) {
                return false;
            }
        }
    }
    return true;
}
