#pragma once

// ============================================================================
// SyncTests - merging what sync programs left, on one device
// ============================================================================
// Run with: speedynote --test-sync (debug-output builds)
//
// ServerSyncTests has the other half.
// ============================================================================

#include "ConflictFiles.h"
#include "LocalMerge.h"
#include "MergeTests.h"

#include "../core/DocumentManager.h"

#include <QElapsedTimer>
#include <QLockFile>

class SyncTests : MergeTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; void (*fn)(); };
        const Test tests[] = {
            {"names of conflict files", testNames},
            {"a page and the main file, as Syncthing leaves them", testOne},
            {"several versions, whatever they are called", testSeveral},
            {"both versions are in the history", testBothInHistory},
            {"what can't be read stays", testDamaged},
            {"only looking", testDryRun},
            {"what the app wrote over", testWrittenOver},
            {"a save that was interrupted", testUnfinished},
            {"one at a time", testLock},
            {"notebooks that are left alone", testLeftAlone},
            {"deleted here, changed elsewhere", testDeletedAndChanged},
        };
        int failed = 0;
        for (const Test& t : tests) {
            s_failures = 0;
            t.fn();
            qInfo().noquote() << (s_failures == 0 ? "  PASS" : "  FAIL") << t.name;
            failed += s_failures > 0;
        }
        qInfo().noquote() << QStringLiteral("=== Results: %1 failed ===").arg(failed);
        return failed == 0;
    }

private:
    using State = SyncResult::State;

    static QString pageFile(const Two& two, int index = 0, int device = 0)
    {
        return QStringLiteral("pages/") + NotebookContents::read(two.path(device)).places.value(index) + QStringLiteral(".json");
    }
    /// The file of device 1 next to that of device 0. @p how: what comes before the ".json"
    static QString leave(const Two& two, const QString& file, const QString& how)
    {
        const QString name = file.left(file.lastIndexOf(QLatin1Char('.'))) + how + file.mid(file.lastIndexOf(QLatin1Char('.')));
        write(two.file(0, name), read(two.file(1, file)));
        return two.file(0, name);
    }
    static QMap<QString, QByteArray> allBytes(const QString& folder)
    {
        QMap<QString, QByteArray> data;
        QDirIterator it(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            data.insert(path, read(path));
        }
        return data;
    }
    static SyncResult sync(Two& two, bool dryRun = false)
    {
        return two.copies.on(0, [&] { return LocalMerge::run(two.path(0), dryRun); });
    }

    static void testNames()
    {
        const QString id = QStringLiteral("0b7f1d5e-8a34-4d0e-9a51-0123456789ab");
        const auto is = [](const QString& file, const QString& original) {
            check(ConflictFiles::originalOf(file) == original, file + QStringLiteral(" -> ") + ConflictFiles::originalOf(file));
        };
        const QString page = QStringLiteral("pages/") + id;
        for (const char* more : {".sync-conflict-20270103-140311-ABCDEFG", " (conflicted copy 2027-01-03 140311)",
                                 " (Ann's conflicted copy 2027-01-03)", " (ann v konfliktu 2027-01-03)", "_conflict-20270103-140311",
                                 "_conflict-ann-20270103-140311", "-LAPTOP-7", " 2", " (1)", " (In Konflikt stehende Kopie 2027)",
                                 ".sync-conflict-20270103-140311-ABCDEFG.sync-conflict-20270104-140311-ABCDEFG",
                                 " (conflicted copy 2027-01-03 140311) 2"}) {
            const QString name = QString::fromUtf8(more);
            is(page + name + QStringLiteral(".json"), page + QStringLiteral(".json"));
            is(QStringLiteral("notebook") + name + QStringLiteral(".json"), QStringLiteral("notebook.json"));
            is(QStringLiteral("tiles/-1,22") + name + QStringLiteral(".json"), QStringLiteral("tiles/-1,22.json"));
            is(QStringLiteral("assets/notes/") + id + name + QStringLiteral(".md"), QStringLiteral("assets/notes/") + id + QStringLiteral(".md"));
            is(page + QStringLiteral(".ocr") + name + QStringLiteral(".json"), page + QStringLiteral(".ocr.json"));
        }
        is(QStringLiteral("assets/images/ab12.sync-conflict-20270103-140311-ABCDEFG.png"), QStringLiteral("assets/images/ab12.png"));
        is(QStringLiteral("something/new (conflicted copy 2027-01-03 140311).xyz"), QStringLiteral("something/new.xyz"));
        for (const QString& own : {page + QStringLiteral(".json"), page + QStringLiteral(".ocr.json"), QStringLiteral("notebook.json"),
                                   QStringLiteral("document.json"), QStringLiteral("document (SpeedyNote 1.x, 2027-01-03 14-03-11).json"),
                                   QStringLiteral("tiles/-1,22.json"), QStringLiteral("tiles/1,2.ocr.json"),
                                   QStringLiteral("tiles/1,2.json.unreadable-20270103"), QStringLiteral("pages/1.json"),
                                   QStringLiteral("assets/images/holiday (1).png"), QStringLiteral("pdfs/paper 2.pdf"),
                                   QStringLiteral("assets/notes/") + id + QStringLiteral(".md")}) {
            is(own, QString());
            check(!ConflictFiles::isLeftover(own), own + QStringLiteral(" belongs to the notebook"));
        }
        for (const char* other : {".saving/pages/1.json", ".unsaved/pages/1.json", "pages/.syncthing.1.json.tmp", "pages/~syncthing~1.json.tmp"}) {
            check(ConflictFiles::isLeftover(QLatin1String(other)), QLatin1String(other));
        }
    }

    static void testOne()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(0, [](Document& doc) { draw(doc, "a", 200); doc.addPage(); draw(doc, "page of a", 100, doc.pageCount() - 1); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); doc.addPage(); draw(doc, "page of b", 100, doc.pageCount() - 1); });
        const int pages = int(NotebookContents::read(two.path(0)).places.size());
        const QString conflict = leave(two, pageFile(two), QStringLiteral(".sync-conflict-20270101-120000-ABCDEFG"));
        const QString main = leave(two, QStringLiteral("notebook.json"), QStringLiteral(".sync-conflict-20270101-120000-ABCDEFG"));
        // The new page is no conflict: it just arrives
        const QString theirPage = QStringLiteral("pages/") + NotebookContents::read(two.path(1)).places.last() + QStringLiteral(".json");
        write(two.file(0, theirPage), read(two.file(1, theirPage)));
        const SyncResult result = sync(two);
        check(result.state == State::Done && result.conflictFiles == 2 && result.left.isEmpty(), "two conflict files " + result.message);
        const NotebookContents now = NotebookContents::read(two.path(0));
        check(strokes(now) == QStringList({"a", "b", "page of a", "page of b", "s"}), "all strokes: " + strokes(now).join(", "));
        check(now.places.size() == pages + 1 && now.problems.isEmpty(), "both pages");
        check(!QFile::exists(conflict) && !QFile::exists(main), "the conflict files are gone");
        check(sync(two).state == State::Nothing, "and nothing is left to do");
    }

    static void testSeveral()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); draw(doc, "s1", 100, 1); });
        const QString start = two.path(1) + QStringLiteral(".start");
        BundleSave::copyFolder(two.path(1), start);
        int n = 0;
        for (const char* how : {" (conflicted copy 2027-01-03 140311)", "-LAPTOP", " 2", "_conflict-20270103-140311"}) {
            // Each from another device, made from the same version
            QDir(two.path(1)).removeRecursively();
            BundleSave::copyFolder(start, two.path(1));
            two.change(1, [&](Document& doc) {
                draw(doc, QStringLiteral("n%1").arg(n), 200);
                if (n == 0) draw(doc, "other page", 200, 1);
            });
            leave(two, pageFile(two), QLatin1String(how));
            if (n++ == 0) leave(two, pageFile(two, 1), QLatin1String(how));
        }
        write(two.file(0, pageFile(two).chopped(5) + QStringLiteral(".ocr-LAPTOP.json")), "{}");
        const QString store = two.dir.path() + QStringLiteral("/store0");
        const SyncResult result = sync(two);
        check(result.state == State::Done && result.conflictFiles == 5, QStringLiteral("%1 conflict files").arg(result.conflictFiles));
        const NotebookContents now = NotebookContents::read(two.path(0));
        check(strokes(now) == QStringList({"n0", "n1", "n2", "n3", "other page", "s", "s1"}), "from all of them: " + strokes(now).join(", "));
        check(now.problems.isEmpty() && Merge::Conflicts::of(two.path(0)).isEmpty(), "and none is left, not of the recognized text either");
        two.copies.on(0, [&] { check(Document::loadBundle(two.path(0)) != nullptr, "can be opened"); });
    }

    static void testBothInHistory()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(0, [](Document& doc) { draw(doc, "a", 200); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); });
        const QString page = pageFile(two);
        const QByteArray mine = read(two.file(0, page));
        const QByteArray theirs = read(two.file(1, page));
        leave(two, page, QStringLiteral("-LAPTOP"));
        sync(two);
        const QByteArray merged = read(two.file(0, page));
        two.copies.on(0, [&] {
            using Kind = NotebookHistory::Kind;
            NotebookHistory history(NotebookFile::read(two.path(0)).id(), two.path(0));
            QMap<Kind, NotebookHistory::Point> points;
            for (const NotebookHistory::Point& point : history.points()) points.insert(point.kind, point);
            check(points.contains(Kind::BeforeMerge) && history.at(points[Kind::BeforeMerge].time, page) == mine, "what was here");
            check(points.contains(Kind::OtherCopy) && history.at(points[Kind::OtherCopy].time, page) == theirs, "what the other one had");
            check(history.points().last().kind == Kind::Saved && history.at(history.points().last().time, page) == merged, "and what came of it");
            const qint64 now = NotebookHistory::clock() + 20 * qint64(86400000);
            NotebookHistory::thinOut(DeviceStore::folder(NotebookFile::read(two.path(0)).id(), two.path(0), false) + QStringLiteral("/history"), now);
            check(history.at(points[Kind::OtherCopy].time, page) == theirs && history.points().size() >= 3, "three weeks later as well");
            check(history.restore(points[Kind::OtherCopy].time), "it can be restored");
            check(strokes(NotebookContents::read(two.path(0))) == QStringList({"b", "s"}), "and is what the other one had");
        });
    }

    static void testDamaged()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); });
        two.change(0, [](Document& doc) { draw(doc, "a", 200); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); draw(doc, "b1", 300, 1); });
        const QString good = leave(two, pageFile(two), QStringLiteral("-LAPTOP"));
        const QString cut = leave(two, pageFile(two, 1), QStringLiteral("-LAPTOP"));
        write(cut, read(cut).left(200));
        // Of another notebook, or of nothing at all
        const QString main = two.file(0, QStringLiteral("notebook-LAPTOP.json"));
        write(main, "{\"format\": 4, \"id\": \"another\"}");
        for (int i = 0; i < 2; ++i) {
            const SyncResult result = sync(two);
            check(result.left.size() == 2 && result.isProblem(), "two can't be used: " + result.left.join(", "));
            check(strokes(NotebookContents::read(two.path(0))) == QStringList({"a", "b", "s", "t"}), "the rest is merged");
            check(QFile::exists(cut) && QFile::exists(main) && !QFile::exists(good), "only what was merged is deleted");
        }
        // The other way round: ours is damaged, theirs isn't
        const QString page = pageFile(two, 1);
        write(cut, read(two.file(1, page)));
        write(two.file(0, page), "{\"layers\":[{");
        sync(two);
        check(strokes(NotebookContents::read(two.path(0))) == QStringList({"a", "b", "b1", "s", "t"}), "a good version replaces a damaged one");
    }

    static void testDryRun()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(0, [](Document& doc) { draw(doc, "a", 200); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); });
        leave(two, pageFile(two), QStringLiteral("-LAPTOP"));
        const auto before = allBytes(two.path(0));
        const SyncResult result = sync(two, true);
        check(result.state == State::Done && result.conflictFiles == 1 && result.report.merged == 1, "says what it would do");
        check(allBytes(two.path(0)) == before, "and does nothing");
        check(sync(two).conflictFiles == 1, "then it does");
    }

    static void testWrittenOver()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); });
        const QString page = pageFile(two);
        two.change(0, [&](Document& doc) {
            doc.saveBundle(two.path(0));
            draw(doc, "a", 200);
            // The page of the other device arrives while this one is written on
            write(two.file(0, page), read(two.file(1, page)));
        });
        check(strokes(NotebookContents::read(two.path(0))) == QStringList({"a", "s"}), "the app saves its own version");
        SyncResult result = sync(two);
        check(result.state == State::Done && result.fromHistory == 1, QStringLiteral("%1 versions from the history").arg(result.fromHistory));
        check(strokes(NotebookContents::read(two.path(0))) == QStringList({"a", "b", "s"}), "the other one's is merged");
        result = sync(two);
        check(result.state == State::Nothing, "once");

        // The page is deleted here before the app has noticed
        Two gone([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); });
        gone.change(1, [](Document& doc) { draw(doc, "b", 300, 1); });
        const QString second = pageFile(gone, 1);
        gone.change(0, [&](Document& doc) {
            draw(doc, "u", 200, 1);
            write(gone.file(0, second), read(gone.file(1, second)));
            check(doc.removePage(1), "deleted");
        });
        check(!strokes(NotebookContents::read(gone.path(0))).contains("b"), "gone here");
        sync(gone);
        check(strokes(NotebookContents::read(gone.path(0))) == QStringList({"b", "s", "t"}), "what the other one wrote comes back: "
                  + strokes(NotebookContents::read(gone.path(0))).join(", "));
        check(sync(gone).state == State::Nothing, "once");
    }

    static void testUnfinished()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); });
        leave(two, pageFile(two), QStringLiteral("-LAPTOP"));
#ifdef SPEEDYNOTE_DEBUG
        two.copies.on(0, [&] {
            const std::unique_ptr<Document> doc = Document::loadBundle(two.path(0));
            draw(*doc, "a", 200);
            draw(*doc, "a1", 200, 1);
            // All is written, but not yet in its place
            const QString place = two.path(0) + QStringLiteral("/pages/");
            BundleSteps::before = [&](const QString& file) { return !file.startsWith(place); };
            doc->saveBundle(two.path(0));
            BundleSteps::before = {};
        });
        check(QFileInfo::exists(two.file(0, QStringLiteral(".saving"))), "interrupted");
        check(sync(two, true).state == State::Skipped, "only looking doesn't finish it");
        const SyncResult result = sync(two);
        const NotebookContents now = NotebookContents::read(two.path(0));
        check(result.state == State::Done && strokes(now) == QStringList({"a", "a1", "b", "s", "t"}), "finished, then merged: " + strokes(now).join(", "));
#endif
    }

    static void testLock()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(0, [](Document& doc) { draw(doc, "a", 200); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); });
        const QString conflict = leave(two, pageFile(two), QStringLiteral("-LAPTOP"));
        two.copies.on(0, [&] {
            const QDir locks(DeviceStore::root() + QStringLiteral("/locks"));
            const auto files = [&] { return locks.entryList({QStringLiteral("*.lock")}, QDir::Files); };
            NotebookLock::Held lock = NotebookLock::take(two.path(0));
            check(lock && files().size() == 1, "a file for it");
            const QString file = locks.filePath(files().value(0));
            check(NotebookLock::take(two.path(0) + QStringLiteral("/../device0.snb/")) == lock, "the same one, however the path is written");
            lock.reset();
            check(files().isEmpty(), "gone with it");
            {
                QLockFile other(file);  // as another program would
                check(other.tryLock(0), "locked by somebody else");
                check(!NotebookLock::take(two.path(0)), "not twice");
                QElapsedTimer time;
                time.start();
                check(!NotebookLock::take(two.path(0), 300) && time.elapsed() >= 250, "also after waiting");
                check(LocalMerge::run(two.path(0), false).state == State::InUse && QFile::exists(conflict), "an open notebook is left alone");
            }
            {
                DocumentManager manager;
                Document* const doc = manager.loadDocument(two.path(0));
                check(doc && files().size() == 1, "the app has it while the notebook is open");
                QLockFile other(file);
                check(!other.tryLock(0), "so nobody else can");
                manager.closeDocument(doc);
                IndexWork::finish();
                check(files().isEmpty(), "until it is closed");
            }
            {
                // Opened while sync was at it for long
                DocumentManager manager;
                auto other = std::make_unique<QLockFile>(file);
                check(other->tryLock(0), "sync has it");
                Document* const doc = manager.loadDocument(two.path(0));
                check(doc && !manager.holdsLock(doc), "it opens all the same");
                other.reset();
                draw(*doc, "late", 400);
                doc->markModified();
                check(files().size() == 1 && !QLockFile(file).tryLock(0), "and is locked as soon as sync is done");
                manager.discardChanges(doc);
                manager.closeDocument(doc);
                IndexWork::finish();
            }
            // By a program that crashed: no process has this number
            write(file, "2147483646\nspeedynote\n" + QSysInfo::machineHostName().toUtf8() + "\n" + QSysInfo::machineUniqueId() + "\n"
                            + QSysInfo::bootUniqueId() + "\n");
            check(LocalMerge::run(two.path(0), false).state == State::Done, "a crash doesn't lock it for good");
        });
    }

    static void testLeftAlone()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); });
        const QString conflict = leave(two, pageFile(two), QStringLiteral("-LAPTOP"));
        two.changeFile(0, "notebook.json", [](QJsonObject& json) { json["needs_to_edit"] = QJsonArray{"something new"}; });
        const SyncResult result = sync(two);
        check(result.state == State::Skipped && !result.message.isEmpty() && QFile::exists(conflict), "of a newer version");
        QFile::remove(two.file(0, "notebook.json"));
        write(two.file(0, "document.json"), "{\"notebook_id\": \"x\", \"mode\": \"paged\", \"page_order\": []}");
        check(sync(two).state == State::Skipped && QFile::exists(conflict), "of 1.x");
    }

    static void testDeletedAndChanged()
    {
        // The page is gone here. What the other one drew there comes as a conflict file, without its list.
        {
            Two late([](Document& doc) { draw(doc, "s", 100); doc.addPage(); draw(doc, "t", 100, 1); });
            const QString page = pageFile(late, 1);
            const qsizetype pages = NotebookContents::read(late.path(0)).places.size();
            late.change(1, [](Document& doc) { draw(doc, "b", 300, 1); });
            late.change(0, [](Document& doc) { doc.removePage(1); });
            check(!QFile::exists(late.file(0, page)), "deleted");
            leave(late, page, QStringLiteral(".sync-conflict-20270101-120000-ABCDEFG"));
            const SyncResult result = sync(late);
            const NotebookContents now = NotebookContents::read(late.path(0));
            check(result.state == State::Done && result.report.keptPages == 1 && now.places.size() == pages && now.problems.isEmpty(),
                  "the page is back " + now.problems.join(", "));
            check(strokes(now) == QStringList({"b", "s", "t"}), "with all that was on it: " + strokes(now).join(", "));
            check(sync(late).state == State::Nothing, "and stays");
        }
        // One deletes a page, the other one writes on it earlier, but doesn't know. The sync
        // program sees no conflict: the list is from one, the page from the other.
        for (const bool knows : {false, true}) {
            Two two([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); });
            two.change(1, [&](Document& doc) { draw(doc, "b", 300, 1); });
            const QString page = pageFile(two, 1);
            if (knows) write(two.file(0, page), read(two.file(1, page)));
            two.change(0, [](Document& doc) { doc.removePage(1); });
            check(!QFile::exists(two.file(0, page)), "deleted");
            write(two.file(0, page), read(two.file(1, page)));
            two.copies.on(0, [&] {
                const std::unique_ptr<Document> doc = Document::loadBundle(two.path(0));
                check(doc && doc->recoveredPageCount() == (knows ? 0 : 1),
                      knows ? "what was known when it was deleted stays deleted" : "what wasn't known comes back");
            });
        }
    }
};
