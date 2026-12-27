#pragma once

// ============================================================================
// AutoSaveTests - saving while the user goes on (alpha2, Phase 8)
// ============================================================================
// Run with: speedynote --test-autosave (debug-output builds)
//
// Whether a crash during a save loses anything is in BundleSaveTests.
// ============================================================================

#include "AutoSave.h"
#include "BundleSave.h"
#include "DeviceStore.h"
#include "Document.h"
#include "DocumentManager.h"
#include "DocumentSession.h"
#include "DocumentViewport.h"
#include "NotebookFile.h"
#include "NotebookHistory.h"
#include "NotebookLibrary.h"
#include "PageSnapshot.h"
#include "../MainWindow.h"
#include "../objects/TextBoxObject.h"
#include "../platform/BundleFile.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QRandomGenerator>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>

#include <functional>
#include <memory>

class AutoSaveTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<void()> fn; };
        const Test tests[] = {
            {"the file has what the page had", snapshots},
            {"a save holds what was there when it started", whileWriting},
            {"pages and tiles deleted during a save stay deleted", deletedMeanwhile},
            {"a failed save leaves everything to be saved", failed},
            {"what is being saved stays in memory", leavingMemory},
            {"recognized text that comes during a save", ocrMeanwhile},
            {"three seconds after the last change, or thirty after the first", when},
            {"it tries again until it works", retries},
            {"a notebook whose folder is gone isn't made anew", folderGone},
            {"new notebooks get a folder, and keep it", unnamed},
            {"empty ones leave nothing", blankOnes},
            {"getting a name moves the notebook", naming},
            {"without autosave", turnedOff},
            {"found again after a crash", foundAgain},
            {"a PDF opens with what was written on it", pdfAgain},
            {"deleted PDF pages come back after a save", pdfPagesBack},
            {"killed for real: only the last moments are lost", killed},
            {"the app: nothing is asked, problems are shown", app},
        };
        const AutoSave::Times times = AutoSave::times;
        AutoSave::times = {40, 400, 5, 40, 80};
        bool all = true;
        for (const Test& test : tests) {
            s_ok = true;
            QElapsedTimer time;
            time.start();
            test.fn();
            BundleSteps::before = nullptr;
            qDebug() << (s_ok ? "PASS:" : "FAIL:") << test.name << time.elapsed() << "ms";
            all = all && s_ok;
        }
        AutoSave::times = times;
        qDebug() << (all ? "All autosave tests passed" : "SOME AUTOSAVE TESTS FAILED");
        return all;
    }

    static constexpr AutoSave::Times kVictimTimes = {100, 400, 5, 40, 80};

    /// The process that killed() kills: writes on random pages, with pauses, and notes
    /// in another file when it wrote what.
    static int runVictim(const QString& path)
    {
        DeviceStore::setRoot(path + QStringLiteral("-device"));
        AutoSave::times = kVictimTimes;
        NotebookHistory::everyMs = 150;
        const auto doc = DocumentSession::open(Document::loadBundle(path));
        QFile log(path + QStringLiteral("-log"));
        if (!doc->document() || !log.open(QIODevice::Append)) {
            return 2;
        }
        // Killed while old versions are deleted, too
        const QString id = NotebookFile::read(path).id();
        const std::unique_ptr<QThread> thinning(QThread::create([id, path] {
            const QString folder = DeviceStore::folder(id, path, true) + QStringLiteral("/history");
            for (;;) {
                QThread::msleep(100);
                const QList<NotebookHistory::Point> points = NotebookHistory(id, path).points();
                if (points.size() > 30) {
                    NotebookHistory::dropUntil(folder, points.at(points.size() - 30).time);
                }
            }
        }));
        thinning->start();
        // Without a DocumentManager, which would write to the user's library
        Document* d = doc->document();
        QElapsedTimer sinceSave, sinceStroke;
        bool dirty = false;
        QFuture<void> saving;
        QRandomGenerator random = QRandomGenerator::securelySeeded();
        int pause = 0;
        bool soon = false;  // a page with changes wants to leave memory
        doc->setSaver([&soon] { return soon = true; });
        sinceStroke.start();
        for (;;) {
            if (sinceStroke.elapsed() >= pause) {
                const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                const int kind = random.bounded(40);
                if (kind == 0 && d->pageCount() < 60) {
                    d->insertPage(random.bounded(d->pageCount()));
                } else if (kind == 1) {
                    d->movePage(random.bounded(d->pageCount()), random.bounded(d->pageCount()));
                }
                const int page = random.bounded(d->pageCount());
                if (!d->page(page)) {
                    return 3;
                }
                drawOn(*d, page, id);
                log.write(QStringLiteral("%1 %2\n").arg(QDateTime::currentMSecsSinceEpoch()).arg(id).toLatin1());
                log.flush();
                if (kind == 2) {
                    d->evictPage(random.bounded(d->pageCount()));
                }
                pause = random.bounded(10) == 0 ? 200 : random.bounded(12);
                sinceStroke.restart();
                if (!dirty) sinceSave.restart();
                dirty = true;
            }
            if (d->isSaving() && saving.isFinished()) {
                if (!d->finishSaving()) {
                    return 4;
                }
                d->evictWaiting();
            }
            if (dirty && !d->isSaving()
                && (soon || sinceStroke.elapsed() >= AutoSave::times.idle || sinceSave.elapsed() >= AutoSave::times.most)) {
                saving = d->startSaving(path);
                if (!saving.isValid()) {
                    return 5;
                }
                dirty = soon = false;
            }
            QThread::msleep(1);
        }
    }

private:
    using DocPtr = std::unique_ptr<Document>;
    static inline bool s_ok = true;

    static bool check(bool condition, const QString& what)
    {
        if (!condition) {
            s_ok = false;
            qDebug().noquote() << "  FAILED:" << what;
        }
        return condition;
    }

    static bool waitFor(const std::function<bool()>& condition, int ms = 5000)
    {
        QElapsedTimer time;
        time.start();
        while (!condition() && time.elapsed() < ms) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            QThread::msleep(1);
        }
        return condition();
    }

    static VectorStroke stroke(const QString& id, QPointF at = QPointF(100, 100))
    {
        VectorStroke s;
        s.id = id;
        s.color = Qt::black;
        s.baseThickness = 4.0;
        for (int i = 0; i < 20; ++i) {
            StrokePoint point;
            point.pos = at + QPointF(i * 5, i * 3);
            point.pressure = 0.5;
            s.points.append(point);
        }
        s.updateBoundingBox();
        return s;
    }

    static void drawOn(Document& doc, int page, const QString& id)
    {
        doc.page(page)->activeLayer()->addStroke(stroke(id));
        doc.markPageDirty(page);
    }

    static void drawOnTile(Document& doc, int x, const QString& id)
    {
        doc.getOrCreateTile(x, 0)->activeLayer()->addStroke(stroke(id));
        doc.markTileDirty({x, 0});
    }

    static QString notebook(const QTemporaryDir& dir, bool edgeless, int count = 3)
    {
        const QString path = dir.filePath(edgeless ? QStringLiteral("canvas.snb") : QStringLiteral("pages.snb"));
        const DocPtr doc = Document::createNew(QStringLiteral("Test"), edgeless ? Document::Mode::Edgeless
                                                                                : Document::Mode::Paged);
        for (int i = 0; i < count; ++i) {
            if (edgeless) {
                drawOnTile(*doc, i, QStringLiteral("first-%1").arg(i));
            } else {
                if (i > 0) doc->addPage();
                drawOn(*doc, i, QStringLiteral("first-%1").arg(i));
            }
        }
        check(doc->saveBundle(path), "saved");
        return path;
    }

    static QStringList idsOnDisk(const QString& path, int index, bool edgeless = false)
    {
        const DocPtr doc = Document::loadBundle(path);
        const Page* page = !doc ? nullptr : edgeless ? doc->getTile(index, 0) : doc->page(index);
        QStringList ids;
        if (page) {
            for (const VectorStroke& s : page->layer(0)->strokes()) {
                ids.append(s.id);
            }
        }
        return ids;
    }

    /// Stops the thread that writes at its first step until this goes away.
    class Hold {
    public:
        Hold()
        {
            BundleSteps::before = [this, once = std::make_shared<std::atomic_bool>(false)](const QString&) {
                if (QThread::currentThread() != qApp->thread() && !once->exchange(true)) {
                    m_there.release();
                    m_go.acquire();
                }
                return true;
            };
        }
        ~Hold() { release(); }
        bool reached() { return m_there.tryAcquire(1, 5000); }
        void release() { if (!m_released) { m_released = true; m_go.release(); } }
    private:
        QSemaphore m_there, m_go;
        bool m_released = false;
    };

    /// Until this goes away, nothing can be written.
    struct Fail {
        Fail() { BundleSteps::before = [](const QString&) { return false; }; }
        ~Fail() { BundleSteps::before = nullptr; }
    };

    static QString folderOf(const QString& name)
    {
        return DocumentManager::unnamedFolder() + QLatin1Char('/') + name + QStringLiteral(".snb");
    }
    static QStringList unnamedFolders()
    {
        return QDir(DocumentManager::unnamedFolder()).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    }
    static bool inLibrary(const QString& path)
    {
        const QList<NotebookInfo> all = NotebookLibrary::instance()->recentNotebooks();
        return std::any_of(all.cbegin(), all.cend(), [&](const NotebookInfo& n) { return n.bundlePath == path; });
    }

    // ----- Document -----

    static void snapshots()
    {
        const auto same = [](QJsonObject file, QJsonObject page, const QString& what) {
            for (const char* field : {Revision::kNumber, Revision::kBy, Revision::kAt, Revision::kKnown}) {
                file.remove(QLatin1String(field));
                page.remove(QLatin1String(field));
            }
            // Through text and back, as numbers are kept in different ways
            page = QJsonDocument::fromJson(QJsonDocument(page).toJson()).object();
            check(file == page, what);
        };
        const DocPtr doc = Document::createNew(QStringLiteral("x"));
        Page* page = doc->page(0);
        page->unknown[QStringLiteral("future")] = 7;
        page->addLayer(QStringLiteral("Second"));
        page->layer(0)->addStroke(stroke(QStringLiteral("a")));
        page->layer(1)->addStroke(stroke(QStringLiteral("b")));
        page->layer(1)->unknown[QStringLiteral("glow")] = true;
        auto box = std::make_unique<TextBoxObject>();
        box->text = QStringLiteral("text");
        page->addObject(std::move(box));
        PageSnapshot snapshot = PageSnapshot::ofPage(*page);
        const QJsonObject before = page->toJson();
        page->layer(0)->strokes().first().points.first().pressure = 0.9;
        page->layer(1)->strokes().clear();
        same(QJsonDocument::fromJson(snapshot.toData()).object(), before, "later changes aren't in it");
        check(snapshot.fileState().revision.number == 1 && snapshot.fileState().content.ids.size() == 5, "one more revision");

        // What was deleted is noted, from one save to the next
        page->setFileState(snapshot.fileState());
        PageSnapshot next = PageSnapshot::ofPage(*page);
        const QJsonArray deleted = QJsonDocument::fromJson(next.toData()).object()
                                       .value(QStringLiteral("deleted")).toArray();
        check(deleted.size() == 1 && deleted.first().toObject().value(QStringLiteral("ids")).toArray()
                                         == QJsonArray{QStringLiteral("b")}, "with what is gone");
    }

    static void whileWriting()
    {
        for (const bool edgeless : {false, true}) {
            const QTemporaryDir dir;
            const QString path = notebook(dir, edgeless);
            const DocPtr doc = Document::loadBundle(path);
            const auto draw = [&](int i, const QString& id) {
                edgeless ? drawOnTile(*doc, i, id) : drawOn(*doc, i, id);
            };
            draw(0, QStringLiteral("before"));
            {
                Hold hold;
                QFuture<void> done = doc->startSaving(path);
                check(done.isValid() && hold.reached(), "it is being written");
                check(doc->isSaving() && !doc->modified && !doc->canStartSaving(), "and counts as saved");
                draw(0, QStringLiteral("during"));
                draw(1, QStringLiteral("elsewhere"));
                if (!edgeless) {
                    doc->addPage();
                } else {
                    drawOnTile(*doc, 9, QStringLiteral("new tile"));
                }
                hold.release();
                check(doc->finishSaving() && !doc->isSaving(), "it worked");
            }
            BundleSteps::before = nullptr;
            check(doc->modified, "the rest is still to be saved");
            check(idsOnDisk(path, 0, edgeless) == QStringList({QStringLiteral("first-0"), QStringLiteral("before")}),
                  "the file is as it was when the save started");
            check(idsOnDisk(path, 1, edgeless) == QStringList{QStringLiteral("first-1")}, "all files are");
            check(doc->saveBundle(path) && !doc->modified, "saved again");
            check(idsOnDisk(path, 0, edgeless).size() == 3 && idsOnDisk(path, 1, edgeless).size() == 2, "now all is there");
            const DocPtr again = Document::loadBundle(path);
            check(edgeless ? again->tileExistsOnDisk({9, 0}) : again->pageCount() == 4, "also what is new");
            check(!QFileInfo::exists(path + QLatin1Char('/') + QLatin1String(BundleSave::kFolder)), "nothing is left over");
        }
    }

    static void deletedMeanwhile()
    {
        for (const bool worked : {true, false}) {
            const QTemporaryDir dir;
            const QString path = notebook(dir, false);
            const QString canvasPath = notebook(dir, true);
            const DocPtr doc = Document::loadBundle(path);
            const DocPtr canvas = Document::loadBundle(canvasPath);
            const QString uuid = doc->pageUuidAt(1);
            drawOn(*doc, 1, QStringLiteral("x"));
            drawOnTile(*canvas, 1, QStringLiteral("x"));
            drawOnTile(*canvas, 5, QStringLiteral("new"));
            {
                BundleSteps::before = [worked](const QString& file) {
                    return worked || !file.endsWith(QLatin1String("complete.json"));
                };
                check(doc->startSaving(path).isValid() && canvas->startSaving(canvasPath).isValid(), "both start");
                doc->removePage(1);
                for (const int x : {1, 5}) {
                    canvas->getTile(x, 0)->activeLayer()->strokes().clear();
                    canvas->markTileDirty({x, 0});
                    canvas->removeTileIfEmpty(x, 0);
                }
                check(doc->finishSaving() == worked && canvas->finishSaving() == worked, "as expected");
                BundleSteps::before = nullptr;
            }
            check(doc->saveBundle(path) && canvas->saveBundle(canvasPath), "saved");
            check(!QFileInfo::exists(path + QStringLiteral("/pages/") + uuid + QStringLiteral(".json")), "the page's file is gone");
            check(QDir(canvasPath + QStringLiteral("/tiles")).entryList(QDir::Files)
                      == QStringList({QStringLiteral("0,0.json"), QStringLiteral("1,0.json"), QStringLiteral("2,0.json")})
                          + (worked ? QStringList(QStringLiteral("5,0.json")) : QStringList()), "those of tiles stay");
            for (const char* file : {"/tiles/1,0.json", worked ? "/tiles/5,0.json" : "/tiles/1,0.json"}) {
                QFile tile(canvasPath + QLatin1String(file));
                check(tile.open(QIODevice::ReadOnly), "to be read");
                const QJsonObject json = QJsonDocument::fromJson(tile.readAll()).object();
                check(json.value(QStringLiteral("empty")).toBool() && json.value(QStringLiteral("layers")).toArray().isEmpty()
                          && !json.value(QStringLiteral("deleted")).toArray().isEmpty(),
                      "and only say what was deleted");
            }
            check(Document::loadBundle(canvasPath)->tileIndexCount() == 2, "they don't count as tiles");
            check(Document::loadBundle(path)->pageCount() == 2, "nothing comes back");
            check(Document::loadBundle(canvasPath)->tileIndexCount() == 2, "on the canvas neither");
        }
    }

    static void failed()
    {
        for (const bool edgeless : {false, true}) {
            const QTemporaryDir dir;
            const QString path = notebook(dir, edgeless);
            const DocPtr doc = Document::loadBundle(path);
            if (edgeless) {
                drawOnTile(*doc, 0, QStringLiteral("x"));
                drawOnTile(*doc, 7, QStringLiteral("new"));
                doc->getTile(1, 0)->activeLayer()->strokes().clear();
                doc->removeTileIfEmpty(1, 0);
            } else {
                drawOn(*doc, 0, QStringLiteral("x"));
                doc->addPage();
                doc->removePage(1);
            }
            {
                const Fail fail;
                check(doc->startSaving(path).isValid() && !doc->finishSaving(), "it failed");
                check(doc->saveProblem() == Document::SaveProblem::Other && doc->modified, "and says so");
            }
            check(idsOnDisk(path, 0, edgeless).size() == 1, "nothing changed");
            check(doc->saveBundle(path), "the next one works");
            check(idsOnDisk(path, 0, edgeless).size() == 2, "with what was drawn");
            const DocPtr again = Document::loadBundle(path);
            check(edgeless ? again->tileIndexCount() == 3 && again->tileExistsOnDisk({7, 0})
                                 && !again->tileExistsOnDisk({1, 0})
                           : again->pageCount() == 3, "what is new and what was deleted");
        }
    }

    static void leavingMemory()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir, false, 4);
        DocumentManager manager;
        Document* doc = manager.loadDocument(path);
        drawOn(*doc, 0, QStringLiteral("x"));
        {
            Hold hold;
            check(doc->startSaving(path).isValid() && hold.reached(), "it is being written");
            doc->evictPage(0);
            check(doc->isPageLoaded(0), "so it stays");
            hold.release();
            check(doc->finishSaving(), "saved");
        }
        BundleSteps::before = nullptr;
        doc->evictWaiting();
        check(!doc->isPageLoaded(0), "then it goes");
        check(doc->page(0)->activeLayer()->strokes().size() == 2, "and comes back with everything");

        // Unsaved pages are saved in the background first
        drawOn(*doc, 1, QStringLiteral("y"));
        doc->evictPage(1);
        check(doc->isPageLoaded(1) && doc->isPageDirty(1), "not written on the way out");
        check(waitFor([&] { return !doc->isPageLoaded(1); }), "but soon after");
        check(!doc->modified && !QFileInfo::exists(path + QLatin1Char('/') + QLatin1String(Document::kUnsavedFolder)), "as a normal save");
        check(idsOnDisk(path, 1).size() == 2, "with everything");
        manager.closeDocument(doc);
        NotebookLibrary::instance()->removeFromRecent(path);
    }

    static void ocrMeanwhile()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir, false);
        const DocPtr doc = Document::loadBundle(path);
        drawOn(*doc, 0, QStringLiteral("x"));
        OcrTextBlock block;
        block.id = QStringLiteral("b");
        block.text = QStringLiteral("old");
        block.engineId = QStringLiteral("test");
        doc->page(0)->ocrTextBlocks = {block};
        {
            Hold hold;
            check(doc->startSaving(path).isValid() && hold.reached(), "it is being written");
            doc->page(0)->ocrTextBlocks.first().text = QStringLiteral("new");
            check(doc->savePageOcr(doc->pageUuidAt(0), doc->page(0)), "noted");
            hold.release();
            check(doc->finishSaving(), "saved");
        }
        BundleSteps::before = nullptr;
        const DocPtr again = Document::loadBundle(path);
        const auto blocks = again->page(0)->ocrTextBlocks;
        check(blocks.size() == 1 && blocks.first().text == QLatin1String("new"), "the later text counts");
    }

    // ----- When -----

    static void when()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir, false);
        DocumentManager manager;
        Document* doc = manager.loadDocument(path);
        int saves = 0;
        QObject::connect(&manager, &DocumentManager::documentAutoSaved, [&] { ++saves; });
        check(!waitFor([&] { return saves > 0; }, 120), "nothing without a change");
        drawOn(*doc, 0, QStringLiteral("a"));
        QElapsedTimer time;
        time.start();
        check(waitFor([&] { return saves == 1; }) && time.elapsed() >= 35, "after a pause");
        check(!doc->modified && idsOnDisk(path, 0).size() == 2, "it is saved");
        check(!waitFor([&] { return saves > 1; }, 120), "once");

        // Without a pause
        time.start();
        int strokes = 0;
        while (saves == 1 && time.elapsed() < 3000) {
            drawOn(*doc, 0, QStringLiteral("s%1").arg(++strokes));
            waitFor([] { return false; }, 10);
        }
        check(saves == 2 && time.elapsed() >= 380 && time.elapsed() < 1500,
              QStringLiteral("at the latest after a while: %1 ms, %2 strokes").arg(time.elapsed()).arg(strokes));

        // By hand
        drawOn(*doc, 1, QStringLiteral("hand"));
        check(manager.saveDocument(doc) && !waitFor([&] { return saves > 2; }, 120), "not again after a save by hand");
        // When the app loses the focus
        AutoSave::times.idle = 5000;
        drawOn(*doc, 1, QStringLiteral("focus"));
        manager.saveAllSoon();
        check(waitFor([&] { return saves == 3; }, 1000), "at once if need be");
        // And when it is closed
        drawOn(*doc, 1, QStringLiteral("close"));
        manager.saveAllSoon();
        manager.closeDocument(doc);
        AutoSave::times.idle = 40;
        check(idsOnDisk(path, 1).size() == 4, "closing waits for it");
        waitFor([] { return false; }, 60);
        NotebookLibrary::instance()->removeFromRecent(path);
    }

    static void retries()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir, false);
        DocumentManager manager;
        Document* doc = manager.loadDocument(path);
        QVector<Document::SaveProblem> told;
        QObject::connect(manager.autoSave(), &AutoSave::problemChanged,
                         [&](Document* d) { told << manager.autoSave()->problem(d); });
        int tries = 0;
        BundleSteps::before = [&tries](const QString&) { ++tries; return false; };
        drawOn(*doc, 0, QStringLiteral("a"));
        check(!manager.showsUnsaved(doc), "no asterisk for a moment");
        check(waitFor([&] { return !told.isEmpty(); }), "it failed");
        const int first = tries;
        drawOn(*doc, 0, QStringLiteral("b"));
        check(waitFor([&] { return tries >= first + 2; }), "and is tried again");
        check(told.size() == 1 && told.first() == Document::SaveProblem::Other && manager.showsUnsaved(doc), "told once");
        doc->finishSaving();
        BundleSteps::before = nullptr;
        check(waitFor([&] { return told.size() == 2; }) && told.last() == Document::SaveProblem::None, "until it works");
        check(!doc->modified && idsOnDisk(path, 0).size() == 3, "with everything");
        manager.closeDocument(doc);
        NotebookLibrary::instance()->removeFromRecent(path);
    }

    static void folderGone()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir, false);
        const QString away = dir.filePath(QStringLiteral("away"));
        DocumentManager manager;
        Document* doc = manager.loadDocument(path);
        drawOn(*doc, 0, QStringLiteral("a"));
        QDir().rename(path, away);
        check(waitFor([&] { return manager.autoSave()->problem(doc) == Document::SaveProblem::FolderGone; }), "noticed");
        check(!QFileInfo::exists(path), "no notebook with one page");
        check(!manager.saveDocument(doc) && !QFileInfo::exists(path), "by hand neither");
        QDir().rename(away, path);
        check(waitFor([&] { return !doc->modified; }), "when it is back, it is saved");
        doc->finishSaving();
        check(idsOnDisk(path, 0).size() == 2 && idsOnDisk(path, 2).size() == 1, "all of it");
        manager.closeDocument(doc);
        NotebookLibrary::instance()->removeFromRecent(path);
    }

    // ----- Without a name -----

    static void unnamed()
    {
        for (const bool edgeless : {false, true}) {
            QString path;
            {
                DocumentManager manager;
                Document* doc = edgeless ? manager.createEdgelessDocument() : manager.createDocument();
                Document* second = edgeless ? manager.createEdgelessDocument() : manager.createDocument();
                check(doc->name != second->name, "they have different names");
                check(manager.isUnnamed(doc) && unnamedFolders().isEmpty(), "no folder without content");
                edgeless ? drawOnTile(*doc, 0, QStringLiteral("a")) : drawOn(*doc, 0, QStringLiteral("a"));
                check(waitFor([&] { return !doc->modified && !doc->isSaving(); }), "saved");
                path = manager.documentPath(doc);
                check(path == folderOf(doc->name) && manager.isUnnamed(doc), "in a folder of its own: " + path);
                check(inLibrary(path) && doc->isLazyLoadEnabled(), "and in the launcher");
                manager.closeDocument(second);
                manager.closeDocument(doc);
            }
            check(unnamedFolders().size() == 1 && idsOnDisk(path, 0, edgeless) == QStringList{QStringLiteral("a")}, "closing keeps it");
            DocumentManager manager;
            Document* doc = manager.loadDocument(path);
            check(doc && manager.isUnnamed(doc) && !doc->isBlank(), "it can be opened again");
            edgeless ? drawOnTile(*doc, 1, QStringLiteral("b")) : drawOn(*doc, 0, QStringLiteral("b"));
            check(manager.saveAll() == 1 && !doc->modified, "saved before the app is ended");
            // Everything removed again
            if (edgeless) {
                for (const int x : {0, 1}) {
                    doc->getTile(x, 0)->activeLayer()->strokes().clear();
                    doc->markTileDirty({x, 0});
                    doc->removeTileIfEmpty(x, 0);
                }
            } else {
                doc->page(0)->activeLayer()->strokes().clear();
                doc->markPageDirty(0);
            }
            const QString id = doc->id;
            manager.closeDocument(doc);
            check(unnamedFolders().isEmpty() && !inLibrary(path), "an empty one goes away");
            check(!QFileInfo::exists(DeviceStore::root() + QLatin1Char('/') + id), "with everything about it");
        }
    }

    static void blankOnes()
    {
        const auto filesOfDevice = [] {
            QDirIterator it(DeviceStore::root(), QDir::Files, QDirIterator::Subdirectories);
            int count = 0;
            while (it.hasNext()) { it.next(); ++count; }
            return count;
        };
        const int before = filesOfDevice();
        DocumentManager manager;
        for (int i = 0; i < 50; ++i) {
            Document* doc = i % 2 ? manager.createEdgelessDocument() : manager.createDocument();
            if (i % 4 < 2) {
                manager.saveAll();
                doc->markModified();
                manager.saveAll();
            }
            manager.closeDocument(doc);
        }
        check(unnamedFolders().isEmpty() && filesOfDevice() == before, "nothing is left");
    }

    static void naming()
    {
        const QTemporaryDir dir;
        for (const bool edgeless : {false, true}) {
            DocumentManager manager;
            Document* doc = edgeless ? manager.createEdgelessDocument() : manager.createDocument();
            const QString id = doc->id;
            edgeless ? drawOnTile(*doc, 0, QStringLiteral("a")) : drawOn(*doc, 0, QStringLiteral("a"));
            check(waitFor([&] { return !doc->modified && !doc->isSaving(); }), "saved");
            const QString old = manager.documentPath(doc);
            NotebookLibrary::instance()->setStarred(old, true);
            const QString path = dir.filePath(edgeless ? QStringLiteral("c.snb") : QStringLiteral("p.snb"));
            {
                const Fail fail;
                check(!manager.saveDocumentAs(doc, path) && manager.documentPath(doc) == old, "failed");
            }
            check(QFileInfo::exists(old) && idsOnDisk(old, 0, edgeless).size() == 1, "all is as it was");
            QDir(path).removeRecursively();
            check(manager.saveDocumentAs(doc, path) && !manager.isUnnamed(doc) && doc->id == id, "it is the same one");
            check(!QFileInfo::exists(old) && !inLibrary(old) && inLibrary(path), "at its new place only");
            const auto stars = NotebookLibrary::instance()->starredNotebooks();
            check(std::any_of(stars.cbegin(), stars.cend(), [&](const NotebookInfo& n) { return n.bundlePath == path; }), "still starred");
            check(QDir(DeviceStore::root() + QLatin1Char('/') + id).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() == 1, "known once");
            // As before: elsewhere again makes a second notebook
            const QString other = path + QStringLiteral("-2.snb");
            check(manager.saveDocumentAs(doc, other) && doc->id != id && QFileInfo::exists(path), "a copy is another one");
            manager.closeDocument(doc);
            for (const QString& p : {path, other}) NotebookLibrary::instance()->removeFromRecent(p);
        }
        check(unnamedFolders().isEmpty(), "nothing is left");
    }

    static void turnedOff()
    {
        AutoSave::setOn(false);
        const QTemporaryDir dir;
        const QString path = notebook(dir, false);
        {
            DocumentManager manager;
            Document* doc = manager.loadDocument(path);
            drawOn(*doc, 0, QStringLiteral("a"));
            check(manager.showsUnsaved(doc) && !waitFor([&] { return !doc->modified; }, 200), "nothing is saved");
            doc->evictPage(0);
            check(!doc->isPageLoaded(0) && doc->modified, "pages still leave memory");
            manager.discardChanges(doc);
            manager.closeDocument(doc);
            check(idsOnDisk(path, 0).size() == 1, "and can be discarded");
            NotebookLibrary::instance()->removeFromRecent(path);

            Document* canvas = manager.createEdgelessDocument();
            check(manager.isOnlyTemporary(canvas) && canvas->isLazyLoadEnabled(), "a canvas has a folder for its tiles");
            drawOnTile(*canvas, 0, QStringLiteral("a"));
            canvas->evictTile({0, 0});
            check(!canvas->isTileLoaded({0, 0}), "which can leave memory");
            manager.discardChanges(canvas);
            manager.closeDocument(canvas);
            check(unnamedFolders().isEmpty(), "until it is discarded");
        }
        AutoSave::setOn(true);
        // One that was kept before is not deleted with later changes
        QString kept;
        {
            DocumentManager manager;
            Document* doc = manager.createDocument();
            drawOn(*doc, 0, QStringLiteral("a"));
            manager.saveAll();
            kept = manager.documentPath(doc);
            manager.closeDocument(doc);
            AutoSave::setOn(false);
            doc = manager.loadDocument(kept);
            drawOn(*doc, 0, QStringLiteral("b"));
            manager.discardChanges(doc);
            manager.closeDocument(doc);
            AutoSave::setOn(true);
        }
        check(idsOnDisk(kept, 0) == QStringList{QStringLiteral("a")}, "what was saved before stays");
        NotebookLibrary::instance()->removeFromRecent(kept);
        QDir(kept).removeRecursively();
    }

    static void foundAgain()
    {
        QString path;
        {
            DocumentManager manager;
            Document* doc = manager.createDocument();
            drawOn(*doc, 0, QStringLiteral("a"));
            manager.saveAll();
            path = manager.documentPath(doc);
            manager.closeDocument(doc);
        }
        NotebookLibrary::instance()->removeFromRecent(path);  // as if the app had crashed
        QDir().mkpath(folderOf(QStringLiteral("half")) + QStringLiteral("/assets/images"));
        DocumentManager::findUnnamed();
        check(inLibrary(path), "it is in the launcher");
        check(unnamedFolders() == QStringList{QFileInfo(path).fileName()}, "what never was one is gone");
        NotebookLibrary::instance()->removeFromRecent(path);
        QDir(path).removeRecursively();
    }

    static QString makePdf(const QString& path, int pages)
    {
        QPdfWriter writer(path);
        QPainter painter(&writer);
        for (int i = 0; i < pages; ++i) {
            if (i > 0) writer.newPage();
            painter.drawText(500, 500, QStringLiteral("page %1").arg(i));
        }
        return path;
    }

    static void pdfAgain()
    {
        const QTemporaryDir dir;
        const QString pdf = makePdf(dir.filePath(QStringLiteral("paper.pdf")), 3);
        QString path;
        {
            DocumentManager manager;
            Document* doc = manager.loadDocument(pdf);
            manager.closeDocument(doc);
            check(unnamedFolders().isEmpty() && DocumentManager::unnamedNotebookOf(pdf).isEmpty(), "looking at it leaves nothing");
            doc = manager.loadDocument(pdf);
            drawOn(*doc, 1, QStringLiteral("a"));
            check(waitFor([&] { return !doc->modified && !doc->isSaving(); }), "saved");
            path = manager.documentPath(doc);
            manager.closeDocument(doc);
        }
        check(!path.isEmpty() && DocumentManager::unnamedNotebookOf(pdf) == path, "it is found");
        const DocPtr doc = Document::loadBundle(path);
        check(doc && doc->isPdfLoaded() && doc->pageCount() == 3, "with its PDF");
        QDir().mkpath(dir.filePath(QStringLiteral("other")));
        const QString other = makePdf(dir.filePath(QStringLiteral("other/paper.pdf")), 1);
        check(DocumentManager::unnamedNotebookOf(other).isEmpty(), "not for another PDF of that name");
        NotebookLibrary::instance()->removeFromRecent(path);
        QDir(path).removeRecursively();
    }

    static void pdfPagesBack()
    {
        const QTemporaryDir dir;
        const QString pdf = makePdf(dir.filePath(QStringLiteral("paper.pdf")), 2);
        const QString path = dir.filePath(QStringLiteral("notes.snb"));
        DocumentManager manager;
        Document* doc = manager.loadDocument(pdf);
        doc->addPage();
        check(manager.saveDocumentAs(doc, path), "saved");
        const auto session = DocumentSession::of(doc);
        session->deletePages({0, 1});
        check(waitFor([&] { return !doc->modified && !doc->isSaving(); }), "saved without the PDF's pages");
        session->undo();
        check(doc->pageCount() == 3 && doc->isPdfPageAt(0) && doc->isPdfLoaded(), "undo brings them back, with the PDF");
        check(waitFor([&] { return !doc->modified && !doc->isSaving(); }), "saved");
        manager.closeDocument(doc);
        const DocPtr again = Document::loadBundle(path);
        check(again->pageCount() == 3 && again->isPdfLoaded(), "and they stay");
        NotebookLibrary::instance()->removeFromRecent(path);
    }

    // ----- Killed -----

    /// SPEEDYNOTE_KILLS: how often. The gate of the phase takes thousands.
    static QHash<QString, QByteArray> filesOf(const QString& path)
    {
        QHash<QString, QByteArray> files;
        QDirIterator it(path, {QStringLiteral("*.json")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QFile file(it.next());
            const QString name = QDir(path).relativeFilePath(it.filePath());
            if (name.startsWith(QLatin1Char('.'))) {
                continue;  // of a save; not hidden on Windows
            }
            check(file.open(QIODevice::ReadOnly), "read");
            files.insert(name, file.readAll());
        }
        return files;
    }

    /// Each version is complete, and that from when it was opened is as it was then.
    static int checkHistory(const QString& path, const QHash<QString, QByteArray>& opened)
    {
        DeviceStore::setRoot(path + QStringLiteral("-device"));
        const NotebookHistory history(NotebookFile::read(path).id(), path);
        const QList<NotebookHistory::Point> points = history.points();
        for (const NotebookHistory::Point& point : points) {
            const QJsonArray pages = history.mainFileAt(point.time).value(QStringLiteral("pages")).toArray();
            check(!pages.isEmpty(), "a version has a list of pages");
            for (const auto& page : pages) {
                const QString file = QStringLiteral("pages/%1.json").arg(page.toObject().value(QStringLiteral("id")).toString());
                check(!QJsonDocument::fromJson(history.at(point.time, file).value_or(QByteArray())).isEmpty(), "and all of them");
            }
        }
        const auto last = std::find_if(points.crbegin(), points.crend(), [](const NotebookHistory::Point& point) {
            return point.kind == NotebookHistory::Kind::Opened;
        });
        if (check(last != points.crend(), "there is one from when it was opened")) {
            for (auto it = opened.cbegin(); it != opened.cend(); ++it) {
                check(history.at(last->time, it.key()) == *it, "as it was then: " + it.key());
            }
        }
        DeviceStore::setRoot(QString());
        return static_cast<int>(points.size());
    }

    static void killed()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir, false, 5);
        const bool asked = qEnvironmentVariableIsSet("SPEEDYNOTE_KILLS");
        const int rounds = asked ? qEnvironmentVariableIntValue("SPEEDYNOTE_KILLS") : 12;
        qint64 most = 0;
        int unfinished = 0;
        int strokes = 0;
        int points = 0;
        QSet<QString> lost;
        for (int round = 0; round < rounds && s_ok; ++round) {
            const QHash<QString, QByteArray> before = filesOf(path);
            QProcess victim;
            victim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
            victim.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--test-autosave-victim"), path});
            check(victim.waitForStarted(), "started");
            QThread::msleep(900 + QRandomGenerator::global()->bounded(1200));
            check(victim.state() == QProcess::Running, "running until killed");
            const qint64 end = QDateTime::currentMSecsSinceEpoch();
            victim.kill();
            victim.waitForFinished();
            unfinished += QFileInfo::exists(path + QStringLiteral("/.saving")) ? 1 : 0;

            const DocPtr doc = Document::loadBundle(path);
            if (!check(doc != nullptr, "it opens")) {
                return;
            }
            QSet<QString> there;
            QSet<QString> pages;
            for (int i = 0; i < doc->pageCount(); ++i) {
                const Page* page = doc->page(i);
                if (!check(page, "every page is there")) {
                    return;
                }
                pages.insert(doc->pageUuidAt(i));
                for (const VectorStroke& s : page->activeLayer()->strokes()) {
                    check(!there.contains(s.id), "nothing is there twice");
                    there.insert(s.id);
                }
            }
            check(pages.size() == doc->pageCount(), "no page is listed twice");
            points += checkHistory(path, before);
            check(doc->recoveredPageCount() == 0, QStringLiteral("%1 pages weren't in the list").arg(doc->recoveredPageCount()));
            QFile log(path + QStringLiteral("-log"));
            check(log.open(QIODevice::ReadOnly), "noted");
            strokes = 0;
            while (!log.atEnd()) {
                const QList<QByteArray> line = log.readLine().trimmed().split(' ');
                const QString id = line.size() == 2 ? QString::fromLatin1(line.at(1)) : QString();
                if (id.size() < 36) continue;
                ++strokes;
                if (there.contains(id)) {
                    check(!lost.contains(id), "what was lost doesn't come back");
                } else if (!lost.contains(id)) {
                    lost.insert(id);
                    most = std::max(most, end - line.at(0).toLongLong());
                }
            }
        }
        // The longest wait, a save that is going on, and the one before that
        check(most < 3 * kVictimTimes.most, QStringLiteral("%1 ms were lost").arg(most));
        check(points > 3 * rounds, "earlier versions were kept");
        qDebug() << "  " << strokes << "strokes, killed" << rounds << "times," << unfinished
                 << "in the middle of a save. The oldest stroke that was lost was" << most << "ms old";
    }

    // ----- The app -----

    static void app()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir, false);
        MainWindow window;
        window.openFileInNewTab(path);
        auto* tabs = window.findChild<TabManager*>();
        auto* view = window.findChild<DocumentViewport*>();
        Document* doc = view ? view->document() : nullptr;
        if (!check(doc && tabs, "it is open")) {
            return;
        }
        drawOn(*doc, 0, QStringLiteral("a"));
        check(!tabs->isTabModified(0), "no asterisk: it is saved in a moment");
        BundleSteps::before = [](const QString&) { return false; };
        check(waitFor([&] { return view->pdfWarning().visible; }), "a problem is shown");
        check(!view->pdfWarning().saveProblem.isEmpty() && tabs->isTabModified(0), "with a reason");
        view->dismissPdfSourceWarning();
        check(view->pdfWarning().visible, "and stays");
        doc->finishSaving();
        BundleSteps::before = nullptr;
        check(waitFor([&] { return !view->pdfWarning().visible; }) && !tabs->isTabModified(0), "until it is saved");

        // No question, or this would wait for an answer
        drawOn(*doc, 0, QStringLiteral("b"));
        check(window.closeDocumentById(doc->id, false, path), "closed");
        check(idsOnDisk(path, 0).size() == 3, "with everything saved");
        NotebookLibrary::instance()->removeFromRecent(path);
    }
};
