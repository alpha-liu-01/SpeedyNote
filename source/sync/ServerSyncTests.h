#pragma once

// ============================================================================
// ServerSyncTests - several devices and a server that isn't always there
// ============================================================================
// Run with: speedynote --test-server-sync (debug-output builds)
//
// SPEEDYNOTE_RANDOM_FROM and _COUNT: which random numbers, as in RandomEditsTests.h.
// SPEEDYNOTE_RANDOM_KEEP: a folder for all notebooks as they are after each step.
//
// SPEEDYNOTE_TEST_SERVER, _USER and _PASSWORD: a real server, of which only this is
// tested. Everything goes into new folders there, named "sn-test-...".
//
// After each change on the server, the notebook there has to be complete: whoever
// looks at it at that moment must find every page that is listed.
// ============================================================================

#include "MergeTests.h"
#include "ServerSync.h"
#include "TestDavServer.h"

#include <QElapsedTimer>
#include <QRandomGenerator>

class ServerSyncTests : MergeTests {
public:
    static bool runAllTests()
    {
        WebDav::s_waitMs = 1;
        struct Test { const char* name; void (*fn)(); };
        const Test tests[] = {
            {"addresses and names", testAddresses},
            {"files on a server", testClient},
            {"logging in", testLogin},
            {"a notebook goes to another device", testFirst},
            {"changed on both", testBoth},
            {"another device at every moment", testInBetween},
            {"interrupted at every request", testInterrupted},
            {"servers of all kinds", testServers},
            {"answers that are cut, late or missing", testBadAnswers},
            {"renamed, deleted, brought back", testNamesAndDeleting},
            {"a notebook that is only half there", testHalf},
            {"pictures, notes and PDFs", testFiles},
            {"only looking", testDryRun},
            {"another notebook with the same name", testReplaced},
            {"an older copy in another folder", testOlderFolder},
            {"open, old, new and foreign notebooks", testLeftAlone},
            {"anything at any time", testRandom},
            {"a real server", testReal},
        };
        int failed = 0;
        QElapsedTimer time;
        for (const Test& t : tests) {
            if (t.fn != testReal && qEnvironmentVariableIsSet("SPEEDYNOTE_RANDOM_COUNT") && t.fn != testRandom) {
                continue;  // these are always the same
            }
            if ((t.fn == testReal) != isReal()) {
                continue;
            }
            s_failures = 0;
            time.start();
            t.fn();
            ServerSync::s_before = {};
            qInfo().noquote() << (s_failures == 0 ? "  PASS" : "  FAIL") << t.name << time.elapsed() << "ms";
            failed += s_failures > 0;
        }
        qInfo().noquote() << QStringLiteral("=== Results: %1 failed ===").arg(failed);
        return failed == 0;
    }

private:
    using Fault = TestDavServer::Fault;
    using Request = TestDavServer::Request;
    using State = SyncResult::State;
    static constexpr const char* kName = "Notebook.snb";

    struct Outcome {
        bool ok = false;
        QMap<QString, SyncResult> all;  ///< By the notebook's name
        QStringList notes;
        QString message;
        WebDav::Error error = WebDav::Error::None;
        int requests = 0;
        SyncResult one() const { return all.value(QLatin1String(kName)); }
    };

    static bool isReal() { return qEnvironmentVariableIsSet("SPEEDYNOTE_TEST_SERVER"); }

    /// Devices with a folder each, and a server.
    struct Net {
        QTemporaryDir dir;
        TestDavServer server;
        NotebookCopies copies;
        bool watch = true;
        const QString realFolder = QStringLiteral("sn-test-") + QUuid::createUuid().toString(QUuid::Id128).left(12);

        /// The notebook is on device 0 only.
        explicit Net(const Change& before = [](Document& doc) { draw(doc, "s", 100); }, bool canvas = false, quint64 number = 1,
                     int steps = 0)
            : copies(dir.path(), number, canvas, 1, steps, true)
        {
            if (before) change(0, before);
            server.afterChange = [this](const Request&) {
                if (watch) complete();
            };
        }
        QString folder(int i) const { return QFileInfo(copies.path(i)).path(); }
        QString file(int i, const QString& name) const { return copies.path(i) + QLatin1Char('/') + name; }
        void change(int i, const Change& what)
        {
            copies.on(i, [&] {
                const std::unique_ptr<Document> doc = Document::loadBundle(copies.path(i));
                check(doc != nullptr, QStringLiteral("opened on device %1").arg(i));
                if (!doc) return;
                what(*doc);
                check(doc->saveBundle(copies.path(i)), QStringLiteral("saved"));
            });
        }
        Outcome sync(int i, const std::function<void(ServerSync::Options&)>& with = {})
        {
            return copies.on(i, [&] {
                QDir().mkpath(folder(i));
                ServerSync::Options options;
                options.login = {server.url(), QStringLiteral("ann"), "secret word", false};
                options.folder = folder(i);
                if (isReal()) {
                    options.login = {QUrl(qEnvironmentVariable("SPEEDYNOTE_TEST_SERVER") + realFolder),
                                     qEnvironmentVariable("SPEEDYNOTE_TEST_USER"), qgetenv("SPEEDYNOTE_TEST_PASSWORD"), false};
                }
                if (with) with(options);
                ServerSync sync(options);
                Outcome outcome;
                outcome.ok = sync.run([&](const SyncResult& result) {
                    outcome.all.insert(QDir(folder(i)).relativeFilePath(result.path), result);
                });
                outcome.notes = sync.notes();
                outcome.message = sync.message();
                outcome.error = sync.error();
                outcome.requests = sync.server().requests();
                return outcome;
            });
        }
        /// Until nothing changes any more. All have the same then.
        bool settle(int devices, const QString& what)
        {
            bool still = true;
            for (int round = 0; round < 4 && still; ++round) {
                still = false;
                for (int i = 0; i < devices; ++i) {
                    const Outcome outcome = sync(i);
                    check(outcome.ok, what + QStringLiteral(": ") + outcome.message);
                    for (const SyncResult& result : outcome.all) {
                        check(result.state == State::Nothing || result.state == State::Done, what + QStringLiteral(": ") + result.message);
                        still = still || result.state == State::Done;
                    }
                }
            }
            check(!still, what + QStringLiteral(": comes to an end"));
            bool good = same(what);
            for (int i = 1; i < devices; ++i) {
                good = check(all(copies.path(i)) == all(copies.path(0)), what + QStringLiteral(": device %1 has the same").arg(i)) && good;
            }
            const QStringList problems = NotebookContents::read(copies.path(0)).problems;
            return check(problems.isEmpty(), what + QStringLiteral(": ") + problems.join(", ")) && good;
        }
        bool same(const QString& what)
        {
            if (isReal()) {
                // Whoever comes new gets the same
                const int fresh = ++m_fresh;
                const Outcome outcome = sync(fresh);
                return check(outcome.ok && all(copies.path(fresh)) == all(copies.path(0)), what + QStringLiteral(": a new device has the same ") + outcome.message);
            }
            const auto here = all(copies.path(0));
            const auto there = server.under(QLatin1String(kName));
            if (here == there) return true;
            QStringList text;
            for (auto it = here.cbegin(); it != here.cend(); ++it) {
                if (!there.contains(it.key())) text << QStringLiteral("only here ") + it.key();
                else if (there[it.key()] != *it) text << QStringLiteral("different ") + it.key();
            }
            for (auto it = there.cbegin(); it != there.cend(); ++it) {
                if (!here.contains(it.key())) text << QStringLiteral("only there ") + it.key();
            }
            return check(false, what + QStringLiteral(": the same as on the server: ") + text.mid(0, 5).join(", "));
        }
        /// What is listed on the server is there.
        void complete()
        {
            const auto there = server.under(QLatin1String(kName));
            const QJsonObject main = QJsonDocument::fromJson(there.value(QStringLiteral("notebook.json"))).object();
            for (const char* kind : {"pages", "tiles"}) {
                for (const auto& value : main.value(QLatin1String(kind)).toArray()) {
                    const QString name = QLatin1String(kind) + QLatin1Char('/') + value.toObject()["id"].toString() + QStringLiteral(".json");
                    if (!there.contains(name)) check(false, QStringLiteral("somebody who looks now misses ") + name);
                }
            }
        }
        QStringList strokesOn(int i) const { return strokes(NotebookContents::read(copies.path(i))); }
        int m_fresh = 10;
    };

    static WebDav::Job job(WebDav::Job::Kind kind, const QString& path, const QString& file = {})
    {
        WebDav::Job job;
        job.kind = kind;
        job.path = path;
        job.file = file;
        return job;
    }

    static void testAddresses()
    {
        const auto problem = [](const char* url, bool unencrypted = false) {
            return !WebDav::problemOf({QUrl(QLatin1String(url)), "ann", "x", unencrypted}).isEmpty();
        };
        check(!problem("https://example.org/dav") && !problem("http://localhost:8080/") && !problem("http://127.0.0.1/x") && !problem("http://[::1]/x"), "fine");
        check(problem("http://example.org/dav") && !problem("http://example.org/dav", true), "unencrypted only if wanted");
        check(problem("example.org/dav") && problem("ftp://example.org") && problem("") && problem("https:///x"), "no address of a server");
        check(problem("https://ann:pw@example.org/"), "no password in it");
        check(problem("http://localhost.example.org/"), "not this computer");
        for (const char* good : {"a.json", "My notes (2).snb", "1,2.json", "\xc3\xbc\xe4\xb8\xad", ".x"}) check(WebDav::isSafeName(QString::fromUtf8(good)), good);
        for (const char* bad : {"", ".", "..", "a/b", "a\\b", "a\nb"}) check(!WebDav::isSafeName(QLatin1String(bad)), bad);
    }

    static void testClient()
    {
        TestDavServer server;
        QTemporaryDir dir;
        WebDav dav({server.url(), "ann", "secret word", false});
        using Job = WebDav::Job;
        const QString in = dir.filePath("in"), out = dir.filePath("deep/er/out");
        const QByteArray data = QByteArray("0123456789").repeated(50000);
        write(in, data);
        for (const char* name : {"a.json", "with space.json", "100% #1? & more+;=.json", "\xc3\xbc\xe4\xb8\xad.json", "1,2.json", "a%20b"}) {
            const QString path = QString::fromUtf8(name);
            Job put = job(Job::Put, path, in);
            put.onlyIfNew = true;
            put = dav.run(put);
            check(put.ok() && !put.tag.isEmpty() && server.files.value(path).data == data, "put " + path + put.text);
            const Job get = dav.run(job(Job::Get, path, out));
            check(get.ok() && read(out) == data && get.tag == put.tag && get.size == data.size(), "get " + path + get.text + QStringLiteral(" %1 %2 %3 %4").arg(get.size).arg(read(out).size()).arg(get.tag, put.tag));
            const Job one = dav.run(job(Job::LookAtOne, path));
            check(one.ok() && one.entries.size() == 1 && one.entries[0].tag == put.tag && one.entries[0].size == data.size(), "look at " + path);
        }
        const Job look = dav.run(job(Job::Look, QString()));
#ifdef Q_OS_WIN
        constexpr int kNotOnWindows = 1;  // the one with a question mark can't be a file there
#else
        constexpr int kNotOnWindows = 0;
#endif
        QStringList names;
        for (const WebDav::Entry& entry : look.entries) names << entry.path;
        check(look.ok() && names.size() == 6 - kNotOnWindows && names.contains(QString::fromUtf8("\xc3\xbc\xe4\xb8\xad.json")) && names.contains("a%20b"), "all are listed: " + names.join(", "));

        Job put = job(Job::Put, "a.json", in);
        put.onlyIfNew = true;
        check(dav.run(put).error == WebDav::Error::Changed, "not new");
        put.onlyIfNew = false;
        put.onlyIf = "wrong";
        check(dav.run(put).error == WebDav::Error::Changed, "another version");
        put.onlyIf = server.files["a.json"].tag;
        check(dav.run(put).ok(), "the right one");
        check(dav.run(job(Job::Get, "nothing", out)).error == WebDav::Error::NotFound && !QFile::exists(out + ".part"), "not there");
        check(dav.run(job(Job::Delete, "nothing")).ok(), "deleting nothing is fine");
        check(dav.run(job(Job::MakeFolder, "f")).made && !dav.run(job(Job::MakeFolder, "f")).made, "a folder, once");
        check(dav.run(job(Job::Put, "no/such/folder", in)).error == WebDav::Error::NotFound, "nowhere to put it");
        server.put("old/deep/a.json", "x");
        server.put("other/a.json", "y");
        Job move = job(Job::Move, "old");
        move.to = QString::fromUtf8("f/\xc3\xbc b");
        check(dav.run(move).ok() && server.files.contains(move.to + "/deep/a.json") && !server.files.contains("old"), "moved");
        move.path = "other";
        check(dav.run(move).error == WebDav::Error::Changed && server.files.contains("other/a.json"), "never over another one");

        // Many at once, and what is said about them
        QList<Job> jobs;
        for (int i = 0; i < 40; ++i) jobs << job(Job::Get, i == 20 ? "nothing" : "1,2.json", dir.filePath(QStringLiteral("m%1").arg(i)));
        int done = 0;
        dav.run(jobs, [&](Job& one) { return one.ok() && ++done; });
        check(!jobs[20].ok() && done < 39 && jobs.last().error == WebDav::Error::Cancelled, "none is started after a problem");

        // Names that would lead out of the folder
        server.files.insert(QStringLiteral("bad\\name"), {});
        const Job bad = dav.run(job(Job::Look, QString()));
        check(bad.refused.contains("bad\\name") && bad.refused.size() == 1 + kNotOnWindows, "refused, and said");
    }

    static void testLogin()
    {
        TestDavServer server;
        const auto look = [&](const QByteArray& password) {
            WebDav dav({server.url(), "ann", password, false});
            const WebDav::Job done = dav.run(job(WebDav::Job::Look, QString()));
            check(!done.text.contains(QString::fromUtf8(password)) || password.isEmpty(), "the password isn't in a message");
            return done;
        };
        check(look("secret word").ok(), "the right one");
        server.requests.clear();
        check(look("wrong").error == WebDav::Error::Login && server.requests.size() == 1, "a wrong one is tried once: servers lock people out");
        server.digest = true;
        check(look("secret word").ok(), "the other kind");
        check(look("wrong").error == WebDav::Error::Login, "is checked, too");
        const qsizetype before = server.requests.size();
        look("secret word");
        check(server.requests.size() - before <= 3, "without asking again and again");
        server.digest = false;

        TestDavServer other;
        server.redirectTo = other.port();
        const WebDav::Job moved = look("secret word");
        check(moved.error == WebDav::Error::Moved && moved.text.contains(QString::number(other.port())) && other.requests.isEmpty(),
              "never to another server, but it is named");
        server.redirectTo = 0;
        server.fault = [](const Request&) { return Fault::Busy; };
        check(look("secret word").error == WebDav::Error::Server && server.requests.size() >= WebDav::kTries, "a busy one is asked again");
        server.fault = [](const Request& r) { return r.number % 3 ? Fault::Busy : Fault::None; };
        check(look("secret word").ok(), "until it answers");

        WebDav nobody({QUrl("http://127.0.0.1:1/"), "ann", "x", false});
        check(nobody.run(job(WebDav::Job::Look, QString())).error == WebDav::Error::Network, "nobody there");
        std::atomic<bool> cancelled{false};
        server.fault = [&](const Request&) { cancelled = true; return Fault::Never; };
        WebDav stopped({server.url(), "ann", "secret word", false}, &cancelled);
        QElapsedTimer time;
        time.start();
        check(stopped.run(job(WebDav::Job::Look, QString())).error == WebDav::Error::Cancelled && time.elapsed() < 5000, "can be cancelled while it waits");
    }

    static void testFirst()
    {
        for (const bool canvas : {false, true}) {
            Net net({}, canvas, 5, 30);
            Outcome outcome = net.sync(0);
            check(outcome.ok && outcome.one().state == State::Done && outcome.one().sent > 2, "sent: " + outcome.message + outcome.one().message);
            net.same("sent");
            check(!net.server.files.contains(QStringLiteral("Notebook.snb/.sending")), "nothing is left of sending");
            outcome = net.sync(1);
            check(outcome.one().state == State::Done && outcome.one().fetched > 2, "fetched");
            check(all(net.copies.path(1)) == all(net.copies.path(0)), "the same");
            const auto files = net.server.files.size();
            outcome = net.sync(0);
            check(outcome.one().state == State::Nothing && net.sync(1).one().state == State::Nothing && net.server.files.size() == files, "and that is that");
            check(outcome.requests <= 8, QStringLiteral("only looks: %1 requests").arg(outcome.requests));
            net.copies.on(1, [&] { check(Document::loadBundle(net.copies.path(1)) != nullptr, "can be opened"); });
        }
    }

    static void testBoth()
    {
        Net net([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); draw(doc, "u", 100, 2); });
        net.sync(0);
        net.sync(1);
        net.change(0, [](Document& doc) { draw(doc, "a", 200); erase(doc, "s"); doc.addPage(); draw(doc, "a new", 100, doc.pageCount() - 1); });
        net.change(1, [](Document& doc) { draw(doc, "b", 300); draw(doc, "b1", 300, 1); doc.removePage(2); doc.insertPage(0); draw(doc, "b new", 100, 0); });
        check(net.sync(0).one().sent == 3, "two pages and the main file");
        const Outcome outcome = net.sync(1);
        check(outcome.one().report.merged >= 1 && outcome.one().fetched == 5, QStringLiteral("merged, %1 fetched").arg(outcome.one().fetched));
        net.settle(2, "both");
        check(net.strokesOn(0) == QStringList({"a", "a new", "b", "b new", "b1", "t"}), "all of it: " + net.strokesOn(0).join(", "));
        // Both versions are in the history of the one that merged
        net.copies.on(1, [&] {
            const NotebookHistory history(NotebookFile::read(net.copies.path(1)).id(), net.copies.path(1));
            QSet<NotebookHistory::Kind> kinds;
            for (const auto& point : history.points()) kinds.insert(point.kind);
            check(kinds.contains(NotebookHistory::Kind::BeforeMerge) && kinds.contains(NotebookHistory::Kind::OtherCopy), "in the history");
        });
        // A layer of a canvas is deleted on one, and drawn on by the other
        const auto put = [](Document& doc, const QString& id, int tile, int layer) {
            doc.getOrCreateTile(tile, 0)->layer(layer)->addStroke(line(id, 100));
            doc.markTileDirty({tile, 0});
        };
        for (const int first : {0, 1}) {
            Net canvas([&](Document& doc) { doc.addEdgelessLayer("two"); put(doc, "s0", 0, 0); put(doc, "s1", 0, 1); put(doc, "t1", 1, 1); }, true);
            canvas.sync(0);
            canvas.sync(1);
            canvas.change(0, [](Document& doc) { doc.removeEdgelessLayer(1); });
            canvas.change(1, [&](Document& doc) { put(doc, "in 0", 0, 1); put(doc, "in 2", 2, 1); });
            canvas.sync(first);
            canvas.settle(2, "a layer");
            for (int i = 0; i < 2; ++i) {
                QStringList shown;
                canvas.copies.on(i, [&] {
                    const std::unique_ptr<Document> doc = Document::loadBundle(canvas.copies.path(i));
                    for (const Document::TileCoord& at : doc->allKnownTileCoords()) {
                        Page* tile = doc->getTile(at.first, at.second);
                        for (int l = 0; tile && l < tile->layerCount(); ++l) {
                            for (const VectorStroke& one : tile->layer(l)->strokes()) shown << one.id;
                        }
                    }
                });
                shown.sort();
                check(shown == QStringList({"in 0", "in 2", "s0"}), QStringLiteral("shown on %1: ").arg(i) + shown.join(", "));
            }
        }
        // Conflict files of a sync program at the same time
        net.change(0, [](Document& doc) { draw(doc, "c", 400); });
        const QString page = QStringLiteral("pages/%1.json").arg(NotebookContents::read(net.copies.path(0)).places.value(1));
        const QByteArray old = read(net.file(1, page));
        net.change(1, [](Document& doc) { draw(doc, "d", 500, 1); });
        write(net.file(0, page.chopped(5) + "-LAPTOP.json"), read(net.file(1, page)));
        write(net.file(1, page), old);
        net.change(1, [](Document& doc) { draw(doc, "e", 600, 1); });
        net.sync(1);
        check(net.sync(0).one().conflictFiles == 1, "a conflict file");
        net.settle(2, "with a conflict file");
        check(net.strokesOn(1).contains("d") && net.strokesOn(1).contains("e") && net.strokesOn(1).contains("c"), "all three");
    }

    static void testInBetween()
    {
        // While device 0 syncs, device 1 changes something and syncs, at each step once
        for (const char* step : {"start", "look", "merge", "send", "send assets", "send pages", "send main", "delete"}) {
            Net net([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); draw(doc, "u", 100, 2); });
            net.sync(0);
            net.sync(1);
            net.change(0, [](Document& doc) { draw(doc, "a", 200); draw(doc, "a1", 200, 1); doc.removePage(2); });
            bool done = false;
            ServerSync::s_before = [&](const char* now) {
                if (done || qstrcmp(now, step) != 0) return;
                done = true;
                net.change(1, [](Document& doc) { draw(doc, "b", 300); draw(doc, "b2", 300, 2); doc.addPage(); });
                check(net.sync(1).ok, "device 1 in between");
            };
            const Outcome outcome = net.sync(0);
            ServerSync::s_before = {};
            check(done && outcome.ok && outcome.one().state == State::Done, QLatin1String(step) + QStringLiteral(": ") + outcome.one().message);
            net.settle(2, QLatin1String(step));
            const QStringList strokes = net.strokesOn(0);
            check(QStringList({"a", "a1", "b", "b2", "s", "t"}).toList() == QStringList(strokes).filter(QRegularExpression("^[^u]")),
                  QLatin1String(step) + QStringLiteral(": nothing is lost: ") + strokes.join(", "));
        }
        // The app writes while pages are sent
        Net net;
        bool done = false;
        ServerSync::s_before = [&](const char* now) {
            if (done || qstrcmp(now, "send pages") != 0) return;
            done = true;
            net.change(0, [](Document& doc) { draw(doc, "later", 300); });
        };
        net.sync(0);
        ServerSync::s_before = {};
        net.settle(2, "written on meanwhile");
        check(net.strokesOn(1) == QStringList({"later", "s"}), "arrives with the next one");
        // Device 1 has drawn on a page that device 0 deletes without knowing that
        net.change(0, [](Document& doc) { doc.addPage(); draw(doc, "q", 100, doc.pageCount() - 1); });
        net.settle(2, "one more");
        net.change(1, [](Document& doc) { draw(doc, "on q", 200, doc.pageCount() - 1); });
        net.sync(1);  // the page only: the list is as before
        net.change(0, [](Document& doc) { doc.removePage(doc.pageCount() - 1); });
        const Outcome kept = net.sync(0);
        check(kept.one().report.keptPages == 1 && kept.one().deletedThere == 0 && net.strokesOn(0).contains("on q"), "it stays, at once");
        net.settle(2, "drawn on and deleted");
        check(net.strokesOn(1) == QStringList({"later", "on q", "q", "s"}), "it stays: " + net.strokesOn(1).join(", "));
        net.change(0, [](Document& doc) { doc.removePage(doc.pageCount() - 1); });
        net.settle(2, "deleted after all");
        // Device 1 gets a page before the list that has it. Then the page is deleted.
        net.change(0, [](Document& doc) { doc.addPage(); draw(doc, "short", 100, doc.pageCount() - 1); });
        done = false;
        const auto files = [&](int i) { return QDir(net.file(i, "pages")).entryList({"*.json"}, QDir::Files).size(); };
        const auto before = files(1);
        ServerSync::s_before = [&](const char* now) {
            if (done || qstrcmp(now, "send main") != 0) return;
            done = true;
            net.sync(1);
            check(files(1) == before + 1, "it has the page");
        };
        net.sync(0);
        ServerSync::s_before = {};
        net.change(0, [](Document& doc) { doc.removePage(doc.pageCount() - 1); });
        net.settle(2, "deleted before it was listed");
        check(files(0) == before && files(1) == before, "gone everywhere");
    }

    static void testInterrupted()
    {
        const auto prepare = [](Net& net) {
            net.sync(0);
            net.sync(1);
            net.change(0, [](Document& doc) { draw(doc, "a", 200); draw(doc, "a1", 200, 1); doc.removePage(2); doc.addPage(); });
            net.change(1, [](Document& doc) { draw(doc, "b", 300); draw(doc, "b1", 300, 1); doc.addPage(); });
            write(net.file(0, "assets/images/x.png"), QByteArray(3000, 'x'));
            net.sync(1);
        };
        const Change content = [](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); draw(doc, "u", 100, 2); };
        for (const Fault fault : {Fault::BreakBefore, Fault::BreakAfter}) {
            // 0: the first time to the server, 1: the first time from it, 2: changes on both
            for (int kind = 0; kind < 3; ++kind) {
                for (int from = 1;; ++from) {
                    Net net(content);
                    if (kind == 1) net.sync(0);
                    if (kind == 2) prepare(net);
                    const int device = kind == 1 ? 1 : 0;
                    const int first = int(net.server.requests.size()) + from;
                    net.server.fault = [&](const Request& r) {
                        return r.number < first ? Fault::None : r.number == first ? fault : Fault::BreakBefore;
                    };
                    const Outcome broken = net.sync(device);
                    net.server.fault = {};
                    const QString what = QStringLiteral("%1, kind %2, request %3").arg(fault == Fault::BreakAfter ? "done" : "not done").arg(kind).arg(from);
                    if (broken.ok) break;  // all of its requests were answered
                    if (!check(net.settle(2, what), what)) return;
                    if (!check(net.strokesOn(1) == (kind == 2 ? QStringList({"a", "a1", "b", "b1", "s", "t"}) : QStringList({"s", "t", "u"})),
                               what + ": " + net.strokesOn(1).join(", "))) return;
                }
            }
        }
    }

    static void testServers()
    {
        const QList<std::pair<const char*, std::function<void(TestDavServer&)>>> kinds{
            {"weak tags", [](TestDavServer& s) { s.weakTags = true; }},
            {"no tag after sending", [](TestDavServer& s) { s.tagInPut = false; }},
            {"no tags at all", [](TestDavServer& s) { s.tags = false; }},
            {"doesn't check", [](TestDavServer& s) { s.looksAtConditions = false; }},
            {"refuses even the right tag", [](TestDavServer& s) { s.acceptsRightTag = false; }},
            {"two tags for the same", [](TestDavServer& s) { s.otherTagInGet = true; }},
            {"like Nextcloud", [](TestDavServer& s) { s.deepTags = true; }},
            {"two at once", [](TestDavServer& s) { s.digest = true; s.weakTags = true; s.tagInPut = false; }},
        };
        for (const auto& [name, set] : kinds) {
            Net net([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); });
            set(net.server);
            const Outcome first = net.sync(0);
            check(first.ok && first.one().state == State::Done, QLatin1String(name) + QStringLiteral(": ") + first.message + first.one().message);
            const bool checks = net.server.looksAtConditions && net.server.acceptsRightTag && net.server.tags;
            check(first.notes.isEmpty() == checks, QLatin1String(name) + QStringLiteral(": said if it can't be trusted"));
            net.sync(1);
            net.change(0, [](Document& doc) { draw(doc, "a", 200); });
            net.change(1, [](Document& doc) { draw(doc, "b", 300); doc.addPage(); });
            bool done = false;
            ServerSync::s_before = [&](const char* step) {
                if (done || qstrcmp(step, "merge") != 0) return;
                done = true;
                net.sync(1);
            };
            net.sync(0);
            ServerSync::s_before = {};
            net.settle(2, QLatin1String(name));
            check(net.strokesOn(0) == QStringList({"a", "b", "s", "t"}), QLatin1String(name) + QStringLiteral(": ") + net.strokesOn(0).join(", "));
            check(net.sync(0).notes.isEmpty(), QLatin1String(name) + QStringLiteral(": said once"));
            const int requests = net.sync(0).requests;
            check(requests <= (net.server.deepTags ? 1 : 10), QStringLiteral("%1: %2 requests to find out that nothing has changed").arg(name).arg(requests));
        }
    }

    static void testBadAnswers()
    {
        const int timeout = std::exchange(WebDav::s_timeoutMs, 200);
        for (const Fault fault : {Fault::HalfAnswer, Fault::ShortAnswer, Fault::Busy, Fault::Never, Fault::Late, Fault::BreakAfter}) {
            Net net([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); });
            // Every third one
            net.server.fault = [&](const Request& r) { return r.number % 3 == 0 ? fault : Fault::None; };
            for (int i = 0; i < 6; ++i) net.sync(i % 2);
            net.change(0, [](Document& doc) { draw(doc, "a", 200); });
            net.change(1, [](Document& doc) { draw(doc, "b", 300); });
            for (int i = 0; i < 6; ++i) net.sync(i % 2);
            net.server.fault = {};
            const QString what = QStringLiteral("fault %1").arg(int(fault));
            net.settle(2, what);
            check(net.strokesOn(0) == QStringList({"a", "b", "s", "t"}), what + ": " + net.strokesOn(0).join(", "));
        }
        WebDav::s_timeoutMs = timeout;
    }

    static void testNamesAndDeleting()
    {
        Net net;
        net.watch = false;
        net.sync(0);
        net.sync(1);
        const QString other = QString::fromUtf8("Sub folder/Physics \xc3\xbc.snb");
        const auto rename = [&](int i, const QString& from, const QString& to) {
            QDir().mkpath(QFileInfo(net.folder(i) + '/' + to).path());
            check(QDir().rename(net.folder(i) + '/' + from, net.folder(i) + '/' + to), "renamed");
        };
        rename(0, kName, other);
        const int before = int(net.server.requests.size());
        Outcome outcome = net.sync(0);
        check(outcome.all.contains(other) && !outcome.all[other].movedFrom.isEmpty() && !outcome.all[other].movedHere, "renamed here");
        check(net.server.files.contains(other + "/notebook.json") && !net.server.files.contains(kName), "and on the server");
        check(std::none_of(net.server.requests.cbegin() + before, net.server.requests.cend(), [](const Request& r) { return r.method == "PUT"; }),
              "without sending it again");
        // Written on under the old name at the same time
        net.change(1, [](Document& doc) { draw(doc, "b", 300); });
        outcome = net.sync(1);
        check(QFile::exists(net.folder(1) + '/' + other) && !QFile::exists(net.copies.path(1)), "and on the other device: " + outcome.message);
        check(outcome.all.value(other).sent == 1, "with what was new");
        net.sync(0);
        check(strokes(NotebookContents::read(net.folder(0) + '/' + other)) == QStringList({"b", "s"}), "all of it");
        net.copies.on(1, [&] {
            const QString path = net.folder(1) + '/' + other;
            check(!DeviceStore::folder(NotebookFile::read(path).id(), path, false).isEmpty(), "with its history");
        });

        // Both, to different names
        rename(0, other, "A.snb");
        rename(1, other, "B.snb");
        net.sync(0);
        net.sync(1);
        net.sync(0);
        for (const int i : {0, 1}) {
            check(QDir(net.folder(i)).entryList({"*.snb"}, QDir::Dirs) == QStringList("A.snb"), "one name: " + QDir(net.folder(i)).entryList(QDir::Dirs).join(", "));
        }

        // Deleted here
        QDir(net.folder(0) + "/A.snb").removeRecursively();
        check(net.sync(0).all["A.snb"].state == State::DeletedHere && net.server.files.contains("A.snb/notebook.json"), "stays on the server");
        check(!QFile::exists(net.folder(0) + "/A.snb") && net.sync(0).all["A.snb"].state == State::DeletedHere, "and doesn't come back");
        check(net.sync(0, [](ServerSync::Options& o) { o.bringBack = true; }).all["A.snb"].state == State::Done
                  && QFile::exists(net.folder(0) + "/A.snb/notebook.json"), "unless it is asked for");
        // Deleted there
        net.server.remove("A.snb");
        check(net.sync(0).all["A.snb"].state == State::DeletedThere && QFile::exists(net.folder(0) + "/A.snb/notebook.json"), "stays here");
        check(net.sync(0, [](ServerSync::Options& o) { o.bringBack = true; }).ok && net.server.files.contains("A.snb/notebook.json"), "sent again");
        check(net.sync(0).all["A.snb"].state == State::Nothing, "as before");
        // On both
        net.server.remove("A.snb");
        QDir(net.folder(0) + "/A.snb").removeRecursively();
        check(net.sync(0).all.value("A.snb").state == State::Nothing && net.sync(0).all.isEmpty(), "forgotten");
        // The whole folder is gone from the server: that is no order to do anything
        net.sync(1, [](ServerSync::Options& o) { o.bringBack = true; });
        net.server.files.clear();
        outcome = net.sync(1);
        check(!outcome.ok && QFile::exists(net.folder(1) + "/A.snb/notebook.json") && net.server.files.isEmpty(), "said, and nothing is done");
    }

    static void testHalf()
    {
        // Sending is interrupted, and another device looks
        Net net([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); });
        net.server.fault = [](const Request& r) { return r.method == "PUT" && r.path.endsWith("notebook.json") ? Fault::BreakBefore : Fault::None; };
        check(!net.sync(0).ok, "interrupted before the main file");
        net.server.fault = {};
        check(net.server.files.contains("Notebook.snb/.sending"), "it says so");
        Outcome outcome = net.sync(1);
        check(outcome.ok && outcome.one().state == State::Skipped && !QFile::exists(net.copies.path(1)), "isn't fetched");
        // One with a different notebook of that name keeps out of it
        const QString other = net.folder(2);
        net.copies.on(2, [&] {
            const std::unique_ptr<Document> doc = Document::createNew("Another");
            check(doc->saveBundle(net.copies.path(2)), "another notebook");
        });
        const auto files = net.server.files.size();
        outcome = net.sync(2);
        check(outcome.one().state == State::Skipped && net.server.files.size() == files, "nor mixed with another notebook: " + outcome.one().message);
        check(net.sync(0).one().state == State::Done, "goes on");
        net.settle(2, "in the end");
        check(net.sync(2).one().state == State::Failed && all(net.copies.path(0)) == net.server.under(kName), "another notebook with the same name is an error");
        // A folder that somebody else made
        net.server.put("Notebook 2.snb/readme.txt", "x");
        check(net.sync(0).all["Notebook 2.snb"].state == State::Skipped, "a folder that isn't a notebook");
    }

    static void testFiles()
    {
        Net net([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); });
        const auto mention = [&](int i, const QString& what) {
            // As a page does with its pictures
            net.copies.on(i, [&] {
                const QString page = net.file(i, QStringLiteral("pages/%1.json").arg(NotebookContents::read(net.copies.path(i)).places.first()));
                QJsonObject json = NotebookContents::json(page);
                json["assets"] = what.isEmpty() ? QJsonArray() : QJsonArray{what};
                Revision revision = Revision::read(json);
                revision.next();
                revision.write(json);
                write(page, QJsonDocument(json).toJson(QJsonDocument::Compact));
            });
        };
        write(net.file(0, "assets/images/abc.png"), "picture");
        write(net.file(0, "assets/images/unused.png"), "nobody needs it");
        mention(0, "assets/images/abc.png");
        net.sync(0);
        net.sync(1);
        check(read(net.file(1, "assets/images/abc.png")) == "picture", "pictures arrive");
        // Deleted by the app, as nothing uses it
        QFile::remove(net.file(0, "assets/images/unused.png"));
        net.sync(0);
        check(!net.server.files.contains("Notebook.snb/assets/images/unused.png"), "cleaned up on the server");
        net.sync(1);
        net.sync(1);
        net.sync(0);
        check(!net.server.files.contains("Notebook.snb/assets/images/unused.png") && !QFile::exists(net.file(0, "assets/images/unused.png")), "for good");
        // Lost, though it is needed
        QFile::remove(net.file(0, "assets/images/abc.png"));
        net.sync(0);
        check(read(net.file(0, "assets/images/abc.png")) == "picture", "what is needed is fetched again");
        const QString page = net.file(0, QStringLiteral("pages/%1.json").arg(NotebookContents::read(net.copies.path(0)).places.value(1)));
        QFile::remove(page);
        net.sync(0);
        check(QFile::exists(page) && net.strokesOn(0) == QStringList({"s", "t"}), "a lost page as well");
        // Removed on one device while the other one begins to use it
        mention(0, QString());
        QFile::remove(net.file(0, "assets/images/abc.png"));
        net.change(1, [](Document& doc) { draw(doc, "b", 200, 1); });
        net.copies.on(1, [&] {
            QJsonObject main = NotebookContents::json(net.file(1, "notebook.json"));
            main["assets"] = QJsonArray{"assets/images/abc.png"};
            Revision revision = Revision::read(main);
            revision.next();
            revision.write(main);
            write(net.file(1, "notebook.json"), QJsonDocument(main).toJson());
        });
        net.sync(0);
        net.sync(1);
        net.sync(0);
        check(read(net.file(0, "assets/images/abc.png")) == "picture", "whoever still uses it brings it back");

        // Large files aren't fetched to find out whether they are what was sent
        net.server.tagInPut = false;
        write(net.file(0, "pdfs/large.pdf"), QByteArray(100000, 'l'));
        net.sync(0);
        const qsizetype sent = net.server.requests.size();
        net.sync(0);
        check(std::none_of(net.server.requests.cbegin() + sent, net.server.requests.cend(),
                           [](const Request& r) { return r.method == "GET" && r.path.endsWith("large.pdf"); }), "a large file isn't fetched after it was sent");
        net.server.put("Notebook.snb/pdfs/large.pdf", QByteArray(90000, 'm'));
        net.sync(0);
        check(QDir(net.file(0, "pdfs")).entryList(QDir::Files).size() == 2, "unless somebody has changed it: then both are there");
        net.server.tagInPut = true;

        // A PDF next to the notebook
        write(net.folder(0) + "/Papers/paper.pdf", "%PDF");
        net.copies.on(0, [&] {
            QJsonObject main = NotebookContents::json(net.file(0, "notebook.json"));
            main["pdfs"] = QJsonArray{QJsonObject{{"id", "P"}, {"primary", true}, {"name", "paper.pdf"}, {"relative_path", "../Papers/paper.pdf"}}};
            Revision revision = Revision::read(main);
            revision.next();
            revision.write(main);
            write(net.file(0, "notebook.json"), QJsonDocument(main).toJson());
        });
        write(net.folder(0) + "/Papers/private.pdf", "nobody asked for it");
        check(net.sync(0).ok && net.server.files.value("Papers/paper.pdf").data == "%PDF" && !net.server.files.contains("Papers/private.pdf"),
              "PDFs that a notebook uses go along, others don't");
        net.sync(1);
        check(read(net.folder(1) + "/Papers/paper.pdf") == "%PDF" && !QFile::exists(net.folder(1) + "/Papers/private.pdf"), "to the other device");
        // Also if only this notebook is synced, whose folder it isn't in
        const auto one = [](ServerSync::Options& o) { o.only = kName; };
        write(net.folder(0) + "/Papers/paper.pdf", "%PDF of this device");
        const Outcome other = net.sync(0, one);
        check(net.server.files.value("Papers/paper.pdf").data == "%PDF" && other.notes.size() == 1, "another one there isn't replaced: " + other.notes.join(' '));
        QFile::remove(net.folder(1) + "/Papers/paper.pdf");
        net.sync(1, one);
        check(read(net.folder(1) + "/Papers/paper.pdf") == "%PDF", "and one that is missing is fetched");
    }

    static void testReplaced()
    {
        const auto replace = [](Net& net) {
            net.copies.on(0, [&] {
                QDir(net.copies.path(0)).removeRecursively();
                const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("New"));
                draw(*doc, "new", 100);
                check(doc->saveBundle(net.copies.path(0)), "another one");
            });
        };
        Net net;
        net.sync(0);
        net.sync(1);
        const auto before = net.server.under(kName);
        replace(net);
        for (int i = 0; i < 2; ++i) {
            const Outcome outcome = net.sync(0);
            check(outcome.one().state == State::Failed && !outcome.one().message.isEmpty(), "says so: " + outcome.one().message);
            check(net.server.under(kName) == before && net.strokesOn(0) == QStringList("new"), "both stay as they are");
        }
        // Only capitals: on Windows and macOS, that is the same folder
        Net capitals;
        capitals.sync(0);
        capitals.sync(1);
        const QString other = QString::fromLatin1(kName).toUpper().replace(QStringLiteral(".SNB"), QStringLiteral(".snb"));
        capitals.watch = false;
        check(QDir().rename(capitals.copies.path(0), capitals.folder(0) + '/' + other) && capitals.sync(0).ok, "renamed");
        const Outcome renamed = capitals.sync(1);
        check(renamed.ok && renamed.all.value(other).state == State::Done
                  && QDir(capitals.folder(1)).entryList({"*.snb"}, QDir::Dirs) == QStringList(other),
              "on the other device, too: " + renamed.message + renamed.all.value(other).message
                  + QDir(capitals.folder(1)).entryList(QDir::Dirs).join(' '));
        // The first one only got another name
        Net named;
        named.sync(0);
        named.sync(1);
        const QString old = named.folder(0) + QStringLiteral("/Old.snb");
        BundleSave::copyFolder(named.copies.path(0), old);
        replace(named);
        named.watch = false;
        const Outcome outcome = named.sync(0);
        check(outcome.ok && outcome.all.value("Old.snb").state == State::Done && outcome.one().state == State::Done,
              "it is renamed there, and the new one is sent: " + outcome.message + outcome.one().message + outcome.all.value("Old.snb").message);
        check(named.server.files.contains("Old.snb/notebook.json") && named.server.under(kName) == all(named.copies.path(0)), "both are there");
    }

    static void testOlderFolder()
    {
        Net net;
        net.sync(0);
        QTemporaryDir other;
        BundleSave::copyFolder(net.copies.path(0), other.filePath(kName));
        net.change(0, [](Document& doc) { draw(doc, "a", 200); });
        net.sync(0);
        const auto there = net.server.under(kName);
        QDir(net.folder(0)).removeRecursively();  // a drive that isn't there any more
        net.copies.on(1, [&] {
            const std::unique_ptr<Document> doc = Document::loadBundle(other.filePath(kName));
            draw(*doc, "b", 300);
            check(doc->saveBundle(other.filePath(kName)), "saved");
        });
        const Outcome outcome = net.sync(0, [&](ServerSync::Options& o) { o.folder = other.path(); });
        check(outcome.ok && strokes(NotebookContents::read(other.filePath(kName))) == QStringList({"a", "b", "s"}),
              "nothing is lost: " + strokes(NotebookContents::read(other.filePath(kName))).join(", "));
        check(net.server.under(kName) == all(other.filePath(kName)) && net.server.under(kName) != there, "on the server neither");
        // An empty folder gets everything, and has deleted nothing
        QTemporaryDir empty;
        QDir(other.path()).removeRecursively();
        net.sync(0, [&](ServerSync::Options& o) { o.folder = empty.path(); });
        check(QFile::exists(empty.filePath(kName) + "/notebook.json"), "a new folder gets everything");
    }

    static void testDryRun()
    {
        const auto look = [](ServerSync::Options& o) { o.dryRun = true; };
        Net net;
        Outcome outcome = net.sync(0, look);
        check(outcome.ok && outcome.one().sent > 1 && net.server.files.size() == 1, "nothing is sent");
        net.sync(0);
        outcome = net.sync(1, look);
        check(outcome.ok && outcome.one().fetched > 1 && !QFile::exists(net.copies.path(1)), "nothing arrives");
        net.sync(1);
        net.change(0, [](Document& doc) { draw(doc, "a", 200); });
        net.change(1, [](Document& doc) { draw(doc, "b", 300); });
        net.sync(1);
        const auto here = all(net.copies.path(0));
        const auto there = net.server.under(kName);
        outcome = net.sync(0, look);
        check(outcome.one().report.merged == 1 && outcome.one().sent == 1, "says what it would do");
        check(all(net.copies.path(0)) == here && net.server.under(kName) == there, "and does nothing");
        net.settle(2, "then it does");
        QTemporaryDir empty;
        TestDavServer none(false);
        check(net.sync(0, [&](ServerSync::Options& o) { look(o); o.login.folder = none.url(); }).ok && none.files.isEmpty(), "the folder isn't made either");
        check(net.sync(0, [&](ServerSync::Options& o) { o.login.folder = none.url(); }).ok && none.files.contains("Notebook.snb/notebook.json"), "now it is");
    }

    static void testLeftAlone()
    {
        Net net;
        net.watch = false;
        net.sync(0);
        net.sync(1);
        net.change(0, [](Document& doc) { draw(doc, "a", 200); });
        net.sync(0);
        // Open in the app
        net.copies.on(1, [&] {
            NotebookLock::Held lock = NotebookLock::take(net.copies.path(1));
            const QDir locks(DeviceStore::root() + "/locks");
            const QString file = locks.filePath(locks.entryList({"*.lock"}, QDir::Files).value(0));
            lock.reset();
            auto other = std::make_unique<QLockFile>(file);
            check(other->tryLock(0), "locked");
            check(net.sync(1).one().state == State::InUse && net.strokesOn(1) == QStringList("s"), "isn't touched while it is open");
        });
        check(net.sync(1).one().state == State::Done && net.strokesOn(1) == QStringList({"a", "s"}), "afterwards it is");
        // Of 1.x, on either side
        write(net.folder(0) + "/Old.snb/document.json", "{\"notebook_id\": \"x\", \"mode\": \"paged\", \"page_order\": []}");
        net.server.put("Old there.snb/document.json", "{}");
        // Of a newer version
        net.server.put("New.snb/notebook.json", "{\"format\": 99, \"id\": \"n\"}");
        // For 1.x, and folders of sync programs
        write(net.folder(0) + "/SpeedyNote 1.x copies/Copy.snb/document.json", "{}");
        write(net.folder(0) + "/.stversions/V.snb/notebook.json", "{}");
        const Outcome outcome = net.sync(0);
        check(outcome.ok && outcome.all["Old.snb"].state == State::Skipped && outcome.all["Old there.snb"].state == State::Skipped
                  && outcome.all["New.snb"].state == State::Skipped && !QFile::exists(net.folder(0) + "/New.snb"), "left alone, and said");
        check(outcome.all.size() == 4 && !net.server.files.contains(".stversions"), "the rest isn't even named: " + outcome.all.keys().join(", "));
        // One of them only
        check(net.sync(0, [](ServerSync::Options& o) { o.only = kName; }).all.keys() == QStringList(kName), "only this one");
        // Two at the same time
        ServerSync::s_before = [&, once = true](const char* step) mutable {
            if (once && qstrcmp(step, "look") == 0) {
                once = false;
                check(!net.sync(0).ok, "a second one doesn't start");
            }
        };
        check(net.sync(0).ok, "the first one goes on");
    }

    static void testReal()
    {
        WebDav::s_waitMs = 700;
        {
            Net net([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); draw(doc, "u", 100, 2); });
            QElapsedTimer time;
            time.start();
            Outcome outcome = net.sync(0);
            check(outcome.ok && outcome.one().state == State::Done, "sent: " + outcome.message + outcome.one().message);
            qInfo().noquote() << "    first time:" << outcome.requests << "requests," << time.restart() << "ms" << outcome.notes.join(' ');
            check(net.sync(1).ok, "fetched");
            time.restart();
            net.sync(0);
            outcome = net.sync(0);
            qInfo().noquote() << "    nothing new:" << outcome.requests << "requests, twice in" << time.elapsed() << "ms";
            check(outcome.one().state == State::Nothing, "nothing to do");
            for (const char* step : {"merge", "send pages", "send main"}) {
                net.change(0, [&](Document& doc) { draw(doc, QStringLiteral("a ") + step, 200); });
                bool done = false;
                ServerSync::s_before = [&](const char* now) {
                    if (done || qstrcmp(now, step) != 0) return;
                    done = true;
                    net.change(1, [&](Document& doc) { draw(doc, QStringLiteral("b ") + step, 300); doc.addPage(); });
                    check(net.sync(1).ok, "device 1 in between");
                };
                outcome = net.sync(0);
                ServerSync::s_before = {};
                check(done && outcome.ok && outcome.one().state == State::Done, QLatin1String(step) + QStringLiteral(": ") + outcome.one().message);
            }
            net.change(0, [](Document& doc) { doc.removePage(2); });
            net.settle(2, "changed on both");
            check(net.strokesOn(1) == QStringList({"a merge", "a send main", "a send pages", "b merge", "b send main", "b send pages", "s", "t"}),
                  "all of it: " + net.strokesOn(1).join(", "));
            const QString other = QString::fromUtf8("Sub folder/100% \xc3\xbc\xe4\xb8\xad + & #1 (2).snb");
            QDir(net.folder(0)).mkdir("Sub folder");
            check(QDir().rename(net.copies.path(0), net.folder(0) + '/' + other), "renamed");
            outcome = net.sync(0);
            check(outcome.ok && outcome.all.value(other).state == State::Done && outcome.all.value(other).sent == 0,
                  "renamed on the server: " + outcome.message + outcome.all.value(other).message);
            outcome = net.sync(1);
            check(outcome.ok && all(net.folder(1) + '/' + other) == all(net.folder(0) + '/' + other), "and on the other device: " + outcome.message);
            write(net.folder(0) + "/paper 1.pdf", QByteArray(3000000, 'p'));
            check(net.sync(0, [](ServerSync::Options& o) { o.login.password = "wrong"; }).error == WebDav::Error::Login, "a wrong password");
        }
        bool set = false;
        const int from = qEnvironmentVariableIntValue("SPEEDYNOTE_RANDOM_FROM", &set) + !set;
        const int count = qEnvironmentVariableIntValue("SPEEDYNOTE_RANDOM_COUNT", &set) + (set ? 0 : 2);
        for (int number = from; number < from + count; ++number) {
            QRandomGenerator random{quint32(number)};
            Net net({}, number % 2 == 0, quint64(number), 25);
            const QString what = QStringLiteral("number %1").arg(number);
            for (int i = 0; i < 3; ++i) check(net.sync(i).ok, what + QStringLiteral(": given to all"));
            for (int round = 0; round < 8; ++round) {
                const int i = random.bounded(3);
                net.copies.edit(i, 3 + random.bounded(12));
                net.sync(random.bounded(3) ? i : random.bounded(3));
            }
            net.settle(3, what);
        }
    }

    static void testRandom()
    {
        bool set = false;
        const int from = qEnvironmentVariableIntValue("SPEEDYNOTE_RANDOM_FROM", &set) + !set;
        const int count = qEnvironmentVariableIntValue("SPEEDYNOTE_RANDOM_COUNT", &set) + (set ? 0 : 8);
        const int timeout = std::exchange(WebDav::s_timeoutMs, 300);
        for (int number = from; number < from + count; ++number) {
            QRandomGenerator random{quint32(number)};
            const bool canvas = number % 2 == 0;
            Net net({}, canvas, quint64(number), 25);
            net.server.deepTags = random.bounded(2);
            net.server.weakTags = random.bounded(4) == 0;
            net.server.tagInPut = random.bounded(4) != 0;
            const QString what = QStringLiteral("number %1").arg(number);
            for (int i = 0; i < 3; ++i) check(net.sync(i).ok, what + QStringLiteral(": given to all"));
            // Strokes that nobody ever erases, one after the other
            QStringList written;
            QStringList places;  // where
            const QString keep = qEnvironmentVariable("SPEEDYNOTE_RANDOM_KEEP");
            auto look = [&, step = 0](const QString& now) mutable {
                if (keep.isEmpty()) return;
                const QString to = QStringLiteral("%1/%2 %3 %4").arg(keep).arg(number).arg(++step, 2, 10, QLatin1Char('0')).arg(now);
                for (int i = 0; i < 3; ++i) BundleSave::copyFolder(net.copies.path(i), to + QStringLiteral("/device%1").arg(i));
                const auto there = net.server.under(QLatin1String(kName));
                for (auto it = there.cbegin(); it != there.cend(); ++it) write(to + QStringLiteral("/server/") + it.key(), it.value());
            };
            const auto writeOne = [&](int i) {
                net.copies.on(i, [&] {
                    const std::unique_ptr<Document> doc = Document::loadBundle(net.copies.path(i));
                    if (!check(doc != nullptr, what + QStringLiteral(": opened"))) return;
                    const QString id = QStringLiteral("kept-%1").arg(written.size());
                    written << id;
                    if (canvas) {
                        const auto tile = doc->allKnownTileCoords().value(0);
                        Page* const page = doc->getOrCreateTile(tile.first, tile.second);
                        page->layer(0)->addStroke(line(id, 100));
                        places << QStringLiteral("%1,%2").arg(tile.first).arg(tile.second);
                        doc->markTileDirty(tile);
                    } else {
                        doc->addPage();
                        draw(*doc, id, 100, doc->pageCount() - 1);
                        places << doc->pageUuidAt(doc->pageCount() - 1);
                    }
                    check(doc->saveBundle(net.copies.path(i)), what + QStringLiteral(": saved"));
                });
                look(QStringLiteral("%1 on %2").arg(written.last()).arg(i));
            };
            net.server.fault = [&](const Request&) {
                const int n = random.bounded(60);
                return n == 0 ? Fault::BreakBefore : n == 1 ? Fault::BreakAfter : n == 2 ? Fault::HalfAnswer : n == 3 ? Fault::ShortAnswer
                    : n == 4 ? Fault::Busy : n == 5 ? Fault::Late : Fault::None;
            };
            bool nested = false;
            for (int round = 0; round < 8; ++round) {
                const int i = random.bounded(3);
                check(net.copies.edit(i, 3 + random.bounded(12)), what + QStringLiteral(": edited"));
                look(QStringLiteral("edited %1").arg(i));
                if (random.bounded(2)) writeOne(i);
                std::atomic<bool> stop{false};
                int steps = random.bounded(12);
                ServerSync::s_before = [&](const char*) {
                    if (nested || --steps != 0) return;
                    nested = true;
                    const int other = (i + 1 + random.bounded(2)) % 3;
                    if (random.bounded(4) == 0) stop = true;
                    writeOne(other);
                    net.sync(other);
                    look(QStringLiteral("synced %1 in between").arg(other));
                    nested = false;
                };
                const int whose = random.bounded(3) ? i : random.bounded(3);
                const Outcome outcome = net.sync(whose, [&](ServerSync::Options& o) { o.cancelled = &stop; });
                ServerSync::s_before = {};
                look(QStringLiteral("synced %1 %2").arg(whose).arg(QLatin1String(outcome.ok ? "" : "interrupted")));
            }
            net.server.fault = {};
            net.settle(3, what);
            const QStringList there = net.strokesOn(0);
            const NotebookContents contents = NotebookContents::read(net.copies.path(0));
            for (qsizetype n = 0; n < written.size(); ++n) {
                // The random edits may have deleted it later. Then somebody has noted that.
                if (there.contains(written[n])) continue;
                const QString file = net.file(0, QLatin1String(canvas ? "tiles/" : "pages/") + places[n] + QStringLiteral(".json"));
                bool noted = contents.deletedPlaces.contains(places[n]);
                for (const auto& entry : NotebookContents::json(file)["deleted"].toArray()) {
                    noted = noted || entry.toObject()["ids"].toArray().contains(written[n]);
                }
                check(noted, what + QStringLiteral(": lost ") + written[n] + QStringLiteral(" of ") + places[n]);
            }
        }
        WebDav::s_timeoutMs = timeout;
    }
};
