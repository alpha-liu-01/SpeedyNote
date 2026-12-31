// ============================================================================
// NotesFolders - Implementation
// ============================================================================

#include "NotesFolders.h"

#include "PlaceNames.h"
#include "../app/Settings.h"
#include "../core/DeviceStore.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookUpgrade.h"
#include "../platform/DocumentsDirectory.h"

#include <QCollator>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QStandardPaths>
#include <QtConcurrent>

#include <algorithm>
#include <vector>

namespace {

/// The home folder, added by mistake, has more than anybody wants to wait for.
constexpr int kMostFolders = 5000;

/// One folder on the disk
struct Walked {
    NotesFolders::Folder folder;
    std::vector<Walked> inside;
    bool hasBooks = false;    ///< Also further down
    bool hasOthers = false;   ///< Files that aren't ours

    /// Folders with only other files aren't for notebooks. New ones are empty.
    bool isShown() const
    {
        return hasBooks || (!hasOthers && inside.empty())
            || std::any_of(inside.cbegin(), inside.cend(), [](const Walked& w) { return w.isShown(); });
    }
};

bool endsWithSnb(const QString& name) { return name.endsWith(QLatin1String(".snb"), Qt::CaseInsensitive); }

/// The path of what isn't a folder but a notebook without ".snb" goes to @p books as well.
bool list(Walked& into, QStringList& books)
{
    const QString path = into.folder.path;
    QStringList found;
    QDirIterator it(path, QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot);
    while (it.hasNext()) {
        it.next();
        const QString name = it.fileName();
        const QFileInfo info = it.fileInfo();
        if (info.isSymLink() || info.isJunction() || PlaceNames::isHidden(name)) {
            continue;
        }
        if (!info.isDir()) {
            if (name == QLatin1String(NotebookFile::kName) || name == QLatin1String(NotebookFile::kOldName)) {
                books.append(path);
                return false;
            }
            into.hasOthers = true;
        } else if (endsWithSnb(name)) {
            found.append(path + QLatin1Char('/') + name);
        } else if (name != QLatin1String(NotebookUpgrade::kFolder)) {
            Walked folder;
            folder.folder = {path + QLatin1Char('/') + name, name, into.folder.depth + 1, true};
            into.inside.push_back(std::move(folder));
        }
    }
    books += found;
    into.hasBooks = !found.isEmpty();
    return true;
}

void flatten(const Walked& walked, const QCollator& byName, QList<NotesFolders::Folder>& out)
{
    out.append(walked.folder);
    std::vector<const Walked*> inside;
    for (const Walked& folder : walked.inside) {
        if (folder.isShown()) {
            inside.push_back(&folder);
        }
    }
    std::sort(inside.begin(), inside.end(), [&](const Walked* a, const Walked* b) {
        return byName.compare(PlaceNames::sortable(a->folder.name), PlaceNames::sortable(b->folder.name)) < 0;
    });
    for (const Walked* folder : inside) {
        flatten(*folder, byName, out);
    }
}

bool settle(Walked& walked)
{
    for (Walked& folder : walked.inside) {
        walked.hasBooks = settle(folder) || walked.hasBooks;
    }
    return walked.hasBooks;
}

} // namespace

// ============================================================================
// Which
// ============================================================================

NotesFolders& NotesFolders::instance()
{
    static auto* const folders = new NotesFolders;  // threads end with the app
    return *folders;
}

NotesFolders::NotesFolders()
{
    m_pool.setMaxThreadCount(1);
    m_pool.setThreadPriority(QThread::LowPriority);
    m_again.setSingleShot(true);
    connect(&m_again, &QTimer::timeout, this, [this] { look(true); });
    connect(qApp, &QCoreApplication::aboutToQuit, this, &NotesFolders::finish);
}

NotesFolders::~NotesFolders() = default;

QString NotesFolders::usual()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/notebooks"));
#else
    // Test runs stay away from the user's own
    if (QStandardPaths::isTestModeEnabled() || qEnvironmentVariableIsSet("SPEEDYNOTE_ISOLATED")) {
        return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/notes"));
    }
    return QDir::cleanPath(PlatformPaths::notebooksDirectory());
#endif
}

QString NotesFolders::main() { return roots().first(); }

QStringList NotesFolders::roots()
{
    QStringList folders = Settings::get(Option::notesFolders);
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    folders.clear();  // with an update, iOS gives the app a new folder
#endif
    if (folders.isEmpty()) {
        folders.append(usual());
    }
    return folders;
}

void NotesFolders::setRoots(const QStringList& given)
{
    QStringList folders;
    for (const QString& folder : given) {
        const QString path = QDir::cleanPath(folder);
        // One inside another would show its notebooks twice
        const bool covered = std::any_of(folders.cbegin(), folders.cend(), [&](const QString& other) { return isInside(path, other); });
        if (!folder.isEmpty() && !covered) {
            folders.removeIf([&](const QString& other) { return isInside(other, path); });
            folders.append(path);
        }
    }
    if (folders.size() == 1 && folders.first() == usual()) {
        folders.clear();
    }
    Settings::set(Option::notesFolders, folders);
    instance().look();
}

QString NotesFolders::key(const QString& path)
{
    const QString clean = QDir::cleanPath(path);
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS) || defined(Q_OS_IOS)
    return clean.toLower();
#else
    return clean;
#endif
}

bool NotesFolders::isInside(const QString& path, const QString& folder)
{
    const QString inner = key(path);
    const QString outer = key(folder);
    return inner == outer || inner.startsWith(outer.endsWith(QLatin1Char('/')) ? outer : outer + QLatin1Char('/'));
}

QString NotesFolders::rootOf(const QString& path)
{
    const QStringList all = roots();
    const auto found = std::find_if(all.cbegin(), all.cend(), [&](const QString& root) { return isInside(path, root); });
    return found == all.cend() ? QString() : *found;
}

// ============================================================================
// Looking
// ============================================================================

NotesFolders::Found NotesFolders::find(const QStringList& roots, const QList<NotebookInfo>& known, bool namesOnly,
                                       const std::atomic_bool& stop)
{
    Found found;
    QHash<QString, const NotebookInfo*> knownAt;
    knownAt.reserve(known.size());
    for (const NotebookInfo& book : known) {
        knownAt.insert(key(book.bundlePath), &book);
    }
    QSet<QString> seen;
    QCollator byName;

    for (const QString& root : roots) {
        Walked top;
        top.folder = {QDir::cleanPath(root), QFileInfo(root).fileName(), 0, QFileInfo(root).isDir()};
        // One level after the other, so that a limit leaves out what is far down
        std::vector<Walked*> level{&top};
        int count = 0;
        while (!level.empty() && top.folder.there) {
            std::vector<Walked*> next;
            for (Walked* folder : level) {
                if (stop || ++count > kMostFolders) {
                    found.complete = false;
                    break;
                }
                QStringList books;
                if (!list(*folder, books)) {
                    folder->inside.clear();
                    folder->hasBooks = true;
                    folder->folder.name.clear();  // it is a notebook, and no folder
                }
                for (const QString& path : std::as_const(books)) {
                    const NotebookInfo* const before = knownAt.value(key(path));
                    if (before && namesOnly && !before->away) {
                        seen.insert(key(path));
                        continue;
                    }
                    if (before && NotebookLibrary::stampOf(path) == before->stamp && !before->stamp.isEmpty()) {
                        seen.insert(key(path));
                        if (const QDateTime changed = NotebookFile::lastChanged(path);
                            changed != before->lastModified || before->away) {
                            NotebookInfo now = *before;
                            now.lastModified = changed;
                            now.away = false;
                            found.books.append(now);
                        }
                        continue;
                    }
                    NotebookInfo now = before ? *before : NotebookInfo();
                    now.bundlePath = before ? before->bundlePath : path;
                    now.away = false;
                    if (NotebookLibrary::describe(now)) {
                        seen.insert(key(path));
                        found.books.append(now);
                    } else if (before) {
                        seen.insert(key(path));  // damaged, or half there: as it was
                    }
                }
                for (Walked& inside : folder->inside) {
                    next.push_back(&inside);
                }
            }
            level = found.complete ? std::move(next) : std::vector<Walked*>();
        }
        settle(top);
        QList<Folder> folders;
        flatten(top, byName, folders);
        folders.removeIf([](const Folder& folder) { return folder.name.isEmpty() && folder.depth > 0; });
        found.folders += folders;
    }
    if (stop) {
        found.complete = false;
        return found;
    }

    // ----- What is there no more -----
    QHash<QString, QString> newIds;
    for (const NotebookInfo& book : std::as_const(found.books)) {
        if (!knownAt.contains(key(book.bundlePath)) && !book.documentId.isEmpty()) {
            newIds.insert(book.documentId, book.bundlePath);
        }
    }
    for (const NotebookInfo& book : known) {
        const auto root = std::find_if(roots.cbegin(), roots.cend(), [&](const QString& root) { return isInside(book.bundlePath, root); });
        const bool inFolders = root != roots.cend();
        if (seen.contains(key(book.bundlePath)) || (namesOnly && !inFolders)) {
            continue;
        }
        if (QFileInfo(book.bundlePath).isDir()) {
            if (!inFolders && (NotebookLibrary::stampOf(book.bundlePath) != book.stamp || book.away)) {
                NotebookInfo now = book;
                now.away = false;
                if (NotebookLibrary::describe(now)) {
                    found.books.append(now);
                }
            }
        } else if (const QString now = newIds.value(book.documentId); !now.isEmpty()) {
            found.moved.insert(book.bundlePath, now);
        } else if ((!inFolders || QFileInfo(*root).isDir()) && DeviceStore::isGone(book.documentId, book.bundlePath)) {
            found.gone.append(book.bundlePath);
        } else {
            found.away.insert(book.bundlePath);
        }
    }
    return found;
}

void NotesFolders::look(bool namesOnly)
{
    m_wanted = qMax(m_wanted, namesOnly ? 1 : 2);
    if (!m_running) {
        m_running = true;
        QTimer::singleShot(0, this, &NotesFolders::start);
    }
}

void NotesFolders::hold()
{
    ++m_held;
    ++m_run;
}

void NotesFolders::letGo()
{
    if (--m_held == 0 && m_wanted > 0) {
        look(m_wanted == 1);
    }
}

void NotesFolders::start()
{
    if (m_held > 0) {
        m_running = false;  // m_wanted stays for letGo()
        return;
    }
    const bool namesOnly = std::exchange(m_wanted, 0) == 1;
    const int run = m_run;
    m_stop = false;
    auto* const watcher = new QFutureWatcher<Found>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, namesOnly, run] {
        const Found found = watcher->result();
        watcher->deleteLater();
        if (run != m_run) {
            m_wanted = 2;
        } else if (!m_stop) {
            take(found, namesOnly);
        }
        m_running = false;
        if (m_wanted > 0) {
            look(m_wanted == 1);
        } else if (m_again.interval() > 0) {
            m_again.start();
        }
    });
    watcher->setFuture(QtConcurrent::run(&m_pool, [this, namesOnly, folders = roots(), known = NotebookLibrary::instance()->all()] {
        return find(folders, known, namesOnly, m_stop);
    }));
}

void NotesFolders::take(const Found& found, bool namesOnly)
{
    const bool wasKnown = std::exchange(m_known, true);
    const bool other = !wasKnown || found.folders != m_folders;
    m_folders = found.folders;
    NotebookLibrary::instance()->take(found.books, found.gone, found.away, found.moved);
    Q_UNUSED(namesOnly);
    if (other) {
        emit changed();
    }
    for (auto it = found.moved.cbegin(); it != found.moved.cend(); ++it) {
        emit movedByOthers(it.key(), it.value());
    }
}

void NotesFolders::setFolders(const QList<Folder>& folders)
{
    ++m_run;
    if (m_folders != folders) {
        m_folders = folders;
        emit changed();
    }
    look();
}

void NotesFolders::setWatching(bool on)
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    on = false;  // nobody else gets there
#endif
    m_again.stop();
    m_again.setInterval(on ? everyMs : 0);
    if (on && !m_running) {
        m_again.start();
    }
}

void NotesFolders::finish()
{
    m_stop = true;
    m_again.stop();
    m_pool.waitForDone();
}
