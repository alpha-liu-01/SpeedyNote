// ============================================================================
// Shelf - Implementation
// ============================================================================

#include "Shelf.h"

#include "AppWindow.h"
#include "LibraryModel.h"
#include "Talk.h"
#include "../../app/Settings.h"
#include "../../batch/BatchOperations.h"
#include "../../core/DeviceStore.h"
#include "../../core/Document.h"
#include "../../core/DocumentManager.h"
#include "../../core/NotebookFile.h"
#include "../../library/DeletedNotebooks.h"
#include "../../library/NotesFolders.h"
#include "../../library/PlaceNames.h"
#include "../../platform/DocumentsDirectory.h"
#include "../../platform/PlatformServices.h"
#include "../../sharing/NotebookImporter.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <map>
#include <utility>

namespace {

constexpr int kLookMs = 100;  // for the progress of what takes long

QString parentOf(const QString& path) { return QFileInfo(path).path(); }

QString appData() { return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)); }

QString nameOf(const QString& path)
{
    const NotebookInfo* book = NotebookLibrary::instance()->find(path);
    return book ? book->displayName() : QFileInfo(path).completeBaseName();
}

/// Without a loop of its own, unlike QFileDialog::getExistingDirectory().
/// Only folders are left in it.
bool isBare(const QString& folder)
{
    return !QDirIterator(folder, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories).hasNext();
}

} // namespace

void Shelf::chooseFolder(QObject* context, const QString& title, const QString& from, std::function<void(const QString&)> then)
{
    auto* dialog = new QFileDialog(nullptr, title, from);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::Directory);
    dialog->setOption(QFileDialog::ShowDirsOnly);
    QObject::connect(dialog, &QFileDialog::accepted, context, [dialog, then] {
        if (const QString folder = dialog->selectedFiles().value(0); !folder.isEmpty()) {
            then(QDir::cleanPath(folder));
        }
    });
    dialog->open();
}

Shelf::Shelf(AppWindow* window, LibraryModel* library, Talk* talk, QObject* parent)
    : QObject(parent)
    , m_window(window)
    , m_library(library)
    , m_talk(talk)
{
    m_disk.setMaxThreadCount(1);
    m_exports.setMaxThreadCount(1);
    Settings::instance().onChange(Option::notesFolders, this, [this] {
        emit rootsChanged();
        emit oldPlacesChanged();
    });
    connect(&NotesFolders::instance(), &NotesFolders::changed, this, &Shelf::rootsChanged);
    connect(NotebookLibrary::instance(), &NotebookLibrary::libraryChanged, this, &Shelf::oldPlacesChanged);
}

Shelf::~Shelf()
{
    m_disk.waitForDone();  // the window has called finish()
    m_exports.waitForDone();
}

bool Shelf::hasBin() { return PlatformServices::hasRecycleBin(); }

bool Shelf::canSaveExports() { return PlatformServices::instance().canSaveExports(); }

bool Shelf::hasFiles()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return false;
#else
    return true;
#endif
}

std::shared_ptr<NotebookMover::Progress> Shelf::newProgress()
{
    m_going.append(std::make_shared<NotebookMover::Progress>());
    return m_going.last();
}

template <typename Work, typename After>
void Shelf::inBackground(QThreadPool& pool, Work work, After then)
{
    pool.start([this, work = std::move(work), then = std::move(then)]() mutable {
        auto result = std::make_shared<decltype(work())>(work());
        QMetaObject::invokeMethod(this, [result, then = std::move(then)] { then(*result); }, Qt::QueuedConnection);
    });
}

template <typename Work, typename After>
void Shelf::changeFiles(Work work, After then)
{
    NotesFolders::instance().hold();
    inBackground(m_disk, std::move(work), [then = std::move(then)](const auto& result) {
        then(result);
        NotesFolders::instance().letGo();
    });
}

void Shelf::finish()
{
    m_talk->forget();
    for (const auto& progress : std::as_const(m_going)) {
        progress->cancel = true;
    }
    if (m_stopExport) {
        *m_stopExport = true;
    }
    // What comes after one thing may begin another
    for (int i = 0; i < 3; ++i) {
        m_disk.waitForDone();
        m_exports.waitForDone();
        QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
    }
}

QString Shelf::named(const QStringList& paths) const
{
    return paths.size() == 1 ? tr("\"%1\"").arg(nameOf(paths.first())) : tr("%n notebook(s)", nullptr, int(paths.size()));
}

void Shelf::tellProblems(const QString& title, const QStringList& problems)
{
    if (!problems.isEmpty()) {
        QStringList shown = problems.mid(0, 6);
        if (problems.size() > shown.size()) {
            shown += tr("And %n more.", nullptr, int(problems.size() - shown.size()));
        }
        m_talk->tell(title, shown.join(QLatin1Char('\n')));
    }
}

// ============================================================================
// Moving
// ============================================================================

void Shelf::moveSeveral(const QList<Wanted>& wanted, const QString& text, Then then)
{
    QStringList paths;
    for (const Wanted& one : wanted) {
        paths += one.from;
    }
    m_window->saveTabs(paths, [=, this] { moveSaved(wanted, text, then); });
}

void Shelf::moveSaved(const QList<Wanted>& wanted, const QString& text, Then then)
{
    NotesFolders::instance().hold();
    // Those that are open first. One that goes to another disk is closed for that.
    auto done = std::make_shared<Done>();
    QList<Wanted> closed;
    QStringList toClose;
    for (const Wanted& one : wanted) {
        if (!m_window->isLoaded(one.from)) {
            closed += one;
            continue;
        }
        NotebookMover::Move move;
        move.from = one.from;
        move.name = one.name;
        move.to = !one.to.isEmpty() ? one.to : PlaceNames::freePath(one.folder, one.name.isEmpty() ? nameOf(one.from) : one.name);
        move.shared = pdfsBeside({one.from});
        const NotebookMover::Result result = m_window->moveOpen(move);
        if (result.ok()) {
            done->moved.insert(one.from, result.path);
        } else if (result.problem == NotebookMover::Problem::OtherDisk) {
            closed += one;
            toClose += one.from;
        } else {
            done->problems += tr("\"%1\": %2").arg(nameOf(one.from), NotebookMover::text(result.problem));
        }
    }
    for (const Wanted& one : std::as_const(closed)) {
        m_moving.append(one.from);
    }
    const auto over = [this, closed] {
        for (const Wanted& one : closed) {
            m_moving.removeOne(one.from);
        }
        NotesFolders::instance().letGo();
    };
    if (closed.isEmpty()) {
        NotebookLibrary::instance()->changeSeveral(done->moved, {});
        then(*done);
        NotesFolders::instance().letGo();
        return;
    }
    const bool looksAtIt = m_window->page() == QLatin1String("notebook") && toClose.contains(m_window->path());
    m_window->parkTabs(toClose, [=, this] {
        moveClosed(closed, text, done, [this, looksAtIt, then, over](const Done& all) {
            over();
            if (looksAtIt) {
                m_window->setTab(m_window->tab());
            }
            then(all);
        });
    }, [=] {  // one of them stays open: those that are somewhere else already are all
        NotebookLibrary::instance()->changeSeveral(done->moved, {});
        over();
        then(*done);
    });
}

bool Shelf::isMoving(const QString& path) const
{
    return std::any_of(m_moving.cbegin(), m_moving.cend(), [&](const QString& one) { return PlaceNames::isSamePath(one, path); });
}

void Shelf::moveClosed(const QList<Wanted>& wanted, const QString& text, std::shared_ptr<Done> done, Then then)
{
    QHash<QString, int> users;  // of each PDF
    QHash<QString, QStringList> pdfs;
    QHash<QString, QString> names;
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        for (const QString& pdf : book.pdfs) {
            ++users[pdf];
        }
        pdfs.insert(book.bundlePath, book.pdfs);
        names.insert(book.bundlePath, book.displayName());
    }
    const auto progress = newProgress();
    const auto at = std::make_shared<std::atomic_int>(0);
    const int work = m_talk->beginWork(text, [progress] { progress->cancel = true; });
    auto* look = new QTimer(this);
    connect(look, &QTimer::timeout, this, [this, progress, at, work, all = wanted.size()] {
        const qint64 bytes = progress->allBytes;
        const qreal part = bytes > 0 ? qreal(progress->doneBytes) / qreal(bytes) : 0;
        m_talk->setWork(work, (at->load() + qMin(part, 1.0)) / qreal(all));
    });
    look->start(kLookMs);
    inBackground(m_disk, [wanted, users, pdfs, names, progress, at] {
        Done now;
        for (const Wanted& one : wanted) {
            if (progress->cancel) {
                now.stopped = true;
                break;
            }
            const QString name = names.value(one.from, QFileInfo(one.from).completeBaseName());
            NotebookMover::Move move;
            move.from = one.from;
            move.name = one.name;
            move.to = !one.to.isEmpty() && !QFileInfo::exists(one.to) ? one.to
                : PlaceNames::freePath(one.to.isEmpty() ? one.folder : parentOf(one.to), one.name.isEmpty() ? name : one.name);
            for (const QString& pdf : pdfs.value(one.from)) {
                if (users.value(pdf) > 1) {
                    move.shared.insert(pdf);
                }
            }
            progress->allBytes = 0;
            progress->doneBytes = 0;
            const NotebookMover::Result result = NotebookMover::move(move, progress.get());
            if (result.ok()) {
                now.moved.insert(one.from, result.path);
            } else if (result.problem == NotebookMover::Problem::Stopped) {
                now.stopped = true;
            } else {
                now.problems += tr("\"%1\": %2").arg(name, NotebookMover::text(result.problem));
            }
            ++*at;
        }
        return now;
    }, [this, look, done, then, work, progress](const Done& now) {
        look->deleteLater();
        m_going.removeOne(progress);
        m_talk->endWork(work);
        done->moved.insert(now.moved);
        done->problems += now.problems;
        done->stopped = now.stopped;
        m_window->tabsMoved(now.moved);
        NotebookLibrary::instance()->changeSeveral(done->moved, {});
        NotesFolders::instance().look();
        then(*done);
    });
}

void Shelf::moveTo(const QStringList& paths, const QString& place)
{
    const QString folder = LibraryModel::folderOf(place);
    QList<Wanted> wanted;
    QStringList going;
    for (const QString& path : paths) {
        if (!folder.isEmpty() && NotesFolders::key(parentOf(path)) != NotesFolders::key(folder)) {
            wanted.append({path, folder, {}, {}});
            going += path;
        }
    }
    m_library->stopPicking();
    if (wanted.isEmpty()) {
        return;
    }
    const auto& folders = NotesFolders::instance().folders();
    const auto there = std::find_if(folders.cbegin(), folders.cend(), [&](const NotesFolders::Folder& f) { return f.path == folder; });
    const QString to = there == folders.cend() ? QFileInfo(folder).fileName() : LibraryModel::nameOfFolder(*there);
    const bool none = there != folders.cend() && LibraryModel::isNoFolder(*there);
    const QString what = named(going);
    moveSeveral(wanted, tr("Moving %1").arg(what), [this, to, none, what, all = going.size()](const Done& done) {
        tellProblems(tr("Not everything was moved"), done.problems);
        if (done.moved.isEmpty()) {
            return;
        }
        QString text = none && done.count() == all ? tr("%1 is in no folder now").arg(what)
                     : done.count() == all ? tr("%1 moved to \"%2\"").arg(what, to)
                                           : tr("%n notebook(s) moved to \"%1\"", nullptr, done.count()).arg(to);
        if (done.count() == 1) {
            const QString now = done.moved.cbegin().value();
            if (PlaceNames::key(QFileInfo(done.moved.cbegin().key()).fileName()) != PlaceNames::key(QFileInfo(now).fileName())) {
                text += QStringLiteral(". ") + tr("There was one with this name already, so it is called \"%1\" now.").arg(nameOf(now));
            }
        }
        m_talk->say(text, [this, moved = done.moved, what] {
            QList<Wanted> back;
            for (auto it = moved.cbegin(); it != moved.cend(); ++it) {
                back.append({it.value(), {}, {}, it.key()});
            }
            moveSeveral(back, tr("Moving %1").arg(what), [this](const Done& done) { tellProblems(tr("Not everything was moved back"), done.problems); });
        });
    });
}

void Shelf::rename(const QString& path)
{
    const QString name = nameOf(path);
    const QString folder = parentOf(path);
    m_talk->askForText(tr("Name of the notebook"), QString(), name, [this, path, name, folder](int button, const QString& text) {
        const QString wanted = text.trimmed();
        if (button < 0 || wanted.isEmpty() || wanted == name) {
            return;
        }
        const Wanted one{path, folder, wanted, folder + QLatin1Char('/') + PlaceNames::toFile(wanted) + QStringLiteral(".snb")};
        moveSeveral({one}, tr("Renaming"), [this](const Done& done) { tellProblems(tr("The name could not be changed"), done.problems); });
    }, [path, folder](const QString& text) {
        const QString file = PlaceNames::toFile(text);
        if (file.isEmpty()) {
            return text.isEmpty() ? QString() : tr("The name needs a letter or a number.");
        }
        const QString other = PlaceNames::existing(folder, file + QStringLiteral(".snb"));
        return other.isEmpty() || PlaceNames::key(QFileInfo(other).fileName()) == PlaceNames::key(QFileInfo(path).fileName())
            ? QString() : tr("There is a notebook with this name already.");
    });
}

// ============================================================================
// Copies
// ============================================================================

void Shelf::duplicate(const QStringList& paths)
{
    m_library->stopPicking();
    if (!paths.isEmpty()) {
        m_window->saveTabs(paths, [this, paths] { duplicateSaved(paths); });
    }
}

void Shelf::duplicateSaved(const QStringList& paths)
{
    QList<QPair<QString, QString>> books;  // and their names
    for (const QString& path : paths) {
        books.append({path, nameOf(path)});
    }
    const auto progress = newProgress();
    const int work = m_talk->beginWork(tr("Copying %1").arg(named(paths)), [progress] { progress->cancel = true; });
    struct Made { QList<NotebookInfo> books; QStringList problems; };
    changeFiles([books, progress] {
        Made made;
        for (const auto& [path, name] : books) {
            const QString copy = tr("%1 copy").arg(name);
            const NotebookMover::Result result = NotebookMover::copy(path, PlaceNames::freePath(parentOf(path), copy), copy, progress.get());
            NotebookInfo info;
            info.bundlePath = result.path;
            if (result.ok() && NotebookLibrary::describe(info)) {
                made.books.append(info);
            } else if (result.problem != NotebookMover::Problem::Stopped) {
                made.problems += tr("\"%1\": %2").arg(name, NotebookMover::text(result.problem));
            }
        }
        return made;
    }, [this, work, progress](const Made& made) {
        m_going.removeOne(progress);
        m_talk->endWork(work);
        NotebookLibrary::instance()->changeSeveral({}, {}, made.books);
        tellProblems(tr("Not everything was copied"), made.problems);
        if (made.books.size() == 1) {
            m_talk->say(tr("Copied as \"%1\"").arg(made.books.first().displayName()));
        } else if (!made.books.isEmpty()) {
            m_talk->say(tr("%n notebook(s) copied", nullptr, int(made.books.size())));
        }
    });
}

void Shelf::saveCopy(const QString& path)
{
    if (!hasFiles()) {
        return;
    }
    const QString name = nameOf(path);
    m_window->askForPlace(tr("Save a copy"), name, [this, path, name](const QString& to) {
        if (!to.isEmpty()) {
            m_window->saveTabs({path}, [this, path, name, to] { copySaved(path, name, to); });
        }
    });
}

void Shelf::copySaved(const QString& path, const QString& name, const QString& to)
{
    const auto progress = newProgress();
    const int work = m_talk->beginWork(tr("Copying \"%1\"").arg(name), [progress] { progress->cancel = true; });
    changeFiles([path, to, progress] {
        return NotebookMover::copy(path, to, QFileInfo(to).completeBaseName(), progress.get());
    }, [this, work, progress](const NotebookMover::Result& result) {
        m_going.removeOne(progress);
        m_talk->endWork(work);
        if (result.ok()) {
            NotebookInfo info;
            info.bundlePath = result.path;
            if (NotebookLibrary::describe(info)) {
                NotebookLibrary::instance()->changeSeveral({}, {}, {info});
            }
            m_talk->say(tr("A copy is in %1").arg(QDir::toNativeSeparators(parentOf(result.path))));
        } else if (result.problem != NotebookMover::Problem::Stopped) {
            m_talk->tell(tr("The copy could not be made"), NotebookMover::text(result.problem));
        }
    });
}

// ============================================================================
// Deleting
// ============================================================================

QSet<QString> Shelf::pdfsBeside(const QStringList& without)
{
    QSet<QString> pdfs;
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        if (!without.contains(book.bundlePath)) {
            pdfs.unite(QSet<QString>(book.pdfs.cbegin(), book.pdfs.cend()));
        }
    }
    return pdfs;
}

void Shelf::remove(const QStringList& paths)
{
    m_library->stopPicking();
    if (paths.isEmpty()) {
        return;
    }
    m_window->closeTabs(paths, [this, paths] {
        QList<NotebookInfo> books;
        for (const QString& path : paths) {
            if (const NotebookInfo* book = NotebookLibrary::instance()->find(path)) {
                books += *book;
            }
        }
        const QString text = tr("%1 deleted").arg(named(paths));
        m_library->hide(paths);
        m_talk->say(text, [this, paths] { m_library->unhide(paths); }, [this, books] { throwAway(books, {}); });
    });
}

/// "Undo" is gone. @p folder: all of it, or empty
void Shelf::throwAway(const QList<NotebookInfo>& books, const QString& folder)
{
    struct Gone { QStringList paths; QList<NotebookInfo> noBin; QStringList problems; bool folder = false; };
    const auto infos = NotebookLibrary::instance()->all();
    changeFiles([books, folder, infos] {
        Gone gone;
        QHash<QString, int> users;
        for (const NotebookInfo& book : infos) {
            for (const QString& pdf : book.pdfs) {
                ++users[pdf];
            }
        }
        if (hasBin()) {
            if (!folder.isEmpty()) {
                gone.folder = !QFileInfo::exists(folder) || PlatformServices::instance().recycle(folder);
            }
            for (const NotebookInfo& book : books) {
                const QStringList pdfs = folder.isEmpty() ? DocumentManager::copiedPdfs(book.documentId, book.bundlePath) : QStringList();
                if (folder.isEmpty() ? !QFileInfo::exists(book.bundlePath) || PlatformServices::instance().recycle(book.bundlePath) : gone.folder) {
                    gone.paths += book.bundlePath;
                    for (const QString& pdf : pdfs) {
                        if (--users[pdf] <= 0) {
                            PlatformServices::instance().recycle(pdf);
                        }
                    }
                } else {
                    gone.noBin += book;
                }
            }
            return gone;
        }
        for (const NotebookInfo& book : books) {
            QSet<QString> shared;
            for (const QString& pdf : book.pdfs) {
                if (--users[pdf] > 0) {
                    shared.insert(pdf);
                }
            }
            if (const QString problem = DeletedNotebooks::put(book, shared); problem.isEmpty()) {
                gone.paths += book.bundlePath;
            } else {
                gone.problems += tr("\"%1\": %2").arg(book.displayName(), problem);
            }
        }
        gone.folder = !folder.isEmpty() && gone.problems.isEmpty() && isBare(folder) && QDir(folder).removeRecursively();
        return gone;
    }, [this, books, folder](const Gone& gone) {
        QStringList paths;
        for (const NotebookInfo& book : books) {
            paths += book.bundlePath;
        }
        NotebookLibrary::instance()->changeSeveral({}, gone.paths);
        if (!folder.isEmpty()) {
            QList<NotesFolders::Folder> folders = NotesFolders::instance().folders();
            if (gone.folder) {
                folders.removeIf([&](const NotesFolders::Folder& f) { return NotesFolders::isInside(f.path, folder); });
            }
            NotesFolders::instance().setFolders(folders);
        }
        m_library->unhide(paths, folder.isEmpty() ? QStringList() : QStringList{folder});
        if (!hasBin()) {
            readDeleted();
        }
        tellProblems(tr("Not everything could be deleted"), gone.problems);
        const bool folderStays = !folder.isEmpty() && !gone.folder;
        if (hasBin() && (!gone.noBin.isEmpty() || folderStays) && !m_window->isQuitting()) {
            QStringList stay;
            for (const NotebookInfo& book : gone.noBin) {
                stay += book.bundlePath;
            }
            m_talk->ask(folderStays ? tr("Delete the folder \"%1\" for good?").arg(QFileInfo(folder).fileName()) : tr("Delete %1 for good?").arg(named(stay)),
                        tr("There is no recycle bin for this place, or it can't be used. This can't be undone."),
                        {QCoreApplication::translate("QPlatformTheme", "Cancel"), tr("Delete")},
                        [this, books = gone.noBin, folder = folderStays ? folder : QString()](int button) {
                            if (button == 1) {
                                removeNow(books, folder);
                            }
                        }, 1);
        }
    });
}

/// For good
void Shelf::removeNow(const QList<NotebookInfo>& books, const QString& folder)
{
    QSet<QString> going;
    for (const NotebookInfo& book : books) {
        going.insert(book.bundlePath);
    }
    QList<NotebookInfo> others = NotebookLibrary::instance()->all();
    others.removeIf([&](const NotebookInfo& book) { return going.contains(book.bundlePath); });
    struct Gone { QStringList paths; QStringList problems; };
    changeFiles([books, folder, others, going]() mutable {
        Gone gone;
        const QList<DeletedNotebooks::Entry> deleted = hasBin() ? QList<DeletedNotebooks::Entry>() : DeletedNotebooks::list();
        for (const DeletedNotebooks::Entry& entry : deleted) {
            if (!going.contains(entry.book.bundlePath)) {
                others.append(entry.book);  // it may come back, and use the same PDF
            }
        }
        for (const NotebookInfo& book : books) {
            if (DeletedNotebooks::remove(book.bundlePath, book.documentId, others)) {
                gone.paths += book.bundlePath;
            } else {
                gone.problems += tr("\"%1\": another program is using it, or you may not delete it.").arg(book.displayName());
            }
        }
        if (!folder.isEmpty() && gone.problems.isEmpty() && !QDir(folder).removeRecursively()) {
            gone.problems += tr("Something is left in \"%1\".").arg(QFileInfo(folder).fileName());
        }
        return gone;
    }, [this, books](const Gone& gone) {
        for (const NotebookInfo& book : books) {
            if (gone.paths.contains(book.bundlePath)) {
                NotebookLibrary::instance()->removeThumbnail(book.documentId);
            }
        }
        NotebookLibrary::instance()->changeSeveral({}, gone.paths);
        NotesFolders::instance().look();
        readDeleted();
        tellProblems(tr("Not everything could be deleted"), gone.problems);
    });
}

void Shelf::readDeleted()
{
    if (!hasBin()) {
        inBackground(m_disk, [others = NotebookLibrary::instance()->all()] {
            DeletedNotebooks::removeExpired(QDateTime::currentDateTime(), others);
            return DeletedNotebooks::list();
        }, [this](const QList<DeletedNotebooks::Entry>& deleted) { m_library->setDeleted(deleted); });
    }
}

void Shelf::putBack(const QStringList& paths)
{
    QList<DeletedNotebooks::Entry> entries = m_library->deletedOnes();
    entries.removeIf([&](const DeletedNotebooks::Entry& entry) { return !paths.contains(entry.book.bundlePath); });
    m_library->stopPicking();
    struct Back { QList<NotebookInfo> books; QStringList problems; };
    changeFiles([entries] {
        Back back;
        for (const DeletedNotebooks::Entry& entry : entries) {
            NotebookInfo book = entry.book;
            QString to;
            if (const QString problem = DeletedNotebooks::putBack(entry, to); !problem.isEmpty()) {
                back.problems += tr("\"%1\": %2").arg(entry.book.displayName(), problem);
                continue;
            }
            book.bundlePath = to;
            NotebookLibrary::describe(book);
            back.books += book;
        }
        return back;
    }, [this](const Back& back) {
        NotebookLibrary::instance()->changeSeveral({}, {}, back.books);
        NotesFolders::instance().look();
        readDeleted();
        tellProblems(tr("Not everything could be put back"), back.problems);
        if (back.books.size() == 1) {
            const QString folder = parentOf(back.books.first().bundlePath);
            m_talk->say(NotesFolders::key(folder) == NotesFolders::key(NotesFolders::main())
                            ? tr("\"%1\" is back").arg(back.books.first().displayName())
                            : tr("\"%1\" is back in \"%2\"").arg(back.books.first().displayName(), QFileInfo(folder).fileName()));
        } else if (!back.books.isEmpty()) {
            m_talk->say(tr("%n notebook(s) are back", nullptr, int(back.books.size())));
        }
    });
}

void Shelf::removeForGood(const QStringList& paths)
{
    QList<NotebookInfo> books;
    for (const DeletedNotebooks::Entry& entry : m_library->deletedOnes()) {
        if (paths.isEmpty() || paths.contains(entry.book.bundlePath)) {
            books += entry.book;
        }
    }
    m_library->stopPicking();
    if (books.isEmpty()) {
        return;
    }
    m_talk->ask(books.size() == 1 ? tr("Delete \"%1\" for good?").arg(books.first().displayName())
                                  : tr("Delete %n notebook(s) for good?", nullptr, int(books.size())),
                tr("This can't be undone. Earlier versions go as well."),
                {QCoreApplication::translate("QPlatformTheme", "Cancel"), tr("Delete")}, [this, books](int button) {
                    if (button == 1) {
                        removeNow(books, {});
                    }
                }, 1);
}

// ============================================================================
// Marks
// ============================================================================

void Shelf::toggleMark(const QStringList& paths, int mark)
{
    NotebookLibrary* library = NotebookLibrary::instance();
    const bool off = m_library->marksOf(paths).contains(mark);
    library->setMarks(paths, [mark, off](NotebookInfo& book) {
        book.marks.removeAll(mark);
        if (!off) {
            book.marks.append(mark);
        }
        book.marksHere = true;  // until the notebook has it
    });
    QList<QPair<QString, QList<int>>> toWrite;
    for (const QString& path : paths) {
        if (const NotebookInfo* book = library->find(path); book && !m_window->setMarks(path, book->marks)) {
            toWrite.append({path, book->marks});
        }
    }
    if (toWrite.isEmpty()) {
        return;
    }
    inBackground(m_disk, [toWrite] {
        QHash<QString, QList<int>> written;
        for (const auto& [path, marks] : toWrite) {
            if (Document::setMarks(path, marks)) {  // not into the old format, nor where it can only be read
                written.insert(path, marks);
            }
        }
        return written;
    }, [](const QHash<QString, QList<int>>& written) {
        NotebookLibrary::instance()->setMarks(written.keys(), [&](NotebookInfo& book) {
            if (book.marks == written.value(book.bundlePath)) {
                book.marksHere = false;
            }
        });
    });
}

void Shelf::newCategory(const QStringList& paths)
{
    m_talk->askForText(tr("New category"), tr("Category and rating are kept on this device."), {},
                       [this, paths](int button, const QString& text) {
                           if (button >= 0) {
                               setCategory(paths, text);
                           }
                       }, nullptr, true);
}

void Shelf::setCategory(const QStringList& paths, const QString& name)
{
    NotebookLibrary::instance()->setClassification(paths, name, std::nullopt);
}

void Shelf::setRating(const QStringList& paths, int stars)
{
    NotebookLibrary::instance()->setClassification(paths, std::nullopt, stars);
}

void Shelf::nameMark(int mark)
{
    m_talk->askForText(tr("Name of this mark"), tr("Only on this device. Without a name it is called by its colour."),
                       Settings::get(Option::markNames).value(mark - 1), [this, mark](int button, const QString& text) {
                           if (button >= 0) {
                               m_library->setMarkName(mark, text);
                           }
                       });
}

// ============================================================================
// Folders
// ============================================================================

QString Shelf::wrongFolderName(const QString& parent, const QString& name, const QString& now) const
{
    const QString file = PlaceNames::toFile(name);
    if (name.trimmed().isEmpty()) {
        return {};
    }
    if (file.isEmpty()) {
        return tr("The name needs a letter or a number.");
    }
    if (file.endsWith(QLatin1String(".snb"), Qt::CaseInsensitive)) {
        return tr("Only notebooks end with \".snb\".");
    }
    const QString other = PlaceNames::existing(parent, file);
    return other.isEmpty() || (!now.isEmpty() && PlaceNames::key(QFileInfo(other).fileName()) == PlaceNames::key(QFileInfo(now).fileName()))
        ? QString() : tr("There is a folder or a file with this name already.");
}

void Shelf::newFolder(const QString& place, const QStringList& move)
{
    const QString chosen = LibraryModel::folderOf(place);
    const QString parent = chosen.isEmpty() ? NotesFolders::main() : chosen;
    m_talk->askForText(tr("New folder"), QString(), QString(), [this, parent, move](int button, const QString& text) {
        const QString name = PlaceNames::toFile(text);
        if (button < 0 || name.isEmpty()) {
            return;
        }
        const QString path = parent + QLatin1Char('/') + name;
        if (!QDir().mkpath(path)) {
            m_talk->tell(tr("The folder could not be made"), QDir::toNativeSeparators(path));
            return;
        }
        QList<NotesFolders::Folder> folders = NotesFolders::instance().folders();
        qsizetype at = 0;
        while (at < folders.size() && NotesFolders::key(folders[at].path) != NotesFolders::key(parent)) {
            ++at;
        }
        if (at < folders.size()) {
            const int depth = folders[at].depth + 1;
            // Behind those that come before it by name
            for (++at; at < folders.size() && folders[at].depth >= depth; ++at) {
                if (folders[at].depth == depth && QString::localeAwareCompare(folders[at].name, name) > 0) {
                    break;
                }
            }
            folders.insert(at, {path, name, depth, true});
        }
        NotesFolders::instance().setFolders(folders);
        if (!move.isEmpty()) {
            moveTo(move, LibraryModel::placeOf(path));
        }
    }, [this, parent](const QString& text) { return wrongFolderName(parent, text); }, true);
}

void Shelf::renameFolder(const QString& place)
{
    const QString path = LibraryModel::folderOf(place);
    const QString parent = parentOf(path);
    const QString before = QFileInfo(path).fileName();
    m_talk->askForText(tr("Name of the folder"), QString(), before, [this, path, parent, before](int button, const QString& text) {
        const QString name = PlaceNames::toFile(text);
        if (button < 0 || name.isEmpty() || name == before) {
            return;
        }
        QStringList inside;
        for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
            if (NotesFolders::isInside(book.bundlePath, path)) {
                inside += book.bundlePath;
            }
        }
        m_window->saveTabs(inside, [this, path, to = parent + QLatin1Char('/') + name] { renameSaved(path, to); });
    }, [this, parent, path](const QString& text) { return wrongFolderName(parent, text, path); });
}

void Shelf::renameSaved(const QString& path, const QString& to)
{
    const QString name = QFileInfo(to).fileName();
    const auto inThere = [&](const QString& old) { return to + old.mid(path.size()); };
    QHash<QString, QString> ids, moved;
    QStringList open;
    bool saved = true;
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        if (NotesFolders::isInside(book.bundlePath, path)) {
            ids.insert(book.bundlePath, book.documentId);
            moved.insert(book.bundlePath, inThere(book.bundlePath));
            if (m_window->isLoaded(book.bundlePath)) {
                open += book.bundlePath;
                saved = saved && m_window->aboutToMove(book.bundlePath);
            }
        }
    }
    const bool done = saved && NotebookMover::renameFolder(path, to);
    if (done) {
        NotebookMover::folderMoved(path, to, ids);
    }
    for (const QString& book : std::as_const(open)) {
        m_window->hasMoved(book, done ? inThere(book) : book);
    }
    if (!done) {
        m_talk->tell(tr("The name could not be changed"),
                     tr("Another program is using something in this folder, or you may not change it."));
        return;
    }
    m_window->tabsMoved(moved);
    QList<NotesFolders::Folder> folders = NotesFolders::instance().folders();
    for (NotesFolders::Folder& folder : folders) {
        if (folder.path == path) {
            folder.name = name;
        }
        if (NotesFolders::isInside(folder.path, path)) {
            folder.path = inThere(folder.path);
        }
    }
    const bool shown = NotesFolders::isInside(LibraryModel::folderOf(m_library->place()), path) && m_library->isInFolder();
    const QString nowAt = shown ? LibraryModel::placeOf(inThere(LibraryModel::folderOf(m_library->place()))) : QString();
    NotebookLibrary::instance()->blockSignals(true);  // both at once
    NotebookLibrary::instance()->changeSeveral(moved, {});
    NotebookLibrary::instance()->blockSignals(false);
    NotesFolders::instance().setFolders(folders);
    if (shown) {
        m_library->setPlace(nowAt);
    }
    emit NotebookLibrary::instance()->libraryChanged();
}

void Shelf::removeFolder(const QString& place)
{
    const QString path = LibraryModel::folderOf(place);
    if (path.isEmpty() || NotesFolders::key(NotesFolders::rootOf(path)) == NotesFolders::key(path)) {
        return;  // not a notes folder itself
    }
    struct Inside { QStringList books; int others = 0; };
    inBackground(m_disk, [path] {
        Inside inside;
        QStringList level{path};
        while (!level.isEmpty() && inside.others < 1000) {
            const QFileInfoList entries = QDir(level.takeLast()).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
            for (const QFileInfo& entry : entries) {
                if (!entry.isDir() || entry.isSymLink()) {
                    ++inside.others;
                } else if (NotebookFile::exists(entry.filePath())) {
                    inside.books += entry.filePath();
                } else {
                    level += entry.filePath();
                }
            }
        }
        return inside;
    }, [this, path](const Inside& inside) {
        const QString name = QFileInfo(path).fileName();
        const auto go = [this, path, name, books = inside.books] {
            m_window->closeTabs(books, [this, path, name, books] {
                QList<NotebookInfo> infos;
                for (const QString& book : books) {
                    const NotebookInfo* known = NotebookLibrary::instance()->find(book);
                    NotebookInfo info;
                    info.bundlePath = book;
                    info.documentId = known ? known->documentId : Document::peekBundleId(book);
                    infos += known ? *known : info;
                }
                m_library->hide({}, {path});
                m_talk->say(tr("Folder \"%1\" deleted").arg(name), [this, path] { m_library->unhide({}, {path}); },
                            [this, infos, path] { throwAway(infos, path); });
            });
        };
        if (inside.books.isEmpty() && inside.others == 0) {
            go();
            return;
        }
        QStringList what;
        if (!inside.books.isEmpty()) {
            what += tr("%n notebook(s)", nullptr, int(inside.books.size()));
        }
        if (inside.others > 0) {
            what += tr("%n other file(s)", nullptr, inside.others);
        }
        m_talk->ask(tr("Delete the folder \"%1\"?").arg(name),
                    tr("In it: %1.").arg(what.join(QStringLiteral(", "))) + QLatin1Char(' ')
                        + (hasBin() ? tr("All of it goes to the recycle bin.") : tr("The notebooks are kept under \"Deleted\" for 30 days.")),
                    {tr("Delete"), QCoreApplication::translate("QPlatformTheme", "Cancel")}, [go](int button) {
                        if (button == 0) {
                            go();
                        }
                    }, 0);
    });
}

// ============================================================================
// Notes folders
// ============================================================================

QVariantList Shelf::roots() const
{
    QVariantList list;
    const QStringList roots = NotesFolders::roots();
    for (const QString& path : roots) {
        list += QVariantMap{{QStringLiteral("path"), path},
                            {QStringLiteral("shown"), QDir::toNativeSeparators(path)},
                            {QStringLiteral("name"), QFileInfo(path).fileName()},
                            // The usual one is made with the first notebook
                            {QStringLiteral("there"), path == NotesFolders::usual() || QFileInfo(path).isDir()},
                            {QStringLiteral("main"), path == roots.first()}};
    }
    return list;
}

void Shelf::addRoot()
{
    chooseFolder(this, tr("Another folder with notebooks"), PlatformPaths::documentsDirectory(), [this](const QString& folder) {
        const QStringList roots = NotesFolders::roots();
        if (std::any_of(roots.cbegin(), roots.cend(), [&](const QString& root) { return NotesFolders::isInside(folder, root); })) {
            m_talk->say(tr("This folder is there already."));
            return;
        }
        if (NotesFolders::isInside(QDir::homePath(), folder)) {
            m_talk->tell(tr("Not this folder"), tr("There is too much in it that has nothing to do with notebooks. Choose the one that they are in."));
            return;
        }
        // One that is inside of it now is a folder like any other in it
        NotesFolders::setRoots(roots + QStringList{folder});
    });
}

void Shelf::dropRoot(const QString& path)
{
    QStringList roots = NotesFolders::roots();
    roots.removeAll(path);
    if (!roots.isEmpty()) {
        NotesFolders::setRoots(roots);
    }
}

void Shelf::setMainRoot(const QString& path)
{
    QStringList roots = NotesFolders::roots();
    if (roots.removeAll(path) > 0) {
        NotesFolders::setRoots(QStringList{path} + roots);
    }
}

// ============================================================================
// Notebooks of 1.x
// ============================================================================

QVariantList Shelf::oldPlaces() const
{
    // By folder, but all of those in the app's own storage are one place
    std::map<QString, QStringList> places;
    const QStringList roots = NotesFolders::roots();
    const QString own = appData();
    const auto& all = NotebookLibrary::instance()->all();
    for (const NotebookInfo& book : all) {
        if (book.away || std::any_of(roots.cbegin(), roots.cend(), [&](const QString& root) { return NotesFolders::isInside(book.bundlePath, root); })) {
            continue;
        }
        places[NotesFolders::isInside(book.bundlePath, own) ? QString() : parentOf(book.bundlePath)] += book.displayName();
    }
    QVariantList list;
    for (auto& [folder, books] : places) {
        books.sort(Qt::CaseInsensitive);
        const bool isOwn = !folder.isEmpty();
        // Not a folder that everything lands in, nor one that has a notes folder in it
        const bool stays = isOwn && hasFiles() && !NotesFolders::isInside(QDir::homePath(), folder)
            && folder != QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation))
            && folder != QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation))
            && std::none_of(roots.cbegin(), roots.cend(), [&, f = folder](const QString& root) { return NotesFolders::isInside(root, f); });
        list += QVariantMap{{QStringLiteral("id"), folder},
                            {QStringLiteral("name"), isOwn ? QFileInfo(folder).fileName() : tr("In the app's own storage")},
                            {QStringLiteral("about"), isOwn ? QDir::toNativeSeparators(folder) : tr("Only SpeedyNote can see them there")},
                            {QStringLiteral("books"), books.mid(0, 12).join(QStringLiteral(", "))},
                            {QStringLiteral("count"), int(books.size())},
                            {QStringLiteral("on"), !isOwn},
                            {QStringLiteral("stays"), stays}};
    }
    return list;
}

void Shelf::settle(const QStringList& move, const QStringList& stay)
{
    Settings::set(Option::offeredToMove, true);
    const QString main = NotesFolders::main();
    const QString own = appData();
    QList<Wanted> wanted;
    const QStringList roots = NotesFolders::roots();
    const QVariantList places = oldPlaces();
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        if (book.away || std::any_of(roots.cbegin(), roots.cend(), [&](const QString& root) { return NotesFolders::isInside(book.bundlePath, root); })) {
            continue;
        }
        const QString from = NotesFolders::isInside(book.bundlePath, own) ? QString() : parentOf(book.bundlePath);
        if (!move.contains(from)) {
            continue;
        }
        // The starred folder of 1.x becomes a real one. A folder of the user's own keeps its name.
        const auto place = std::find_if(places.cbegin(), places.cend(), [&](const QVariant& p) { return p.toMap().value(QStringLiteral("id")) == from; });
        const bool keeps = place != places.cend() && place->toMap().value(QStringLiteral("stays")).toBool()
            && place->toMap().value(QStringLiteral("count")).toInt() > 1;
        const QString folder = PlaceNames::toFile(!book.starredFolder.isEmpty() ? book.starredFolder : keeps ? QFileInfo(from).fileName() : QString());
        wanted.append({book.bundlePath, folder.isEmpty() ? main : main + QLatin1Char('/') + folder, {}, {}});
    }
    if (!stay.isEmpty()) {
        NotesFolders::setRoots(roots + stay);
    }
    if (wanted.isEmpty()) {
        return;
    }
    // Two starred folders that differ only in capitals, or one that is there already
    QHash<QString, QString> spelled;
    for (Wanted& one : wanted) {
        if (one.folder != main) {
            QString& same = spelled[PlaceNames::key(QFileInfo(one.folder).fileName())];
            if (same.isEmpty()) {
                const QString there = PlaceNames::existing(main, QFileInfo(one.folder).fileName());
                same = there.isEmpty() ? one.folder : main + QLatin1Char('/') + QFileInfo(there).fileName();
            }
            one.folder = same;
        }
    }
    moveSeveral(wanted, tr("Moving %n notebook(s)", nullptr, int(wanted.size())), [this](const Done& done) {
        NotebookLibrary::instance()->setMarks(done.moved.values(), [](NotebookInfo& book) { book.starredFolder.clear(); });
        tellProblems(tr("Not everything was moved"), done.problems);
        if (!done.moved.isEmpty()) {
            m_talk->say(tr("%n notebook(s) moved to your notes folder", nullptr, done.count()));
        }
    });
}

// ============================================================================
// In and out
// ============================================================================

void Shelf::openFiles()
{
    PlatformServices& system = PlatformServices::instance();
    if (!hasFiles()) {
        system.pickNotebooks([self = QPointer<Shelf>(this)](const QStringList& files) {
            if (self) {
                self->import(files, true);
            }
        });
        return;
    }
    // A notebook is a folder, and dialogs for files don't let one choose that. Its main file will do.
    auto* dialog = new QFileDialog(nullptr, tr("Open or import"), Settings::folder(Option::lastOpenFolder, PlatformPaths::documentsDirectory()),
                                   tr("Notebooks and PDFs (*.snbx *.pdf %1 %2)")
                                       .arg(QLatin1String(NotebookFile::kName), QLatin1String(NotebookFile::kOldName)));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFiles);
    connect(dialog, &QFileDialog::accepted, this, [this, dialog] {
        QStringList packages;
        const QStringList files = dialog->selectedFiles();
        for (const QString& path : files) {
            const QFileInfo file(path);
            const bool inNotebook = file.fileName() == QLatin1String(NotebookFile::kName) || file.fileName() == QLatin1String(NotebookFile::kOldName);
            Settings::set(Option::lastOpenFolder, inNotebook ? parentOf(file.path()) : file.path());
            if (file.suffix().compare(QLatin1String("snbx"), Qt::CaseInsensitive) == 0) {
                packages += path;
            } else {
                m_window->openNotebook(inNotebook ? file.path() : path);
            }
        }
        import(packages, false);
    });
    dialog->open();
}

void Shelf::import(const QStringList& packages, bool temporary)
{
    if (packages.isEmpty()) {
        return;
    }
    QString folder = m_library->newPlace();
    if (!QFileInfo(folder).isDir() && folder != NotesFolders::usual()) {
        folder = DocumentManager::unnamedFolder();  // the drive isn't connected
    }
    const auto progress = newProgress();
    const int work = m_talk->beginWork(packages.size() == 1 ? tr("Unpacking \"%1\"").arg(QFileInfo(packages.first()).completeBaseName())
                                                            : tr("Unpacking %n notebook(s)", nullptr, int(packages.size())),
                      packages.size() == 1 ? std::function<void()>() : [progress] { progress->cancel = true; });
    struct Unpacked { QList<NotebookInfo> books; QStringList problems; };
    changeFiles([packages, folder, temporary, progress, known = NotebookLibrary::instance()->all()]() mutable {
        Unpacked unpacked;
        QDir().mkpath(folder);
        for (const QString& package : std::as_const(packages)) {
            if (progress->cancel) {
                break;
            }
            const NotebookImporter::ImportResult result = NotebookImporter::importPackage(package, folder, known);
            if (temporary) {
                QFile::remove(package);
            }
            NotebookInfo book;
            book.bundlePath = result.extractedSnbPath;
            if (result.success && NotebookLibrary::describe(book)) {
                book.lastAccessed = QDateTime::currentDateTime();
                unpacked.books += book;
                known += book;
            } else {
                unpacked.problems += tr("\"%1\": %2").arg(QFileInfo(package).fileName(), result.errorMessage);
            }
        }
        return unpacked;
    }, [this, work, progress](const Unpacked& unpacked) {
        m_going.removeOne(progress);
        m_talk->endWork(work);
        NotebookLibrary::instance()->changeSeveral({}, {}, unpacked.books);
        NotesFolders::instance().look();
        tellProblems(tr("This can't be opened"), unpacked.problems);
        if (unpacked.books.size() == 1 && unpacked.problems.isEmpty()) {
            m_window->openNotebook(unpacked.books.first().bundlePath);
        } else if (!unpacked.books.isEmpty()) {
            m_talk->say(tr("%n notebook(s) imported", nullptr, int(unpacked.books.size())));
        }
    });
}

void Shelf::showFile(const QString& path) { PlatformServices::instance().showInFileManager(path); }

QString Shelf::oldCopyOf(const QString& path) const
{
    const NotebookInfo* book = NotebookLibrary::instance()->find(path);
    return book ? DeviceStore::oldCopy(book->documentId, path) : QString();
}

void Shelf::give(const QStringList& paths, const QVariantMap& how)
{
    m_library->stopPicking();
    if (paths.isEmpty()) {
        return;
    }
    if (m_stopExport) {
        m_talk->say(tr("Something is being exported already."));
        return;
    }
    QVariantMap all{{QStringLiteral("kind"), Settings::get(Option::exportKind)}};
    all.insert(how);
    m_window->saveTabs(paths, [this, paths, all] { giveSaved(paths, all); });
}

QVariantMap Shelf::about(const QStringList& paths) const
{
    bool canvas = false, pages = false;
    int count = 0;
    for (const QString& path : paths) {
        const NotebookInfo* book = NotebookLibrary::instance()->find(path);
        (book && book->isEdgeless ? canvas : pages) = true;
        count = book && paths.size() == 1 ? book->pages : 0;
    }
    if (paths.size() == 1 && m_window->path() == paths.first()) {
        canvas = !m_window->isPaged();
        pages = !canvas;
        count = m_window->pageCount();
    }
    return {{QStringLiteral("canvas"), canvas}, {QStringLiteral("pages"), pages}, {QStringLiteral("count"), count}};
}

bool Shelf::isRange(const QString& text, int count)
{
    static const QRegularExpression kForm(QStringLiteral("^\\s*\\d+\\s*(-\\s*\\d+\\s*)?(,\\s*\\d+\\s*(-\\s*\\d+\\s*)?)*$"));
    return text.trimmed().isEmpty() || (kForm.match(text).hasMatch() && (count <= 0 || !MuPdfExporter::parsePageRange(text, count).isEmpty()));
}

void Shelf::giveSaved(const QStringList& paths, const QVariantMap& how)
{
    const QString suffix = how.value(QStringLiteral("kind")) == QLatin1String("pdf") ? QStringLiteral(".pdf") : QStringLiteral(".snbx");
    if (canSaveExports() && how.value(QStringLiteral("save")).toBool()) {
        // The exporters need seekable files. A document provider may only offer
        // a stream. Keep these separate from files still in use by a share.
        const auto staging = std::make_shared<QTemporaryDir>();
        if (!staging->isValid()) {
            m_talk->tell(tr("Nothing was exported"), staging->errorString());
            return;
        }
        write(paths, how, staging->path(), staging);
        return;
    }
    if (!hasFiles()) {
        const QString folder = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/share");
        QDir(folder).removeRecursively();
        QDir().mkpath(folder);
        write(paths, how, folder);
        return;
    }
    const QString before = Settings::folder(Option::exportPdfFolder, PlatformPaths::documentsDirectory());
    if (paths.size() > 1) {
        chooseFolder(this, tr("Where to"), before, [this, paths, how](const QString& folder) {
            Settings::set(Option::exportPdfFolder, folder);
            write(paths, how, folder);
        });
        return;
    }
    auto* dialog = new QFileDialog(nullptr, tr("Export"), before + QLatin1Char('/') + PlaceNames::toFile(nameOf(paths.first())) + suffix,
                                   suffix == QLatin1String(".pdf") ? tr("PDF (*.pdf)") : tr("Notebook in one file (*.snbx)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setDefaultSuffix(suffix.mid(1));
    connect(dialog, &QFileDialog::accepted, this, [this, dialog, paths, how] {
        if (const QString file = dialog->selectedFiles().value(0); !file.isEmpty()) {
            Settings::set(Option::exportPdfFolder, parentOf(file));
            write(paths, how, file);
        }
    });
    dialog->open();
}

void Shelf::write(const QStringList& paths, const QVariantMap& how, const QString& output,
                  std::shared_ptr<QTemporaryDir> staging)
{
    const bool pdf = how.value(QStringLiteral("kind")) == QLatin1String("pdf");
    m_stopExport = std::make_shared<std::atomic_bool>(false);
    const int work = m_talk->beginWork(tr("Exporting %1").arg(named(paths)), [stop = m_stopExport] { *stop = true; });
    // Not more often than one can see
    const auto onPart = [this, work, last = std::make_shared<double>(-1.0)](double part) {
        if (part - *last >= 0.01) {
            *last = part;
            QMetaObject::invokeMethod(this, [this, work, part] { m_talk->setWork(work, part); }, Qt::QueuedConnection);
        }
    };
    BatchOps::ExportPdfOptions asPdf;
    asPdf.outputPath = output;
    asPdf.overwrite = paths.size() == 1;  // the dialog has asked
    asPdf.pageRange = how.value(QStringLiteral("range")).toString();
    asPdf.dpi = qBound(72, Settings::get(Option::exportDpi), 1200);
    asPdf.canvasLayout = PdfExportOptions::CanvasLayout(qBound(0, Settings::get(Option::exportCanvasLayout), 2));
    asPdf.sheetSize = Settings::get(Option::exportSheetSize);
    asPdf.preserveMetadata = Settings::get(Option::exportMetadata);
    asPdf.preserveOutline = Settings::get(Option::exportOutline);
    asPdf.annotationsOnly = Settings::get(Option::exportAnnotationsOnly);
    asPdf.darkModeBackground = Settings::get(Option::exportDarkBackground);
    asPdf.darkenStrokes = Settings::get(Option::exportDarkenStrokes);
    asPdf.skipImageMasking = Settings::get(Option::skipImageMasking);
    asPdf.onPart = onPart;
    BatchOps::ExportSnbxOptions asPackage;
    asPackage.outputPath = output;
    asPackage.overwrite = paths.size() == 1;
    asPackage.includePdf = how.value(QStringLiteral("withPdf"), Settings::get(Option::exportIncludePdf)).toBool();
    asPackage.leaveNotebooks = true;
    asPackage.onPart = onPart;
    inBackground(m_exports, [paths, pdf, asPdf, asPackage, stop = m_stopExport] {
        return pdf ? BatchOps::exportPdfBatch(paths, asPdf, nullptr, stop.get())
                   : BatchOps::exportSnbxBatch(paths, asPackage, nullptr, stop.get());
    }, [this, pdf, staging, work, stop = m_stopExport](const BatchOps::BatchResult& result) {
        m_talk->endWork(work);
        QStringList files, problems;
        for (const BatchOps::FileResult& one : result.results) {
            if (one.status == BatchOps::FileStatus::Success) {
                files += one.outputPath;
            }
            if (!one.message.isEmpty() && !*stop) {
                problems += tr("\"%1\": %2").arg(nameOf(one.inputPath), one.message);
            }
        }
        tellProblems(files.isEmpty() ? tr("Nothing was exported") : tr("Exported, but not everything"), problems);
        PlatformServices& system = PlatformServices::instance();
        const QString mime = pdf ? QStringLiteral("application/pdf") : QStringLiteral("application/octet-stream");
        if (staging && !files.isEmpty() && !*stop) {
            const int saving = m_talk->beginWork(tr("Saving files"));
            system.saveExports(files, mime, [self = QPointer<Shelf>(this), staging, stop, saving, total = int(files.size())](int saved) {
                if (!self || self->m_stopExport != stop) {
                    return;
                }
                self->m_stopExport.reset();
                self->m_talk->endWork(saving);
                if (saved == total) {
                    self->m_talk->say(tr("%n notebook(s) exported", nullptr, saved));
                } else if (saved >= 0) {
                    self->m_talk->tell(saved ? tr("Exported, but not everything") : tr("Nothing was exported"),
                                       tr("Saved %1 of %2 files. Check the destination and available space.").arg(saved).arg(total));
                }
            });
            return;
        }
        if (m_stopExport == stop) {
            m_stopExport.reset();
        }
        if (files.isEmpty() || staging) {
            return;
        }
        if (!hasFiles()) {
            system.share(files, mime, QFileInfo(files.first()).fileName());
            return;
        }
        const QString text = files.size() == 1 ? tr("Exported to \"%1\"").arg(QFileInfo(files.first()).fileName())
                                               : tr("%n notebook(s) exported", nullptr, int(files.size()));
        m_talk->offer(text, tr("Show"), [file = files.first()] { PlatformServices::instance().showInFileManager(file); });
        if (QGuiApplication::applicationState() != Qt::ApplicationActive && system.canNotify()) {
            system.notify(PlatformServices::Notice::Export, tr("Export finished"), text, true);
        }
    });
}
