#pragma once

// ============================================================================
// NotesFolderTests - names, moving, deleting, and finding what is there (beta1, F11)
// ============================================================================
// Run with: speedynote --test-notes-folder (debug-output builds)
//
// The random test does what a user may do, and lets the computer stop at any of the steps:
// what is on the disk then becomes the world that the app is started in again. No notebook may
// be missing, there twice, or without its PDF.
// ============================================================================

#include "DeletedNotebooks.h"
#include "NotebookMover.h"
#include "NotesFolders.h"
#include "PlaceNames.h"
#include "../app/SettingsTests.h"
#include "../core/Document.h"
#include "../core/DocumentManager.h"
#include "../core/NotebookHistory.h"
#include "../core/Page.h"
#include "../layers/VectorLayer.h"
#include "../platform/PlatformServices.h"
#include "../sync/FolderMerge.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QPainter>
#include <QPdfWriter>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QThread>

class NotesFolderTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<void()> fn; };
        const Test tests[] = {
            {"names", names}, {"moving", moving}, {"PDFs go along", pdfs}, {"copies", copies},
            {"deleted ones", deleted}, {"what is there", finding}, {"new notebooks", fresh}, {"an open one moves", openMoves},
            {"after trouble", trouble}, {"marks", marks}, {"left by a sync program", leftovers}, {"two thousand", many}, {"stopped at any point", random},
        };
        const SettingsFile settings;
        if (qEnvironmentVariableIsSet("SN_SHARED")) {
            return shared();
        }
        // By hand: whether the system's own recycle bin takes it
        if (const QString path = qEnvironmentVariable("SN_RECYCLE"); !path.isEmpty()) {
            const bool taken = PlatformServices::instance().recycle(path);
            qDebug().noquote() << path << (taken ? "is in the recycle bin" : "was not taken") << (QFileInfo::exists(path) ? "and still there" : "and gone from here");
            return taken;
        }
        const QString only = qEnvironmentVariable("SN_TEST_PART");
        bool all = true;
        for (const Test& test : tests) {
            if (!only.isEmpty() && only != QLatin1String(test.name)) {
                continue;
            }
            s_ok = true;
            QElapsedTimer time;
            time.start();
            const QTemporaryDir folder;
            s_world = folder.filePath(QStringLiteral("world"));
            QDir().mkpath(s_world);
            DeviceStore::setRoot(s_world + QStringLiteral("/device"));
            DeletedNotebooks::testFolder = s_world + QStringLiteral("/deleted");
            test.fn();
            BundleSteps::before = nullptr;
            NotebookMover::testOtherDisk = false;
            DeletedNotebooks::testFolder.clear();
            DeviceStore::setRoot(QString());
            qDebug().noquote() << (s_ok ? "PASS" : "FAIL") << test.name << time.elapsed() << "ms";
            all = all && s_ok;
        }
        qDebug() << (all ? "All notes folder tests passed" : "SOME NOTES FOLDER TESTS FAILED");
        return all;
    }

private:
    using Problem = NotebookMover::Problem;
    static inline bool s_ok = true;
    static inline QString s_world;

    static bool check(bool ok, const QString& what)
    {
        if (!ok) {
            s_ok = false;
            qDebug().noquote() << "  FAILED:" << what;
        }
        return ok;
    }
    static QString at(const QString& path) { return s_world + QLatin1Char('/') + path; }

    // ----- What to work with -----

    static QByteArray pdfData(const QString& text)
    {
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        QPdfWriter writer(&buffer);
        QPainter painter(&writer);
        painter.drawText(400, 400, text);
        painter.end();
        return buffer.data();
    }
    static bool write(const QString& path, const QByteArray& data)
    {
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    }
    static QByteArray read(const QString& path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    /// A notebook with a stroke. @return its id
    static QString make(const QString& path, const QString& name, const QString& pdf = {}, bool edgeless = false)
    {
        std::unique_ptr<Document> doc = !pdf.isEmpty() ? Document::createForPdf(name, pdf)
            : Document::createNew(name, edgeless ? Document::Mode::Edgeless : Document::Mode::Paged);
        VectorStroke stroke;
        stroke.id = QStringLiteral("stroke of ") + doc->id;
        stroke.baseThickness = 3;
        for (int i = 0; i < 5; ++i) {
            StrokePoint point;
            point.pos = QPointF(100 + 10 * i, 100);
            point.pressure = 0.5;
            stroke.points.append(point);
        }
        stroke.updateBoundingBox();
        if (edgeless) {
            doc->getOrCreateTile(0, 0)->activeLayer()->addStroke(stroke);
            doc->markTileDirty({0, 0});
        } else {
            doc->page(0)->activeLayer()->addStroke(stroke);
            doc->markPageDirty(0);
        }
        QDir().mkpath(QFileInfo(path).path());
        check(doc->saveBundle(path), "made " + path);
        doc->saveView();
        return doc->id;
    }
    /// The same in the format of 1.x, with hardly anything in it
    static void makeOld(const QString& path, const QString& name, const QString& id)
    {
        write(path + QStringLiteral("/document.json"), QJsonDocument(QJsonObject{
            {QStringLiteral("bundle_format_version"), 3}, {QStringLiteral("notebook_id"), id}, {QStringLiteral("name"), name},
            {QStringLiteral("mode"), QStringLiteral("paged")}, {QStringLiteral("page_order"), QJsonArray{QStringLiteral("p")}},
            {QStringLiteral("page_metadata"), QJsonObject{{QStringLiteral("p"), QJsonObject{{QStringLiteral("width"), 800}, {QStringLiteral("height"), 1000}}}}}
        }).toJson());
        write(path + QStringLiteral("/pages/p.json"), QByteArrayLiteral("{\"uuid\": \"p\", \"width\": 800, \"height\": 1000, \"layers\": []}"));
    }

    static QString idOf(const QString& path) { return Document::peekBundleId(path); }
    static QString nameOf(const QString& path)
    {
        NotebookInfo info;
        info.bundlePath = path;
        return NotebookLibrary::describe(info) ? info.name : QString();
    }
    static NotebookMover::Result move(const QString& from, const QString& to, const QString& name = {}, const QSet<QString>& shared = {})
    {
        NotebookMover::Move move;
        move.from = from;
        move.to = to;
        move.name = name;
        move.shared = shared;
        return NotebookMover::move(move);
    }
    static QStringList hiddenIn(const QString& folder)
    {
        QStringList found;
        QDirIterator it(folder, {QStringLiteral(".*.part"), QStringLiteral(".*.old")}, QDir::AllEntries | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            found.append(it.next());
        }
        return found;
    }
    static int jobs() { return int(QDir(DeviceStore::root() + QStringLiteral("/moving")).entryList(QDir::Files).size()); }

    // ----- Tests -----

    static void names()
    {
        using namespace PlaceNames;
        const std::pair<QString, QString> files[] = {
            {QStringLiteral("Physics"), QStringLiteral("Physics")},
            {QStringLiteral("Chapter 1/2: \"Waves\"?"), QStringLiteral("Chapter 1_2_ _Waves__")},
            {QStringLiteral(" .Notes. "), QStringLiteral("Notes")},
            {QStringLiteral("aux"), QStringLiteral("aux_")},
            {QStringLiteral("COM1.old"), QStringLiteral("COM1_.old")},
            {QStringLiteral("Console"), QStringLiteral("Console")},
            {QStringLiteral("..."), QString()},
            {QStringLiteral("数学笔记"), QStringLiteral("数学笔记")},
            {QString::fromUtf8("U\xCC\x88" "bung"), QString::fromUtf8("\xC3\x9C" "bung")},
        };
        for (const auto& [name, file] : files) {
            check(toFile(name) == file, name + " -> " + toFile(name));
            check(file.isEmpty() || shown(name, QStringLiteral("/a/") + file + QStringLiteral(".snb")) == name.trimmed(), name + " is shown as " + shown(name, file + ".snb"));
        }
        const QString longName = QString(300, QChar(0x6570));
        check(toFile(longName).toUtf8().size() <= 180 && !toFile(longName).isEmpty(), "cut");
        check(shown(longName, toFile(longName) + QStringLiteral(".snb")) == longName, "but shown whole");
        QString faces;
        for (int i = 0; i < 100; ++i) faces += QString::fromUtf8("😀");
        check(!toFile(faces).back().isHighSurrogate() && QString::fromUtf8(toFile(faces).toUtf8()) == toFile(faces), "not in the middle of a character");
        check(shown(QStringLiteral("Physics"), QStringLiteral("/a/Physics 2.snb")) == QLatin1String("Physics 2"), "with its number");
        check(shown(QStringLiteral("Physics"), QStringLiteral("/a/Optics.snb")) == QLatin1String("Optics"), "renamed in the file manager");
        check(shown(QStringLiteral("Physics"), QStringLiteral("/a/physics.snb")) == QLatin1String("physics"), "also if only in capitals");
        check(shown(QString(), QStringLiteral("/a/Physics.snb")) == QLatin1String("Physics"), "without a name");

        QDir().mkpath(at(QStringLiteral("n/physics.snb")));
        QDir().mkpath(at(QStringLiteral("n/Physics 2.snb")));
        check(freePath(at(QStringLiteral("n")), QStringLiteral("Physics")) == at(QStringLiteral("n/Physics 3.snb")), "the next number");
        check(freePath(at(QStringLiteral("n")), QStringLiteral("Physics"), QStringLiteral(".snb"), {at(QStringLiteral("n/Physics 3.snb"))}) == at(QStringLiteral("n/Physics 4.snb")), "not one that is spoken for");
        check(existing(at(QStringLiteral("n")), QStringLiteral("PHYSICS.snb")) == QLatin1String("physics.snb"), "whatever the capitals");
    }

    static void moving()
    {
        for (const bool otherDisk : {false, true}) {
            NotebookMover::testOtherDisk = otherDisk;
            const QString folder = at(otherDisk ? QStringLiteral("b/") : QStringLiteral("a/"));
            const QString from = folder + QStringLiteral("Physics.snb");
            const QString id = make(from, QStringLiteral("Physics"));
            NotebookHistory(id, from).replacing({NotebookFile::currentName(from)}, {0, NotebookHistory::Kind::Saved});
            NotebookHistory(id, from).replaced();
            const QByteArray before = read(from + QStringLiteral("/notebook.json"));

            const QString to = folder + QStringLiteral("Science/Physics.snb");
            NotebookMover::Result result = move(from, to);
            check(result.ok() && result.path == to && !QFileInfo::exists(from) && idOf(to) == id, "moved");
            check(read(to + QStringLiteral("/notebook.json")) == before, "and nothing else");
            check(!NotebookHistory(id, to).points().isEmpty(), "with its history");
            check(hiddenIn(s_world).isEmpty() && jobs() == 0, "nothing is left");

            const QString renamed = folder + QStringLiteral("Science/Optics 1_2.snb");
            result = move(to, renamed, QStringLiteral("Optics 1/2"));
            check(result.ok() && nameOf(renamed) == QLatin1String("Optics 1/2"), "renamed");
            const QString capitals = folder + QStringLiteral("Science/OPTICS 1_2.snb");
            result = move(renamed, capitals, QStringLiteral("OPTICS 1/2"));
            check(result.ok() && QDir(folder + QStringLiteral("Science")).entryList(QDir::Dirs | QDir::NoDotAndDotDot) == QStringList{QStringLiteral("OPTICS 1_2.snb")}, "only capitals");

            const QString other = folder + QStringLiteral("Other.snb");
            const QString otherId = make(other, QStringLiteral("Other"));
            check(move(capitals, other).problem == Problem::Exists && idOf(other) == otherId && idOf(capitals) == id, "never over another one");
            check(move(capitals, folder + QStringLiteral("other.SNB")).problem == Problem::Exists, "nor if only capitals differ");
            check(move(folder + QStringLiteral("nothing.snb"), folder + QStringLiteral("x.snb")).problem == Problem::Gone, "nothing there");
            check(jobs() == 0, "failing leaves nothing");
        }
        // The old format stays the old format
        const QString old = at(QStringLiteral("Old.snb"));
        makeOld(old, QStringLiteral("Old"), QStringLiteral("old-id"));
        check(move(old, at(QStringLiteral("New.snb")), QStringLiteral("New")).ok() && nameOf(at(QStringLiteral("New.snb"))) == QLatin1String("New")
                  && NotebookFile::read(at(QStringLiteral("New.snb"))).old, "an old one is only renamed");
#ifndef Q_OS_WIN
        // Where nothing may be written
        const QString locked = at(QStringLiteral("locked"));
        QDir().mkpath(locked);
        QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
        if (!QFileInfo(locked).isWritable()) {  // root may
            check(move(at(QStringLiteral("New.snb")), locked + QStringLiteral("/New.snb")).problem == Problem::NoPermission
                      && idOf(at(QStringLiteral("New.snb"))) == QLatin1String("old-id"), "no permission");
        }
        QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#endif
        // Stopped by the user
        NotebookMover::testOtherDisk = true;
        NotebookMover::Progress progress;
        progress.cancel = true;
        NotebookMover::Move what;
        what.from = at(QStringLiteral("New.snb"));
        what.to = at(QStringLiteral("far/New.snb"));
        check(NotebookMover::move(what, &progress).problem == Problem::Stopped && QFileInfo::exists(what.from) && !QFileInfo::exists(what.to)
                  && hiddenIn(s_world).isEmpty() && jobs() == 0, "stopped");
        // In the middle of a large file, of the notebook or a PDF next to it
        const QString large = what.from + QStringLiteral("/assets/large.bin");
        QDir().mkpath(QFileInfo(large).path());
        write(large, "x");
        check(stopsWithin(large, what), "in the middle of a file");
        QFile::remove(large);
        const QString pdf = at(QStringLiteral("large.pdf"));
        write(pdf, pdfData(QStringLiteral("large")));
        NotebookMover::Move with;
        with.from = at(QStringLiteral("With.snb"));
        make(with.from, QStringLiteral("With"), pdf);
        with.to = at(QStringLiteral("far/With.snb"));
        check(stopsWithin(pdf, with) && QFileInfo::exists(pdf) && !QFileInfo::exists(at(QStringLiteral("far/large.pdf"))), "in the middle of a PDF");
        what.onlyHere = true;
        check(NotebookMover::move(what).problem == Problem::OtherDisk, "only if it is quick");
    }

    /// Makes @p large 100 MB, and presses "Stop" when a few of them are copied.
    static bool stopsWithin(const QString& large, const NotebookMover::Move& what)
    {
        if (!QFile::resize(large, 100 << 20)) {
            return false;
        }
        NotebookMover::Progress progress;
        const std::unique_ptr<QThread> user(QThread::create([&progress] {
            while (progress.doneBytes < (5 << 20) && !progress.cancel) {
                QThread::yieldCurrentThread();
            }
            progress.cancel = true;
        }));
        user->start();
        const Problem problem = NotebookMover::move(what, &progress).problem;
        progress.cancel = true;
        user->wait();
        qDebug().noquote() << "  stopped after" << (progress.doneBytes >> 20) << "of" << (progress.allBytes >> 20) << "MB";
        return problem == Problem::Stopped && progress.doneBytes < progress.allBytes / 2 && QFileInfo::exists(what.from)
            && !QFileInfo::exists(what.to) && hiddenIn(s_world).isEmpty() && jobs() == 0;
    }

    /// The PDF the notebook finds, by the way there from its folder only
    static QString pdfFrom(const QString& bundle)
    {
        const QJsonObject pdf = NotebookFile::read(bundle).json.value(QStringLiteral("pdfs")).toArray().at(0).toObject();
        const QString path = QDir::cleanPath(QDir(bundle).absoluteFilePath(pdf.value(QStringLiteral("relative_path")).toString()));
        return QFileInfo(path).isFile() ? path : QString();
    }

    static void pdfs()
    {
        const QByteArray a = pdfData(QStringLiteral("a"));
        const QByteArray b = pdfData(QStringLiteral("b"));
        for (const bool otherDisk : {false, true}) {
            NotebookMover::testOtherDisk = otherDisk;
            const QString root = at(otherDisk ? QStringLiteral("p/") : QStringLiteral("q/"));
            write(root + QStringLiteral("Skript.pdf"), a);
            write(root + QStringLiteral("elsewhere/Far.pdf"), b);
            const QString one = root + QStringLiteral("One.snb");
            const QString far = root + QStringLiteral("Far.snb");
            make(one, QStringLiteral("One"), root + QStringLiteral("Skript.pdf"));
            make(far, QStringLiteral("Far"), root + QStringLiteral("elsewhere/Far.pdf"));

            check(move(one, root + QStringLiteral("x/One.snb")).ok() && !QFileInfo::exists(root + QStringLiteral("Skript.pdf"))
                      && read(pdfFrom(root + QStringLiteral("x/One.snb"))) == a, "the one next to it goes along");
            check(move(far, root + QStringLiteral("x/y/Far.snb")).ok() && pdfFrom(root + QStringLiteral("x/y/Far.snb")) == root + QStringLiteral("elsewhere/Far.pdf"),
                  "the way to one that stays is right");

            // Another file has that name there
            write(root + QStringLiteral("z/Skript.pdf"), b);
            check(move(root + QStringLiteral("x/One.snb"), root + QStringLiteral("z/One.snb")).ok()
                      && pdfFrom(root + QStringLiteral("z/One.snb")) == root + QStringLiteral("z/Skript 2.pdf")
                      && read(root + QStringLiteral("z/Skript.pdf")) == b && read(root + QStringLiteral("z/Skript 2.pdf")) == a, "a number for it");
            check(Document::loadBundle(root + QStringLiteral("z/One.snb"))->isPdfLoaded(), "and it opens");

            // Two notebooks use it
            const QString two = root + QStringLiteral("z/Two.snb");
            make(two, QStringLiteral("Two"), root + QStringLiteral("z/Skript 2.pdf"));
            check(move(two, root + QStringLiteral("w/Two.snb"), {}, {root + QStringLiteral("z/Skript 2.pdf")}).ok()
                      && read(pdfFrom(root + QStringLiteral("w/Two.snb"))) == a && read(pdfFrom(root + QStringLiteral("z/One.snb"))) == a, "both have it");
            check(move(root + QStringLiteral("z/One.snb"), root + QStringLiteral("w/One.snb")).ok()
                      && QDir(root + QStringLiteral("w")).entryList({QStringLiteral("*.pdf")}).size() == 1
                      && read(pdfFrom(root + QStringLiteral("w/One.snb"))) == a, "the same file is there once");

            // As imported ones are
            write(root + QStringLiteral("embedded/In_a.pdf"), a);
            make(root + QStringLiteral("In.snb"), QStringLiteral("In"), root + QStringLiteral("embedded/In_a.pdf"));
            check(move(root + QStringLiteral("In.snb"), root + QStringLiteral("v/In.snb")).ok()
                      && pdfFrom(root + QStringLiteral("v/In.snb")) == root + QStringLiteral("v/embedded/In_a.pdf")
                      && !QFileInfo::exists(root + QStringLiteral("embedded")), "with the folder it is in");
        }
    }

    static void copies()
    {
        write(at(QStringLiteral("S.pdf")), pdfData(QStringLiteral("s")));
        const QString from = at(QStringLiteral("One.snb"));
        const QString id = make(from, QStringLiteral("One"), at(QStringLiteral("S.pdf")));
        NotebookMover::Result result = NotebookMover::copy(from, at(QStringLiteral("One copy.snb")), QStringLiteral("One copy"));
        check(result.ok() && idOf(result.path) != id && !idOf(result.path).isEmpty() && nameOf(result.path) == QLatin1String("One copy")
                  && pdfFrom(result.path) == at(QStringLiteral("S.pdf")) && idOf(from) == id, "beside it, with the same PDF");
        result = NotebookMover::copy(from, at(QStringLiteral("far/One.snb")), QStringLiteral("One"));
        check(result.ok() && pdfFrom(result.path) == at(QStringLiteral("far/S.pdf")) && QFileInfo::exists(at(QStringLiteral("S.pdf"))), "elsewhere, with a PDF of its own");
        check(Document::loadBundle(result.path)->pageCount() == 1 && jobs() == 0 && hiddenIn(s_world).isEmpty(), "nothing is left");
        check(NotebookMover::copy(from, at(QStringLiteral("far/One.snb")), QStringLiteral("One")).problem == Problem::Exists, "never over another one");
    }

    static NotebookInfo info(const QString& path)
    {
        NotebookInfo book;
        book.bundlePath = path;
        check(NotebookLibrary::describe(book), "is a notebook: " + path);
        return book;
    }

    static void deleted()
    {
        const QString path = at(QStringLiteral("notes/Physics/One.snb"));
        const QString id = make(path, QStringLiteral("One"));
        NotebookInfo book = info(path);
        book.category = QStringLiteral("Lectures");
        book.rating = 4;
        check(DeletedNotebooks::put(book, {}).isEmpty() && !QFileInfo::exists(path), "deleted");
        QList<DeletedNotebooks::Entry> list = DeletedNotebooks::list();
        if (!check(list.size() == 1 && list.first().from == path && list.first().book.documentId == id && list.first().daysLeft(QDateTime::currentDateTime()) == 30, "it is in the list")) {
            return;
        }
        check(list.first().book.category == book.category && list.first().book.rating == book.rating, "keeps its category and rating");
        QDir().rmdir(at(QStringLiteral("notes/Physics")));
        QString to;
        check(DeletedNotebooks::putBack(list.first(), to).isEmpty() && to == path && idOf(path) == id && DeletedNotebooks::list().isEmpty(), "and back, with its folder");
        check(DeletedNotebooks::put(info(path), {}).isEmpty(), "again");
        const QString other = make(path, QStringLiteral("One"));
        check(DeletedNotebooks::putBack(DeletedNotebooks::list().first(), to).isEmpty() && to != path && idOf(to) == id && idOf(path) == other
                  && nameOf(to) == QLatin1String("One 2"), "somebody has the name by now");
        check(DeletedNotebooks::put(info(to), {}).isEmpty() && !DeviceStore::allFolders().isEmpty(), "once more");
        const QDateTime now = QDateTime::currentDateTime();
        check(DeletedNotebooks::removeExpired(now.addDays(29), {}) == 0 && DeletedNotebooks::list().size() == 1, "not before 30 days");
        check(DeletedNotebooks::removeExpired(now.addDays(31), {}) == 1 && DeletedNotebooks::list().isEmpty()
                  && QDir(DeletedNotebooks::folder()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty(), "for good");
        check(DeviceStore::folder(id, to, false, false).isEmpty(), "with what the device kept");
    }

    static NotesFolders::Found find(const QStringList& roots, const QList<NotebookInfo>& known = {}, bool namesOnly = false)
    {
        const std::atomic_bool stop{false};
        return NotesFolders::find(roots, known, namesOnly, stop);
    }
    static QStringList namesOf(const QList<NotesFolders::Folder>& folders)
    {
        QStringList names;
        for (const auto& folder : folders) {
            names.append(QString(folder.depth, QLatin1Char('-')) + folder.name);
        }
        return names;
    }

    static void finding()
    {
        const QString root = at(QStringLiteral("notes"));
        make(root + QStringLiteral("/One.snb"), QStringLiteral("One"));
        const QString twoId = make(root + QStringLiteral("/Physics/Lab 10/Two.snb"), QStringLiteral("Two"));
        makeOld(root + QStringLiteral("/Physics/Lab 9/No ending"), QStringLiteral("No ending"), QStringLiteral("x"));
        makeOld(root + QStringLiteral("/SpeedyNote 1.x copies/One.snb"), QStringLiteral("One"), QStringLiteral("y"));
        QDir().mkpath(root + QStringLiteral("/Empty/Also empty"));
        QDir().mkpath(root + QStringLiteral("/.stversions/One.snb"));
        QDir().mkpath(root + QStringLiteral("/Half.snb"));
        write(root + QStringLiteral("/embedded/One_a.pdf"), "x");
        NotesFolders::Found found = find({root, at(QStringLiteral("not there"))});
        check(namesOf(found.folders) == QStringList({QStringLiteral("notes"), QStringLiteral("-Empty"), QStringLiteral("--Also empty"), QStringLiteral("-Physics"),
                                                     QStringLiteral("--Lab 9"), QStringLiteral("--Lab 10"), QStringLiteral("not there")})
                  && !found.folders.last().there, "the folders: " + namesOf(found.folders).join(QLatin1Char(' ')));
        check(found.books.size() == 3, "the notebooks: " + QString::number(found.books.size()));

        QList<NotebookInfo> known = found.books;
        known.first().lastAccessed = QDateTime::currentDateTime();
        found = find({root}, known);
        check(found.books.isEmpty() && found.gone.isEmpty() && found.moved.isEmpty() && found.away.isEmpty(), "nothing new");

        // Somebody else moves one, renames a folder, deletes one
        QDir().rename(root + QStringLiteral("/Physics/Lab 10/Two.snb"), root + QStringLiteral("/Zwei.snb"));
        QDir(root + QStringLiteral("/One.snb")).removeRecursively();
        for (const bool namesOnly : {true, false}) {
            found = find({root}, known, namesOnly);
            check(found.moved.value(root + QStringLiteral("/Physics/Lab 10/Two.snb")) == root + QStringLiteral("/Zwei.snb")
                      && found.gone == QStringList{root + QStringLiteral("/One.snb")} && found.books.size() == 1
                      && found.books.first().documentId == twoId && found.books.first().name == QLatin1String("Zwei"), "moved and deleted by others");
        }
        // The stick is pulled out
        QDir().rename(root, at(QStringLiteral("gone")));
        found = find({root}, known);
        check(found.gone.isEmpty() && found.away.size() == 3 && !found.folders.first().there, "the whole folder is gone: nothing is forgotten");
    }

    static void fresh()
    {
        const QString root = at(QStringLiteral("notes"));
        QDir().mkpath(root + QStringLiteral("/Physics"));
        NotesFolders::setRoots({root});
        QString folder = root;
        write(at(QStringLiteral("Downloads/S.pdf")), pdfData(QStringLiteral("s")));
        {
            DocumentManager manager;
            manager.setNewPlace([&folder] { return folder; });
            Document* first = manager.createDocument();
            const QString untitled = DocumentManager::tr("Untitled");  // Windows may speak Chinese
            check(first->name == untitled && !manager.saveAll() && QDir(root).entryList({QStringLiteral("*.snb")}).isEmpty(), "nothing before the first change");
            draw(*first);
            check(manager.saveAll() == 1 && manager.documentPath(first) == root + QLatin1Char('/') + untitled + QStringLiteral(".snb") && !manager.isUnnamed(first), "then it is in the folder");
            folder = root + QStringLiteral("/Physics");
            Document* second = manager.createDocument();
            manager.setName(second, QStringLiteral("Waves: 1/2"));
            draw(*second);
            manager.saveAll();
            check(manager.documentPath(second) == root + QStringLiteral("/Physics/Waves_ 1_2.snb"), "in the folder that is open");
            folder = root;
            Document* third = manager.createDocument();
            check(third->name == untitled + QStringLiteral(" 2"), "the next number");
            draw(*third);
            manager.saveAll();
            const QString path = manager.documentPath(third);
            third->page(0)->activeLayer()->strokes().clear();
            third->markPageDirty(0);
            manager.saveAll();
            manager.closeDocument(third);
            check(!QFileInfo::exists(path) && !NotebookLibrary::instance()->find(path), "an empty one leaves nothing");
            manager.closeDocument(first);
            check(QFileInfo::exists(root + QLatin1Char('/') + untitled + QStringLiteral(".snb")), "one with something stays");

            // A PDF
            const QString pdf = at(QStringLiteral("Downloads/S.pdf"));
            Document* read = manager.loadDocument(pdf);
            manager.closeDocument(read);
            check(QDir(root).entryList({QStringLiteral("S*")}).isEmpty(), "reading one leaves nothing");
            Document* notes = manager.loadDocument(pdf);
            draw(*notes);
            manager.saveAll();
            manager.finishCopying();
            manager.saveAll();
            check(notes->pdfPath() == root + QStringLiteral("/S.pdf") && notes->isPdfLoaded(), "a copy is next to it");
            check(pdfFrom(root + QStringLiteral("/S.snb")) == root + QStringLiteral("/S.pdf"), QStringLiteral("and the notebook knows: ") + pdfFrom(root + QStringLiteral("/S.snb")));
            check(DocumentManager::notebookOf(pdf) == root + QStringLiteral("/S.snb"), "and it is found again");
            Document* closed = manager.loadDocument(pdf);
            draw(*closed);
            manager.saveAll();
            manager.closeDocument(closed);  // before it is copied, maybe
        }
        check(read(pdfFrom(root + QStringLiteral("/S 2.snb"))) == read(at(QStringLiteral("Downloads/S.pdf"))), "also if it is closed at once");
        for (const NotebookInfo& book : NotebookLibrary::instance()->recentNotebooks()) {
            if (book.bundlePath.startsWith(s_world)) {
                NotebookLibrary::instance()->removeFromRecent(book.bundlePath);
            }
        }
        NotesFolders::setRoots({});
        NotesFolders::instance().finish();
    }

    static void draw(Document& doc)
    {
        VectorStroke stroke;
        stroke.id = NewId::make();
        stroke.baseThickness = 3;
        for (int i = 0; i < 4; ++i) {
            StrokePoint point;
            point.pos = QPointF(50 + 10 * i, 60);
            point.pressure = 0.5;
            stroke.points.append(point);
        }
        stroke.updateBoundingBox();
        doc.page(0)->activeLayer()->addStroke(stroke);
        doc.markPageDirty(0);
    }

    static void openMoves()
    {
        write(at(QStringLiteral("notes/S.pdf")), pdfData(QStringLiteral("s")));
        const QString from = at(QStringLiteral("notes/One.snb"));
        const QString id = make(from, QStringLiteral("One"), at(QStringLiteral("notes/S.pdf")));
        DocumentManager manager;
        Document* doc = manager.loadDocument(from);
        draw(*doc);
        const QString to = at(QStringLiteral("notes/x/One.snb"));
        NotebookMover::Move what;
        what.from = from;
        what.to = to;
        what.open = true;
        what.onlyHere = true;
        check(manager.aboutToMove(doc), "saved");
        const NotebookMover::Result result = NotebookMover::move(what);
        check(result.ok(), "moved");
        manager.moved(doc, to, result.pdfs);
        check(manager.documentPath(doc) == to && doc->isPdfLoaded() && doc->pdfPath() == at(QStringLiteral("notes/x/S.pdf")), "the open one knows");
        draw(*doc);
        check(manager.saveDocument(doc) && doc->changedElsewhere() == 0 && !QFileInfo::exists(from), "and goes on there");
        manager.closeDocument(doc);
        const auto again = Document::loadBundle(to);
        check(again && again->id == id && again->page(0)->activeLayer()->strokes().size() == 3 && again->isPdfLoaded(), "with everything");
        NotebookLibrary::instance()->removeFromRecent(from);
        NotebookLibrary::instance()->removeFromRecent(to);
    }

    static void marks()
    {
        const QString path = at(QStringLiteral("One.snb"));
        make(path, QStringLiteral("One"));
        check(Document::setMarks(path, {1, 5}) && info(path).marks == QList<int>({1, 5}) && !info(path).isStarred, "in the notebook");
        const QJsonObject json = NotebookFile::read(path).json;
        check(QJsonDocument(json.value(QStringLiteral("changed")).toArray()).toJson().contains("marks"), "with a note for merging");
        auto doc = Document::loadBundle(path);
        check(doc->marks == QList<int>({1, 5}), "opened");
        doc->marks = {3};
        doc->markModified();
        check(doc->saveBundle(path) && info(path).marks == QList<int>{3} && info(path).isStarred, "the star is the third");
        makeOld(at(QStringLiteral("Old.snb")), QStringLiteral("Old"), QStringLiteral("o"));
        const QByteArray before = read(at(QStringLiteral("Old.snb/document.json")));
        check(!Document::setMarks(at(QStringLiteral("Old.snb")), {1}) && read(at(QStringLiteral("Old.snb/document.json"))) == before, "an old one isn't touched");
        NotebookInfo old = info(at(QStringLiteral("Old.snb")));
        old.marks = {1, 3};
        old.marksHere = true;
        check(NotebookLibrary::describe(old) && old.marks == QList<int>({1, 3}) && old.isStarred, "the list keeps them");
    }

    static void many()
    {
        const QString root = at(QStringLiteral("notes"));
        constexpr int kMany = 2000;
        const QString one = at(QStringLiteral("template.snb"));
        make(one, QStringLiteral("x"));
        QFile file(one + QStringLiteral("/notebook.json"));
        check(file.open(QIODevice::ReadOnly), "read");
        QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
        for (int i = 0; i < kMany; ++i) {
            json[QStringLiteral("id")] = NewId::make();
            json[QStringLiteral("name")] = QStringLiteral("Notebook %1").arg(i);
            const QString path = root + QStringLiteral("/Folder %1/Notebook %2.snb").arg(i % 60).arg(i);
            write(path + QStringLiteral("/notebook.json"), QJsonDocument(json).toJson());
            QDir().mkpath(path + QStringLiteral("/pages"));
        }
        QElapsedTimer time;
        time.start();
        NotesFolders::Found found = find({root});
        const qint64 first = time.restart();
        check(found.books.size() == kMany && found.folders.size() == 61, "all of them");
        const QList<NotebookInfo> known = found.books;
        found = find({root}, known);
        const qint64 again = time.restart();
        check(found.books.isEmpty(), "none has changed");
        found = find({root}, known, true);
        const qint64 namesOnly = time.restart();
        qDebug().noquote() << "  2000 notebooks: read" << first << "ms, looked at" << again << "ms, names" << namesOnly << "ms";
    }

    // ----- Stopped at any point -----

    struct Book {
        QByteArray pages;   ///< What is on its pages
        QByteArray pdf;
    };

    static QByteArray pagesOf(const QString& bundle)
    {
        QCryptographicHash hash(QCryptographicHash::Sha1);
        const QFileInfoList files = QDir(bundle + QStringLiteral("/pages")).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        for (const QFileInfo& file : files) {
            hash.addData(read(file.filePath()));
        }
        return hash.result();
    }

    static bool copyWorld(const QString& to)
    {
        QDirIterator it(s_world, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        QDir(to).removeRecursively();
        QDir().mkpath(to);
        while (it.hasNext()) {
            const QString path = it.next();
            if (path.endsWith(QLatin1String(".lock"))) {
                continue;  // this program is alive, so these would count
            }
            const QString target = to + path.mid(s_world.size());
            QDir().mkpath(it.fileInfo().isDir() ? target : QFileInfo(target).path());
            if (it.fileInfo().isFile() && !QFile::copy(path, target)) {
                QFile half(target);  // being written, and Windows lets nobody else read it
                if (!half.open(QIODevice::WriteOnly)) {
                    return false;
                }
            }
        }
        return true;
    }

    static QList<NotebookInfo> everywhere()
    {
        QList<NotebookInfo> books = find({at(QStringLiteral("a")), at(QStringLiteral("b"))}).books;
        const QList<DeletedNotebooks::Entry> gone = DeletedNotebooks::list();
        for (const DeletedNotebooks::Entry& entry : gone) {
            books.append(entry.book);
        }
        return books;
    }

    static void random()
    {
        const quint32 seed = qEnvironmentVariableIsSet("SN_SEED") ? quint32(qEnvironmentVariableIntValue("SN_SEED")) : QRandomGenerator::global()->generate();
        const int rounds = qEnvironmentVariableIsSet("SN_ROUNDS") ? qEnvironmentVariableIntValue("SN_ROUNDS") : 400;
        QRandomGenerator any(seed);
        QHash<QString, Book> books;  // by id
        const QStringList folders{at(QStringLiteral("a")), at(QStringLiteral("a/Physics")), at(QStringLiteral("a/Physics/Lab")), at(QStringLiteral("b")), at(QStringLiteral("b/Home"))};
        const QStringList names{QStringLiteral("One"), QStringLiteral("one"), QStringLiteral("Two"), QStringLiteral("Drei: 3/4"), QStringLiteral("四"), QStringLiteral("CON")};
        const QByteArray pdfs[] = {pdfData(QStringLiteral("a")), pdfData(QStringLiteral("b")), pdfData(QStringLiteral("c"))};
        const auto pick = [&any](const auto& list) { return list[any.bounded(int(std::size(list)))]; };
        const auto free = [&](const QString& folder, const QString& name) { return PlaceNames::freePath(folder, name); };
        const auto one = [&](const QString& folder) {
            Book book;
            QString pdf;
            if (any.bounded(3) > 0) {
                book.pdf = pick(pdfs);
                // Next to it, in "embedded", or far away; with the same few names
                pdf = pick(QStringList{folder, folder + QStringLiteral("/embedded"), at(QStringLiteral("far"))}) + QLatin1Char('/')
                    + pick(QStringList{QStringLiteral("S.pdf"), QStringLiteral("T.pdf")});
                if (QFileInfo::exists(pdf)) {
                    book.pdf = read(pdf);
                } else {
                    write(pdf, book.pdf);
                }
            }
            const QString name = pick(names);
            const QString path = free(folder, name);
            const QString id = make(path, name, pdf);
            book.pages = pagesOf(path);
            books.insert(id, book);
        };
        for (int i = 0; i < 8; ++i) {
            one(pick(folders));
        }

        int stopped = 0, steps = 0;
        QHash<QString, int> done;
        for (int round = 0; round < rounds && s_ok; ++round) {
            const QList<NotebookInfo> all = everywhere();
            QList<NotebookInfo> visible;
            for (const NotebookInfo& book : all) {
                if (!book.bundlePath.startsWith(DeletedNotebooks::folder())) {
                    visible.append(book);
                }
            }
            const QString snapshot = s_world + QStringLiteral("-stopped");
            const int stopAt = any.bounded(4) == 0 ? -1 : any.bounded(14);
            int step = 0;
            bool taken = false;
            const auto before = [&](const QString&) {
                if (step++ == stopAt) {
                    taken = copyWorld(snapshot);
                }
                return true;
            };
            NotebookMover::testOtherDisk = any.bounded(2) == 0;
            const int what = any.bounded(10);
            const NotebookInfo book = visible.isEmpty() ? NotebookInfo() : pick(visible);
            QList<NotebookInfo> others = all;
            others.removeIf([&](const NotebookInfo& other) { return other.bundlePath == book.bundlePath; });
            const QSet<QString> shared = DeletedNotebooks::pdfsOf(others);
            QString did;
            QString goes;   // for good, so it may be there or not
            if (visible.size() < 4 || (what == 0 && visible.size() < 14)) {
                one(pick(folders));  // not a thing to stop
                did = QStringLiteral("new");
            } else {
                BundleSteps::before = before;
                NotebookMover::Result result;
                if (what <= 4) {
                    did = QStringLiteral("move");
                    result = move(book.bundlePath, free(pick(folders), book.name), {}, shared);
                } else if (what == 5) {
                    did = QStringLiteral("rename");
                    const QString name = pick(names);
                    result = move(book.bundlePath, free(QFileInfo(book.bundlePath).path(), name), name, shared);
                } else if (what == 6) {
                    did = QStringLiteral("copy");
                    result = NotebookMover::copy(book.bundlePath, free(pick(folders), book.name), book.name);
                } else if (what == 7) {
                    did = QStringLiteral("delete");
                    const QString problem = DeletedNotebooks::put(book, shared);
                    check(problem.isEmpty(), "deleted: " + problem);
                } else if (what == 8 && all.size() > visible.size()) {
                    did = QStringLiteral("put back");
                    QString to;
                    const QString problem = DeletedNotebooks::putBack(pick(DeletedNotebooks::list()), to);
                    check(problem.isEmpty(), "put back: " + problem);
                } else if (what == 9 && all.size() > visible.size()) {
                    did = QStringLiteral("for good");
                    const NotebookInfo gone = pick(DeletedNotebooks::list()).book;
                    goes = gone.documentId;
                    check(DeletedNotebooks::remove(gone.bundlePath, goes, visible), "for good");
                }
                BundleSteps::before = nullptr;
                check(result.ok(), did + ": " + NotebookMover::text(result.problem));
            }
            if (taken) {
                ++stopped;
                QDir(s_world).removeRecursively();
                check(QDir().rename(snapshot, s_world), "the world as it was then");
                NotebookMover::testOtherDisk = false;
                NotebookMover::recover();
                check(jobs() == 0, "recovered");
            }
            ++done[did];
            steps += step;

            // ----- What is there now -----
            const QList<NotebookInfo> now = everywhere();
            QHash<QString, int> counted;
            for (const NotebookInfo& book : now) {
                ++counted[book.documentId];
                if (!books.contains(book.documentId)) {  // the copy
                    if (!check(did == QLatin1String("copy"), "a notebook out of nowhere: " + book.bundlePath)) {
                        continue;
                    }
                    Book copy;
                    copy.pages = pagesOf(book.bundlePath);
                    for (const Book& other : std::as_const(books)) {
                        if (other.pages == copy.pages) {
                            copy.pdf = other.pdf;
                        }
                    }
                    books.insert(book.documentId, copy);
                }
                const Book& should = books[book.documentId];
                check(pagesOf(book.bundlePath) == should.pages, "its pages: " + book.bundlePath);
                if (!should.pdf.isEmpty()) {
                    check(read(pdfFrom(book.bundlePath)) == should.pdf, "its PDF: " + book.bundlePath);
                    const QJsonObject paths = DeviceStore::view(book.documentId, book.bundlePath).value(QStringLiteral("pdf_paths")).toObject();
                    check(paths.isEmpty() || read(paths.begin().value().toString()) == should.pdf, "where the device says it is: " + book.bundlePath);
                }
            }
            if (!goes.isEmpty() && !counted.contains(goes)) {
                books.remove(goes);
            }
            for (auto it = books.cbegin(); it != books.cend(); ++it) {
                check(counted.value(it.key()) == 1, QStringLiteral("there %1 times").arg(counted.value(it.key())));
            }
            check(hiddenIn(at(QStringLiteral("a"))).isEmpty() && hiddenIn(at(QStringLiteral("b"))).isEmpty(), "nothing hidden is left");
            if (!s_ok) {
                qDebug().noquote() << "  in round" << round << did << "stopped at" << (taken ? stopAt : -1) << book.bundlePath;
            }
        }
        QStringList counts;
        for (auto it = done.cbegin(); it != done.cend(); ++it) {
            counts << it.key() + QLatin1Char(' ') + QString::number(it.value());
        }
        counts.sort();
        qDebug().noquote() << "  seed" << seed << "-" << stopped << "stops in" << steps << "steps:" << counts.join(QStringLiteral(", "));
        check(stopped * 10 > rounds, "it was stopped often enough");
    }

    // ----- What a sync program leaves of whole notebooks -----

    static QStringList together(const QString& folder, bool join = false, QList<QStringList>* twice = nullptr)
    {
        QStringList said;
        const QList<QStringList> left = FolderMerge::run({folder}, {false, join}, [&said](const SyncResult& result) {
            if (result.state != SyncResult::State::Nothing) {
                said += QFileInfo(result.path).fileName() + QStringLiteral(": ") + (result.state == SyncResult::State::Done ? result.message : QStringLiteral("?"));
            }
            return true;
        });
        if (twice) {
            *twice = left;
        }
        return said;
    }
    static QString pageFile(const QString& notebook, int index = 0)
    {
        const QJsonArray pages = NotebookFile::read(notebook).json.value(QLatin1String("pages")).toArray();
        return QStringLiteral("/pages/") + pages.at(index).toObject().value(QLatin1String("id")).toString();
    }
    static QSet<QString> strokesOf(const QString& notebook)
    {
        QSet<QString> ids;
        const std::unique_ptr<Document> doc = Document::loadBundle(notebook);
        if (!check(doc != nullptr, "opens: " + notebook)) {
            return ids;
        }
        const auto take = [&ids](Page* page) {
            for (int layer = 0; page && layer < page->layerCount(); ++layer) {
                for (const VectorStroke& stroke : page->layer(layer)->strokes()) {
                    ids.insert(stroke.id);
                }
            }
        };
        for (int i = 0; !doc->isEdgeless() && i < doc->pageCount(); ++i) {
            check(doc->pageReadable(i) == Document::Readable::Yes || doc->page(i), "a page: " + notebook);
            take(doc->page(i));
        }
        const auto tiles = doc->isEdgeless() ? doc->allKnownTileCoords() : QVector<Document::TileCoord>();
        for (const Document::TileCoord& tile : tiles) {
            take(doc->getTile(tile.first, tile.second));
        }
        return ids;
    }
    static void draw(const QString& notebook, const QString& id, bool newPage)
    {
        const std::unique_ptr<Document> doc = Document::loadBundle(notebook);
        VectorStroke stroke = line();
        stroke.id = id;
        if (doc->isEdgeless()) {
            doc->getOrCreateTile(0, 0)->activeLayer()->addStroke(stroke);
            doc->markTileDirty({0, 0});
        } else {
            if (newPage) {
                doc->addPage();
            }
            doc->page(doc->pageCount() - 1)->activeLayer()->addStroke(stroke);
            doc->markPageDirty(doc->pageCount() - 1);
        }
        check(doc->saveBundle(notebook), "drawn");
    }

    static QString hiddenAt(const QString& path, const char* end)
    {
        return QFileInfo(path).path() + QStringLiteral("/.") + QFileInfo(path).fileName() + QLatin1String(end);
    }
    static void job(const QString& id, const QString& from, const QString& to, const QString& pdf = {}, const QString& pdfTo = {})
    {
        QJsonArray pdfs;
        if (!pdf.isEmpty()) {
            pdfs.append(QJsonObject{{QStringLiteral("from"), pdf}, {QStringLiteral("to"), pdfTo}, {QStringLiteral("stays"), false}});
        }
        write(DeviceStore::root() + QStringLiteral("/moving/test.json"),
              QJsonDocument(QJsonObject{{QStringLiteral("copy"), false}, {QStringLiteral("id"), id}, {QStringLiteral("from"), from},
                                        {QStringLiteral("to"), to}, {QStringLiteral("pdfs"), pdfs}}).toJson());
    }

    /// What a power cut, a full disk or another program may leave behind
    static void trouble()
    {
        check(!PlaceNames::isSamePath(at(QStringLiteral("no/A.snb")), at(QStringLiteral("no/B.snb"))), "two that are gone are not the same");
        check(PlaceNames::isSamePath(at(QStringLiteral("no/A.snb")), at(QStringLiteral("no/../no/A.snb"))), "one that is gone is itself");

        // The original is half deleted, but the disk has forgotten the new name of the copy
        const QString from = at(QStringLiteral("a/Physics.snb")), to = at(QStringLiteral("b/Physics.snb"));
        const QString id = make(from, QStringLiteral("Physics"));
        const QSet<QString> strokes = strokesOf(from);
        QDir().mkpath(at(QStringLiteral("b")));
        check(BundleSave::copyFolder(from, hiddenAt(to, ".part")) && QDir().rename(from, hiddenAt(from, ".old")), "made");
        QFile::remove(hiddenAt(from, ".old") + QStringLiteral("/notebook.json"));
        job(id, from, to);
        NotebookMover::recover();
        check(idOf(to) == id && strokesOf(to) == strokes && !QFileInfo::exists(from) && hiddenIn(s_world).isEmpty() && jobs() == 0,
              "the whole one is kept");

        // The copy isn't whole
        check(BundleSave::copyFolder(to, hiddenAt(from, ".part")) && QDir().rename(to, hiddenAt(to, ".old")), "made again");
        QFile::remove(hiddenAt(from, ".part") + QStringLiteral("/notebook.json"));
        job(id, to, from);
        NotebookMover::recover();
        check(idOf(to) == id && strokesOf(to) == strokes && !QFileInfo::exists(from) && hiddenIn(s_world).isEmpty() && jobs() == 0,
              "then the original is");

        // Neither the new name nor the old one can be had for a moment
        int step = 0;
        NotebookMover::testOtherDisk = true;
        BundleSteps::before = [&](const QString& path) { return !(path == from || (path == to && ++step > 0)); };
        const NotebookMover::Result result = move(to, from);
        BundleSteps::before = nullptr;
        check(!result.ok() && jobs() == 1, "it is written down that it isn't there");
        NotebookMover::recover();
        check(idOf(to) == id && strokesOf(to) == strokes && hiddenIn(s_world).isEmpty() && jobs() == 0, "the next start brings it back");

        // A sync program writes into it while it is copied
        const QString file = to + pageFile(to) + QStringLiteral(".json");
        bool wrote = false;
        BundleSteps::before = [&](const QString& path) {
            if (path == hiddenAt(to, ".old") && !std::exchange(wrote, true)) {
                write(file, read(file) + "\n");
            }
            return true;
        };
        check(move(to, from).problem == Problem::Busy && wrote && read(file).endsWith("\n") && !QFileInfo::exists(from), "nothing of that is lost");
        BundleSteps::before = nullptr;
        NotebookMover::testOtherDisk = false;

        // Another program had the PDF open, so the old one stayed. The user has written into it since.
        const QString pdf = at(QStringLiteral("a/S.pdf")), pdfTo = at(QStringLiteral("b/S.pdf"));
        write(pdf, pdfData(QStringLiteral("with notes")));
        write(pdfTo, pdfData(QStringLiteral("without")));
        job(id, from, to, pdf, pdfTo);
        NotebookMover::recover();
        check(QFileInfo::exists(pdf) && QFileInfo::exists(pdfTo) && jobs() == 0, "a PDF that was changed isn't deleted");
        write(pdf, read(pdfTo));
        job(id, from, to, pdf, pdfTo);
        NotebookMover::recover();
        check(!QFileInfo::exists(pdf) && QFileInfo::exists(pdfTo) && jobs() == 0, "one that is the same is");
        // Or it has another name by now
        write(pdf, read(pdfTo));
        job(id, from, at(QStringLiteral("b/Before.snb")), pdf, pdfTo);
        NotebookMover::recover();
        check(QFileInfo::exists(pdfTo) && idOf(to) == id && jobs() == 0, "the PDF of a notebook that was renamed since stays");

        // Two deleted ones that share a PDF in the app's own storage
        const QString own = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/pdfs/shared of the tests.pdf");
        write(own, pdfData(QStringLiteral("shared")));
        for (const char* name : {"One", "Two"}) {
            const QString path = at(QStringLiteral("notes/%1.snb").arg(QLatin1String(name)));
            make(path, QLatin1String(name), own);
            check(DeletedNotebooks::put(info(path), {own}).isEmpty(), "deleted");
            QThread::msleep(20);
        }
        const QList<DeletedNotebooks::Entry> list = DeletedNotebooks::list();
        QFile details(QFileInfo(list.last().book.bundlePath).path() + QStringLiteral("/info.json"));
        details.open(QIODevice::ReadOnly);
        QJsonObject json = QJsonDocument::fromJson(details.readAll()).object();
        details.close();
        json[QStringLiteral("since")] = QDateTime::currentDateTime().addDays(-31).toString(Qt::ISODate);
        write(details.fileName(), QJsonDocument(json).toJson());
        check(DeletedNotebooks::removeExpired(QDateTime::currentDateTime(), {}) == 1 && DeletedNotebooks::list().size() == 1
                  && QFileInfo::exists(own), "the PDF of the other one stays");
        check(DeletedNotebooks::removeExpired(QDateTime::currentDateTime().addDays(31), {}) == 1 && !QFileInfo::exists(own), "and goes with it");
    }

    static void leftovers()
    {
        const QString conflict = QStringLiteral(".sync-conflict-20270103-140311-ABCDEFG.json");
        const QString folder = at(QStringLiteral("notes"));
        for (const bool canvas : {false, true}) {
            // Both made an "Untitled": the files of the second lie among those of the first
            const QString one = folder + QStringLiteral("/Untitled.snb"), two = at(QStringLiteral("two/Untitled.snb"));
            const QString first = make(one, QStringLiteral("Untitled"), {}, canvas);
            QThread::msleep(5);  // two devices never write with the same stamp, but here it is one
            const QString second = make(two, QStringLiteral("Untitled"), {}, canvas);
            const QStringList files = canvas ? QStringList{QStringLiteral("/tiles/0,0")} : QStringList{pageFile(two)};
            QFile::copy(two + QStringLiteral("/notebook.json"), one + QStringLiteral("/notebook") + conflict);
            for (const QString& file : files) {
                if (canvas) {
                    // The sync program may take either of the two for the right one
                    QFile::rename(one + file + QStringLiteral(".json"), one + file + conflict);
                }
                QFile::copy(two + file + QStringLiteral(".json"), one + file + QStringLiteral(".json"));
            }
            FolderMerge::quietMs = 60000;
            together(folder);
            check(!QFileInfo::exists(folder + QStringLiteral("/Untitled 2.snb")), "nothing while files may still be arriving");
            FolderMerge::quietMs = -1000;
            const QStringList said = together(folder);
            check(said == QStringList(QStringLiteral("Untitled 2.snb: was mixed with Untitled.snb")), "said: " + said.join(QStringLiteral(" | ")));
            check(idOf(one) == first && strokesOf(one) == QSet<QString>{QStringLiteral("stroke of ") + first}, "the first is itself again");
            check(idOf(folder + QStringLiteral("/Untitled 2.snb")) == second
                      && strokesOf(folder + QStringLiteral("/Untitled 2.snb")) == QSet<QString>{QStringLiteral("stroke of ") + second}, "and so is the second");
            check(together(folder).isEmpty(), "nothing more to do");
            QDir(folder).removeRecursively();
            QDir(at(QStringLiteral("two"))).removeRecursively();
        }

        // One device renamed it while the other wrote on a new page
        const QString old = folder + QStringLiteral("/Optics.snb"), now = folder + QStringLiteral("/Physics/Optics I.snb");
        const QString id = make(old, QStringLiteral("Optics"));
        QDir().mkpath(QFileInfo(now).path());
        check(BundleSave::copyFolder(old, now), "moved there");
        const QString untouched = pageFile(old);
        draw(old, QStringLiteral("late"), true);
        const QSet<QString> all{QStringLiteral("stroke of ") + id, QStringLiteral("late")};
        QFile::remove(old + untouched + QStringLiteral(".json"));  // the sync program deletes what wasn't changed
        QStringList said = together(folder);
        check(said == QStringList(QStringLiteral("Optics I.snb: a part of it was left in Optics.snb")), "said: " + said.join(QStringLiteral(" | ")));
        check(!QFileInfo::exists(old) && strokesOf(now) == all, "what was written is in the renamed one");

        // The same, but the main file is there only under a conflict name, then not at all
        for (const bool main : {true, false}) {
            const QString late = main ? QStringLiteral("later") : QStringLiteral("latest");
            check(BundleSave::copyFolder(now, old), "back there");
            draw(old, late, main);
            QDir().mkpath(at(QStringLiteral("x")));
            if (main) {
                QFile::rename(old + QStringLiteral("/notebook.json"), old + QStringLiteral("/notebook") + conflict);
            } else {
                QFile::remove(old + QStringLiteral("/notebook.json"));
            }
            said = together(folder);
            check(!QFileInfo::exists(old) && strokesOf(now).contains(late) && idOf(now) == id,
                  (main ? "with a conflict name: " : "without a main file: ") + said.join(QStringLiteral(" | ")));
        }

        // This device has written in both halves, on the same page
        check(BundleSave::copyFolder(now, old), "back there once more");
        draw(old, QStringLiteral("in the old one"), false);
        draw(old, QStringLiteral("in the old one, later"), false);
        draw(now, QStringLiteral("in the new one"), false);
        draw(now, QStringLiteral("in the new one, later"), false);
        draw(now, QStringLiteral("in the new one, even later"), false);
        QFile::remove(old + untouched + QStringLiteral(".json"));
        const QSet<QString> both = strokesOf(now);
        together(folder);
        check(!QFileInfo::exists(old) && strokesOf(now) == both + QSet<QString>{QStringLiteral("in the old one"), QStringLiteral("in the old one, later")},
              "nothing counts as deleted that is only in one of them");
        check(!read(now + QStringLiteral("/notebook.json")).contains("apart:") && !read(now + pageFile(now, 1) + QStringLiteral(".json")).contains("apart:"), "a trick that stays inside");

        // Without any whole one it is a notebook again
        QDir().mkpath(at(QStringLiteral("y")));
        check(QDir().rename(now, old) && QFile::rename(old + QStringLiteral("/notebook.json"), old + QStringLiteral("/notebook") + conflict), "only that");
        together(folder);
        check(idOf(folder + QStringLiteral("/Optics 2.snb")) == id && strokesOf(folder + QStringLiteral("/Optics 2.snb")).size() == 9 && !QFileInfo::exists(old), "a notebook again");

        // Twice and whole: maybe a copy that somebody made
        const QString copy = folder + QStringLiteral("/Backup.snb");
        check(BundleSave::copyFolder(folder + QStringLiteral("/Optics 2.snb"), copy), "a copy");
        draw(copy, QStringLiteral("only in the copy"), true);
        QList<QStringList> twice;
        check(together(folder, false, &twice).isEmpty() && twice.size() == 1 && twice.value(0).size() == 2 && idOf(copy) == id, "stays, and is said");
        said = together(folder, true, &twice);
        check(twice.isEmpty() && QFileInfo::exists(copy) && strokesOf(copy).size() == 10 && !QFileInfo::exists(folder + QStringLiteral("/Optics 2.snb")), "unless it is to be joined: " + said.join(QStringLiteral(" | ")));
        FolderMerge::quietMs = 10 * 60 * 1000;
    }

    // ----- A folder that a sync program shares, with somebody at the other end -----
    //
    // SN_SHARED: the folder. SN_DEVICE: what this device keeps for itself. SN_PHASE: "use" for
    // SN_SECONDS as SN_WHO, writing down in SN_LOG what must be there afterwards. "merge" as
    // "speedynote sync" does. "check": all of SN_LOG (several, with ":") is there.

    static bool shared()
    {
        const QString folder = qEnvironmentVariable("SN_SHARED");
        Document::checkMainFile = false;  // the other device may have written it
        DeviceStore::setRoot(qEnvironmentVariable("SN_DEVICE"));
        DeletedNotebooks::testFolder = qEnvironmentVariable("SN_DEVICE") + QStringLiteral("/deleted");
        const QString phase = qEnvironmentVariable("SN_PHASE");
        std::atomic_bool stop{false};
        const auto books = [&] { return NotesFolders::find({folder}, {}, false, stop).books; };
        if (phase == QLatin1String("merge")) {
            int merged = 0;
            FolderMerge::quietMs = 1500;
            FolderMerge::run({folder}, {false, true}, [&merged](const SyncResult& result) {
                merged += result.state != SyncResult::State::Nothing;
                if (result.state != SyncResult::State::Nothing) {
                    qDebug().noquote() << "  " << result.path.section(QLatin1Char('/'), -2) << result.message << (result.isProblem() ? "NOT MERGED" : "") << result.left;
                }
                return true;
            });
            FolderMerge::quietMs = 10 * 60 * 1000;
            qDebug() << "merged" << merged;
            return true;
        }
        if (phase == QLatin1String("use")) {
            useShared(folder, books);
            return true;
        }
        QHash<QString, QSet<QString>> wanted;
        QSet<QString> gone;
        const QStringList logs = qEnvironmentVariable("SN_LOG").split(QLatin1Char(':'));
        for (const QString& log : logs) {
            const QStringList lines = QString::fromUtf8(read(log)).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            for (const QString& line : lines) {
                QStringList words = line.split(QLatin1Char(' '));
                if (words.value(2) == QLatin1String("stroke")) {
                    words[2] = QStringLiteral("stroke of ") + words[1];
                }
                words[0] == QLatin1String("D") ? void(gone.insert(words[1])) : void(wanted[words[1]].insert(words[2]));
            }
        }
        QHash<QString, QStringList> places;
        QHash<QString, QSet<QString>> there;
        int withoutFile = 0;
        const QList<NotebookInfo> all = books();
        for (const NotebookInfo& book : all) {
            places[book.documentId] += book.bundlePath.mid(folder.size());
            const std::unique_ptr<Document> doc = Document::loadBundle(book.bundlePath);
            for (int i = 0; doc && i < doc->pageCount(); ++i) {
                const Page* page = doc->page(i);
                withoutFile += doc->pageReadable(i) != Document::Readable::Yes;
                for (int layer = 0; page && layer < page->layerCount(); ++layer) {
                    for (const VectorStroke& stroke : page->layer(layer)->strokes()) {
                        there[book.documentId].insert(stroke.id);
                    }
                }
            }
        }
        QSet<QString> anywhere;
        for (const QSet<QString>& ids : std::as_const(there)) {
            anywhere.unite(ids);
        }
        // Deleted while the other one wrote in it, or while two were mixed
        QByteArray bin;
        const QStringList bins = qEnvironmentVariable("SN_BINS").split(QLatin1Char(':'), Qt::SkipEmptyParts);
        for (const QString& folder : bins) {
            for (QDirIterator it(folder, {QStringLiteral("*.json")}, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); it.hasNext();) {
                bin += read(it.next());
            }
        }
        int strokes = 0, lost = 0, twice = 0, inOthers = 0, inBin = 0;
        for (auto it = wanted.cbegin(); it != wanted.cend(); ++it) {
            if (gone.contains(it.key())) {
                continue;
            }
            int missing = 0;
            const QSet<QString> notThere = QSet<QString>(*it) - there.value(it.key());
            for (const QString& id : notThere) {
                if (anywhere.contains(id)) {
                    ++inOthers;
                } else if (bin.contains('"' + id.toUtf8() + '"')) {
                    ++inBin;
                } else {
                    ++missing;
                }
            }
            strokes += int(it->size());
            lost += missing;
            if (missing > 0 || places.value(it.key()).size() > 1) {
                qDebug().noquote() << "  " << it.key() << "strokes" << it->size() << "missing" << missing << "at" << places.value(it.key());
            }
        }
        for (const QStringList& at : std::as_const(places)) {
            twice += at.size() > 1;
        }
        qDebug() << "notebooks" << places.size() << "deleted" << gone.size() << "| strokes" << strokes << "missing" << lost << "in another notebook" << inOthers << "deleted along" << inBin << "| in two places" << twice
                 << "| pages without file" << withoutFile;
        return lost == 0 && twice == 0;
    }

    template <typename Books>
    static void useShared(const QString& folder, Books books)
    {
        const QString who = qEnvironmentVariable("SN_WHO");
        QFile log(qEnvironmentVariable("SN_LOG"));
        log.open(QIODevice::Append);
        const auto note = [&log](const QString& line) { log.write(line.toUtf8() + '\n'); log.flush(); };
        QRandomGenerator any = QRandomGenerator::securelySeeded();
        const QString folders[] = {folder, folder + QStringLiteral("/Physics"), folder + QStringLiteral("/Home")};
        const char* names[] = {"Optics", "Lab", "Waves", "Kitchen"};
        const auto place = [&] { return PlaceNames::freePath(folders[any.bounded(3)], QLatin1String(names[any.bounded(4)])); };
        QHash<QString, int> done;
        int number = 0;
        QElapsedTimer time;
        time.start();
        while (time.elapsed() < qEnvironmentVariableIntValue("SN_SECONDS") * 1000) {
            const QList<NotebookInfo> all = books();
            const int what = any.bounded(20);
            const NotebookInfo book = all.isEmpty() ? NotebookInfo() : all[any.bounded(int(all.size()))];
            if (all.size() < 4 || (what == 0 && all.size() < 10)) {
                const QString path = place();
                const QString id = make(path, QFileInfo(path).completeBaseName());
                note(QStringLiteral("S %1 stroke").arg(id));
                ++done[QStringLiteral("new")];
            } else if (what <= 14) {
                // For some seconds, as somebody does who writes
                std::unique_ptr<Document> doc = Document::loadBundle(book.bundlePath);
                QStringList drawn;
                QString path = book.bundlePath;
                for (int i = 0, most = 2 + any.bounded(12); doc && i < most; ++i) {
                    if (any.bounded(6) == 0) {
                        doc->addPage();
                    }
                    const int index = any.bounded(doc->pageCount());
                    if (Page* page = doc->page(index)) {
                        VectorStroke stroke = page->layerCount() > 0 && !page->layer(0)->strokes().isEmpty() ? page->layer(0)->strokes().constFirst() : line();
                        stroke.id = QStringLiteral("%1-%2-%3").arg(who).arg(QDateTime::currentMSecsSinceEpoch()).arg(++number);
                        page->activeLayer()->addStroke(stroke);
                        doc->markPageDirty(index);
                        drawn += stroke.id;
                    }
                    if (any.bounded(3) == 0 || i == most - 1) {
                        if (!QFileInfo::exists(path)) {
                            // Moved by the other one: the app goes on there
                            const QList<NotebookInfo> now = books();
                            for (const NotebookInfo& other : now) {
                                if (other.documentId == doc->id) {
                                    path = other.bundlePath;
                                    ++done[QStringLiteral("followed")];
                                }
                            }
                        }
                        if (QFileInfo::exists(path) && doc->saveBundle(path)) {
                            for (const QString& id : std::as_const(drawn)) {
                                note(QStringLiteral("S %1 %2").arg(doc->id, id));
                            }
                            drawn.clear();
                            ++done[QStringLiteral("saved")];
                        } else {
                            ++done[QStringLiteral("not saved")];
                        }
                    }
                    QThread::msleep(100 + any.bounded(400));
                }
            } else if (what <= 18) {
                const QString to = what == 18 ? PlaceNames::freePath(QFileInfo(book.bundlePath).path(), QLatin1String(names[any.bounded(4)])) : place();
                ++done[move(book.bundlePath, to).ok() ? QStringLiteral("moved") : QStringLiteral("not moved")];
            } else if (all.size() > 5 && DeletedNotebooks::put(book, {}).isEmpty()) {
                note(QStringLiteral("D ") + book.documentId);
                ++done[QStringLiteral("deleted")];
            }
            QThread::msleep(any.bounded(1500));
        }
        IndexWork::finish();
        qDebug() << who << done;
    }
    static VectorStroke line()
    {
        VectorStroke stroke;
        stroke.baseThickness = 3;
        for (int i = 0; i < 20; ++i) {
            StrokePoint point;
            point.pos = QPointF(100 + 10 * i, 100);
            point.pressure = 0.5;
            stroke.points.append(point);
        }
        stroke.updateBoundingBox();
        return stroke;
    }
};
