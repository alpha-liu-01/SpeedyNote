#pragma once

// ============================================================================
// LauncherTests - notes folder and notebooks in the new UI, by clicking (beta1 Phase 2)
// ============================================================================
//
//   speedynote --test-app-launcher      (as --test-app-window; SN_TEST_PART as in AppShellTests)
//
// What happens on the disk in every unusual case is in NotesFolderTests. Here it is about
// what the user sees and can do, with real files below.
//
// SN_TEST_HOME=<folder for pictures>: only the first start with the settings and notebooks that
// an older version has left in this HOME. It changes them. Never with one's own.
// ============================================================================

#include "AppShellTests.h"
#include "Shelf.h"
#include "../../app/Notebooks.h"
#include "../../core/DeviceStore.h"
#include "../../library/DeletedNotebooks.h"
#include "../../library/NotesFolders.h"
#include "../../pdf/PdfProvider.h"
#include "../../platform/PlatformServices.h"

#include <QDirIterator>
#include <QElapsedTimer>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>

class LauncherTests {
    using Q = QuickHostTests;
    using Stage = AppWindowTests::Stage;
    using Shell = AppShellTests;

public:
    static bool runAllTests()
    {
        printf("\n=== The launcher of the new UI (beta1) ===\n");
        Q::s_failures = 0;
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        if (qEnvironmentVariableIsSet("SN_TEST_HOME")) {
            AppWindow::registerTypes();
            updated(qEnvironmentVariable("SN_TEST_HOME"));
            return Q::s_failures == 0;
        }
        QStandardPaths::setTestModeEnabled(true);
        AppWindow::registerTypes();
        if (qEnvironmentVariableIsSet("SN_TEST_PICTURES")) {
            pictures();
            QStandardPaths::setTestModeEnabled(false);
            return true;
        }
        const struct { const char* name; void (*run)(); } tests[] = {
            {"places", places}, {"names", names}, {"moving", moving}, {"dragging", dragging}, {"several", several},
            {"classification", classification}, {"penScroll", penScroll},
            {"deleting", deleting}, {"folders", folders}, {"marks", marks}, {"new", fresh}, {"first", firstFolder}, {"pdf", pdfs}, {"covers", covers}, {"old", old}, {"meanwhile", meanwhile},
            {"trouble", trouble}, {"inout", inOut}, {"others", others}, {"phone", phone}, {"export", exportPicker}, {"many", many},
        };
        const QStringList only = qEnvironmentVariable("SN_TEST_PART").split(QLatin1Char('+'), Qt::SkipEmptyParts);
        for (const auto& test : tests) {
            if (!only.isEmpty() && !only.contains(QLatin1String(test.name))) {
                continue;
            }
            printf(" %s\n", test.name);
            SettingsFile settings;
            const QTemporaryDir folder;
            s_root = folder.filePath(QStringLiteral("notes"));
            QDir().mkpath(s_root);
            Settings::set(Option::welcomed, true);
            Settings::set(Option::look, QStringLiteral("light"));
            ToolState::instance().load();  // a dark system has light pens
            Settings::set(Option::style, QStringLiteral("adwaita"));
            Settings::set(Option::controlSize, QStringLiteral("dense"));
            Settings::set(Option::restoreTabs, false);
            Settings::set(Option::notesFolders, QStringList{s_root});
            Settings::set(Option::librarySort, QStringLiteral("name"));
            DeletedNotebooks::testFolder = folder.filePath(QStringLiteral("deleted"));
            QStringList before;
            for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
                before += book.bundlePath;
            }
            NotebookLibrary::instance()->changeSeveral({}, before);
            // Sandboxed tests can exercise removal and undo without the system recycle bin.
            const bool localBin = (test.run == folders || test.run == deleting) && qEnvironmentVariableIsSet("SN_TEST_LOCAL_BIN");
            if (localBin) {
                TestBin bin;
                PlatformServices::replace(&bin);
                test.run();
                PlatformServices::replace(nullptr);
            } else {
                test.run();
            }
            NotesFolders::instance().finish();
        }
        DeletedNotebooks::testFolder.clear();
        QStandardPaths::setTestModeEnabled(false);
        printf("%s\n", Q::s_failures ? "=== The launcher: FAILED ===" : "=== The launcher: PASSED ===");
        return Q::s_failures == 0;
    }

private:
    struct TestBin final : PlatformServices {
        QTemporaryDir trash;
        bool recycle(const QString& path) override
        {
            return trash.isValid() && QDir().rename(path, trash.filePath(QFileInfo(path).fileName()));
        }
    };

    static inline QString s_root;

    static void check(bool ok, const char* what) { Q::check(ok, what); }
    static QString at(const char* path) { return s_root + QLatin1Char('/') + QString::fromUtf8(path); }
    static bool there(const char* path) { return QFileInfo::exists(at(path)); }
    static LibraryModel& library(Stage& stage) { return *stage.app.findChild<LibraryModel*>(); }
    static Shelf& shelf(Stage& stage) { return *stage.app.findChild<Shelf*>(); }

    /// Waits for what happens in the background, at most @p ms
    template <typename Done>
    static bool wait(Done done, int ms = 5000)
    {
        QElapsedTimer time;
        time.start();
        while (!done() && time.elapsed() < ms) {
            Q::pump(20);
        }
        return done();
    }

    static void make(const char* path, bool canvas = false, int pages = 1)
    {
        const QString file = at(path);
        QDir().mkpath(QFileInfo(file).path());
        const std::unique_ptr<Document> doc = Document::createNew(QFileInfo(file).completeBaseName(), canvas ? Document::Mode::Edgeless : Document::Mode::Paged);
        for (int i = 1; i < pages; ++i) {
            doc->addPage();
        }
        check(doc->saveBundle(file), "a notebook for the test");
    }
    static void look(Stage& stage)
    {
        NotesFolders::instance().look();
        bool seen = false;
        const auto connection = QObject::connect(&NotesFolders::instance(), &NotesFolders::changed, [&seen] { seen = true; });
        wait([&seen] { return seen; }, 400);
        QObject::disconnect(connection);
        Q::pump(100);
        Q_UNUSED(stage);
    }

    static QStringList shown(Stage& stage)
    {
        QStringList names;
        for (int i = 0; i < library(stage).count(); ++i) {
            names += library(stage).data(library(stage).index(i), LibraryModel::NameRole).toString();
        }
        return names;
    }
    static QStringList tree(Stage& stage)
    {
        QStringList names;
        const QAbstractItemModel* model = library(stage).tree();
        for (int i = 0; i < model->rowCount(); ++i) {
            const QVariantMap folder = model->data(model->index(i, 0)).toMap();
            names += QString(folder.value(QStringLiteral("depth")).toInt(), QLatin1Char('-')) + folder.value(QStringLiteral("name")).toString()
                + QLatin1Char(' ') + folder.value(QStringLiteral("count")).toString();
        }
        return names;
    }
    static QQuickItem* book(Stage& stage, const char* name)
    {
        QQuickItem* books = Shell::find(stage, "books");
        for (QQuickItem* item : books->property("contentItem").value<QQuickItem*>()->childItems()) {
            if (item->isVisible() && item->property("name").toString() == QLatin1String(name) && item->property("path").isValid()) {
                return item;
            }
        }
        return nullptr;
    }
    static bool menu(Stage& stage, const char* name, const char* entry)
    {
        QQuickItem* item = book(stage, name);
        if (!item || !stage.click(Q::Stage::find(item, QLatin1String("more")))) {
            return false;
        }
        return choose(stage, "bookMenu", entry);
    }
    /// An entry of a menu, by what it says
    static bool choose(Stage& stage, const char* where, const char* entry)
    {
        Q::pump(60);
        QQuickItem* list = Shell::find(stage, where);
        const QVariantList entries = list ? list->property("entries").toList() : QVariantList();
        for (int i = 0; i < entries.size(); ++i) {
            if (entries[i].toMap().value(QStringLiteral("key")).toString() == QLatin1String(entry)) {
                return stage.click(where, qPrintable(QStringLiteral("entry%1").arg(i)));
            }
        }
        return false;
    }
    static void type(Stage& stage, const QString& text)
    {
        if (QQuickItem* field = Shell::top(stage) ? Q::Stage::find(Shell::top(stage), QLatin1String("answer")) : nullptr) {
            field->setProperty("text", text);
            Q::pump(60);
        }
    }
    static bool ok(Stage& stage, const char* button = "ok")
    {
        const bool clicked = Shell::clickIn(stage, Shell::top(stage), button);
        Q::pump(100);
        return clicked;
    }
    static QString wrong(Stage& stage)
    {
        const QQuickItem* label = Shell::top(stage) ? Q::Stage::find(Shell::top(stage), QLatin1String("wrong")) : nullptr;
        return label ? label->property("text").toString() : QString();
    }
    static bool idle(Stage& stage) { return wait([&stage] { return stage.app.talk().work().isEmpty(); }); }

    // ===== What is shown =====

    static void places()
    {
        make("Physics/Optics.snb");
        make("Physics/Lab/Pendulum.snb", false, 3);
        make("Physics/Lab/Spring 10.snb");
        make("Physics/Lab/Spring 9.snb");
        make("Home/Kitchen.snb", true);
        make("Meeting.snb");
        QDir().mkpath(at("Empty"));
        Stage stage;
        check(wait([&] { return library(stage).count() == 6; }), "all that is in the folder");
        check(tree(stage) == QStringList({QStringLiteral("Empty 0"), QStringLiteral("Home 1"), QStringLiteral("Physics 4")}), "folders at the side, with how many there are");
        const QString physics = LibraryModel::placeOf(at("Physics")), lab = LibraryModel::placeOf(at("Physics/Lab"));
        stage.click("tree", physics);
        check(library(stage).place() == physics && shown(stage) == QStringList(QStringLiteral("Optics")), "a folder shows what is directly in it");
        check(stage.click("tile Lab") && library(stage).place() == lab, "a folder in it is a tile");
        check(shown(stage) == QStringList({QStringLiteral("Pendulum"), QStringLiteral("Spring 9"), QStringLiteral("Spring 10")}), "by name, and numbers as numbers");
        check(tree(stage).contains(QStringLiteral("-Lab 3")), "the tree opens to where one is");
        check(library(stage).way().size() == 2 && library(stage).title() == QLatin1String("Lab"), "the way there");
        check(stage.app.back() && library(stage).place() == physics && stage.app.back() && library(stage).place() == QLatin1String("all") && !stage.app.back(), "and back");
        library(stage).setText(QStringLiteral("spring 1"));
        Q::pump(50);
        check(shown(stage) == QStringList(QStringLiteral("Spring 10")), "found, whatever the place");
        library(stage).setText(QStringLiteral("lab"));
        Q::pump(50);
        check(library(stage).insideCount() == 1, "folders, too");
        library(stage).setText({});
        stage.click("asList");
        Q::pump(100);
        check(library(stage).isList() && book(stage, "Meeting") && book(stage, "Meeting")->height() < 80, "as a list");
        stage.click("asList");
        Q::pump(100);
        check(book(stage, "Meeting") && book(stage, "Meeting")->height() > 150, "and as covers");
        stage.click("sort");
        check(library(stage).sort() == QLatin1String("date"), "the newest first");
        check(library(stage).data(library(stage).index(0), LibraryModel::PagesRole).isValid(), "with its pages");

        // By others, while one looks
        NotesFolders::everyMs = 100;
        NotesFolders::instance().setWatching(true);
        QFile::rename(at("Physics/Lab"), at("Home/Labor"));
        check(wait([&] { return tree(stage).contains(QStringLiteral("Home 4")); }), "somebody else has moved a folder");
        check(NotebookLibrary::instance()->find(at("Home/Labor/Pendulum.snb")) && library(stage).count() == 6, "and its notebooks are the same");
        NotesFolders::instance().setWatching(false);
        NotesFolders::everyMs = 4000;
    }

    // ===== Names =====

    static void names()
    {
        make("One.snb");
        make("Two.snb");
        Stage stage;
        wait([&] { return library(stage).count() == 2; });
        check(menu(stage, "One", "rename") && Shell::sheet(stage) == QLatin1String("text"), "the menu of a notebook asks for a name");
        type(stage, QStringLiteral("two"));
        check(!wrong(stage).isEmpty(), "one that exists is wrong, whatever the capitals");
        ok(stage);
        check(there("One.snb"), "and can't be taken");
        check(Shell::sheet(stage) == QLatin1String("text"), "the sheet stays open");
        type(stage, QStringLiteral("Chapter 1/2"));
        check(wrong(stage).isEmpty() && ok(stage) && Shell::sheet(stage).isEmpty(), "another one can");
        check(wait([&] { return there("Chapter 1_2.snb"); }) && !there("One.snb"), "the file is called like it");
        check(wait([&] { return shown(stage).contains(QStringLiteral("Chapter 1/2")); }), "and the launcher shows what was typed");

        // An open one
        stage.app.openNotebook(at("Two.snb"));
        Q::pump(300);
        AppShellTests::tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        Document* doc = stage.notebook();
        stage.app.giveName();
        Q::pump(100);
        type(stage, QStringLiteral("Zwei"));
        ok(stage);
        check(wait([&] { return there("Zwei.snb"); }) && !there("Two.snb") && stage.notebook() == doc, "an open one is renamed and stays open");
        check(stage.app.tabs() == QStringList(QStringLiteral("Zwei")) && stage.app.canUndo(), "with its undo steps");
        stage.write({400, 500}, {600, 530});
        stage.app.run(QStringLiteral("file.save"));
        check(doc->bundlePath() == at("Zwei.snb") && !stage.app.documents().hasUnsavedChanges(doc) && !there("Two.snb"), "and is saved there");
    }

    // ===== Moving =====

    static void moving()
    {
        make("One.snb");
        make("Two.snb");
        make("Physics/One.snb");
        Stage stage;
        wait([&] { return library(stage).count() == 3; });
        library(stage).setPlace(QStringLiteral("all"));
        const QString physics = LibraryModel::placeOf(at("Physics"));
        check(menu(stage, "Two", "move") && Shell::sheet(stage) == QLatin1String("moveTo"), "the menu asks for a folder");
        check(stage.click("targets", physics), "which is a tap");
        check(wait([&] { return there("Physics/Two.snb"); }) && !there("Two.snb") && idle(stage), "it is there now");
        Q::pump(60);
        check(stage.app.talk().canUndo() && stage.click("undoTold"), "Undo");
        check(wait([&] { return there("Two.snb"); }) && !there("Physics/Two.snb"), "moves it back");

        idle(stage);
        shelf(stage).moveTo({at("One.snb")}, physics);
        check(wait([&] { return there("Physics/One 2.snb"); }) && idle(stage), "a name that is taken gets a number");
        Q::pump(60);
        check(stage.app.talk().told().contains(QLatin1String("One 2")), "and the message says so");
        stage.app.talk().undo();
        check(wait([&] { return there("One.snb"); }), "back under its old name");
        idle(stage);

        // Open, on the same disk
        stage.app.openNotebook(at("Two.snb"));
        Q::pump(300);
        Document* doc = stage.notebook();
        shelf(stage).moveTo({at("Two.snb")}, physics);
        Q::pump(100);
        check(there("Physics/Two.snb") && stage.notebook() == doc && doc->bundlePath() == at("Physics/Two.snb"), "an open one stays open");
        // Open, to another one
        NotebookMover::testOtherDisk = true;
        AppShellTests::tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        shelf(stage).moveTo({at("Physics/Two.snb")}, LibraryModel::placeOf(s_root));
        check(wait([&] { return there("Two.snb"); }) && idle(stage) && !there("Physics/Two.snb"), "to another disk it is closed for that");
        Q::pump(300);
        check(stage.app.tabs().size() == 1 && stage.notebook() && stage.notebook()->bundlePath() == at("Two.snb"), "and is open again");
        check(stage.notebook() && !stage.notebook()->page(0)->activeLayer()->strokes().isEmpty(), "with what was written");
        NotebookMover::testOtherDisk = false;

        // A new folder for them
        stage.app.showLauncher();
        Q::pump(400);
        menu(stage, "One", "move");
        Shell::clickIn(stage, Shell::top(stage), "newFolder");
        Q::pump(300);
        type(stage, QStringLiteral("physics"));
        check(!wrong(stage).isEmpty(), "a folder that exists");
        type(stage, QStringLiteral("Chemistry"));
        ok(stage);
        check(wait([&] { return there("Chemistry") && QDir(at("Chemistry")).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() == 1; }), "a new one gets them at once");
    }

    static void dragging()
    {
        make("One.snb");
        make("Two.snb");
        make("Three.snb");
        make("Physics/Four.snb");
        Stage stage;
        wait([&] { return library(stage).count() == 4; });
        library(stage).setPlace(QStringLiteral("all"));
        Q::pump(300);
        const QString physics = LibraryModel::placeOf(at("Physics"));
        const auto drag = [&](const char* name, bool drop) {
            const QQuickItem* from = book(stage, name);
            const QQuickItem* to = stage.in("tree", physics);
            if (!from || !to) {
                return false;
            }
            const QPointF a = from->mapToScene(QPointF(from->width() / 2, 60)), b = to->mapToScene(QPointF(80, to->height() / 2));
            mouse(stage, QEvent::MouseButtonPress, a);
            for (int i = 1; i <= 10; ++i) {
                mouse(stage, QEvent::MouseMove, a + (b - a) * i / 10.0);
                Q::pump(15);
            }
            const bool marked = to->property("over").toBool();
            mouse(stage, QEvent::MouseMove, drop ? b : QPointF(900, 700));
            Q::pump(15);
            mouse(stage, QEvent::MouseButtonRelease, drop ? b : QPointF(900, 700));
            Q::pump(200);
            return marked;
        };
        check(drag("One", false) && there("One.snb"), "let go elsewhere it stays");
        check(drag("One", true), "the folder below shows that it takes it");
        check(wait([&] { return there("Physics/One.snb"); }) && !there("One.snb"), "a notebook dragged onto a folder is in it");
        idle(stage);
        library(stage).pick(at("Two.snb"));
        library(stage).pick(at("Three.snb"));
        Q::pump(300);
        drag("Two", true);
        check(wait([&] { return there("Physics/Two.snb") && there("Physics/Three.snb"); }) && !library(stage).isPicking(), "all of the chosen ones, if it is one of them");
        idle(stage);
    }
    static void mouse(Stage& stage, QEvent::Type type, QPointF to)
    {
        Q::mouse(stage, type, to, type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton);
    }

    static void several()
    {
        for (const char* name : {"A.snb", "B.snb", "C.snb", "D.snb"}) {
            make(name);
        }
        make("Physics/E.snb");
        Stage stage;
        wait([&] { return library(stage).count() == 5; });
        library(stage).setPlace(QStringLiteral("all"));
        menu(stage, "A", "pick");
        check(library(stage).isPicking() && Shell::find(stage, "several")->isVisible(), "choosing several");
        stage.click(book(stage, "B"));
        stage.click(book(stage, "C"));
        check(library(stage).picked().size() == 3 && stage.app.page() == QLatin1String("launcher"), "a tap chooses, and opens nothing");
        stage.click(book(stage, "C"));
        check(library(stage).picked().size() == 2, "or not");
        stage.click("marksOfPicked");
        Q::pump(300);
        Shell::clickIn(stage, Shell::top(stage), "mark5");
        check(NotebookLibrary::instance()->find(at("A.snb"))->marks == QList<int>{5} && NotebookLibrary::instance()->find(at("B.snb"))->marks == QList<int>{5}, "a mark for all of them");
        stage.app.back();
        Q::pump(300);
        stage.click("movePicked");
        Q::pump(300);
        stage.click("targets", LibraryModel::placeOf(at("Physics")));
        check(wait([&] { return there("Physics/A.snb") && there("Physics/B.snb"); }) && !library(stage).isPicking(), "moved together");
        idle(stage);
        Q::pump(60);
        stage.app.talk().undo();
        check(wait([&] { return there("A.snb") && there("B.snb"); }), "and back together");
        idle(stage);
        library(stage).pick(at("C.snb"));
        Q::pump(400);
        stage.click("pickAll");
        check(library(stage).picked().size() == 5, "all");
        check(stage.app.back() && !library(stage).isPicking(), "back ends it");
    }

    // ===== Deleting =====

    static void deleting()
    {
        make("One.snb");
        make("Two.snb");
        make("Three.snb");
        Stage stage;
        wait([&] { return library(stage).count() == 3; });
        library(stage).setPlace(QStringLiteral("all"));
        menu(stage, "One", "delete");
        check(library(stage).count() == 2 && there("One.snb") && stage.app.talk().canUndo(), "gone from the launcher, but not from the disk");
        stage.click("undoTold");
        check(library(stage).count() == 3 && there("One.snb"), "Undo");
        menu(stage, "One", "delete");
        menu(stage, "Two", "delete");
        check(wait([&] { return !there("One.snb"); }) && there("Two.snb"), "the next one ends the time for the first");
        stage.app.talk().forget();
        check(wait([&] { return !there("Two.snb"); }), "the time is over");
        check(wait([&] { return !NotebookLibrary::instance()->find(at("Two.snb")); }), "and nobody knows it any more");

        // Open, and not saved
        stage.app.openNotebook(at("Three.snb"));
        Q::pump(300);
        AppShellTests::tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        shelf(stage).remove({at("Three.snb")});
        Q::pump(200);
        check(stage.app.tabs().isEmpty() && library(stage).count() == 0, "an open one is closed");
        stage.app.talk().undo();
        const auto doc = Document::loadBundle(at("Three.snb"));
        check(doc && !doc->page(0)->activeLayer()->strokes().isEmpty(), "and has what was written if it comes back");
        shelf(stage).remove({at("Three.snb")});
        shelf(stage).finish();
        check(!there("Three.snb"), "ending the app doesn't bring it back");
    }

    // ===== Folders =====

    static void folders()
    {
        make("Physics/Optics.snb");
        make("Physics/Lab/Pendulum.snb");
        make("Meeting.snb");
        Stage stage;
        wait([&] { return library(stage).count() == 3; });
        stage.click("head folder-add");
        Q::pump(300);
        type(stage, QStringLiteral("Chemistry"));
        ok(stage);
        check(there("Chemistry") && wait([&] { return tree(stage).size() == 2; }), "a new folder is seen at once");
        library(stage).setPlace(LibraryModel::placeOf(at("Physics")));
        stage.app.openNotebook(at("Physics/Optics.snb"));
        Q::pump(300);
        AppShellTests::tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        Document* doc = stage.notebook();
        stage.app.showLauncher();
        Q::pump(400);
        stage.click("folderMore");
        check(choose(stage, "folderMenu", "rename"), "the menu of a folder");
        type(stage, QStringLiteral("Physik"));
        ok(stage);
        Q::pump(200);
        check(there("Physik/Lab/Pendulum.snb") && !there("Physics"), "renamed with everything in it");
        check(library(stage).place() == LibraryModel::placeOf(at("Physik")) && shown(stage) == QStringList(QStringLiteral("Optics")), "one is still in it");
        check(doc->bundlePath() == at("Physik/Optics.snb") && stage.app.tabs().size() == 1, "an open notebook knows");
        look(stage);
        check(NotebookLibrary::instance()->all().size() == 3, "none is lost or doubled");

        QFile other(at("Physik/list.txt"));
        check(other.open(QIODevice::WriteOnly) && other.write("x") == 1, "another file");
        other.close();
        shelf(stage).removeFolder(LibraryModel::placeOf(at("Physik")));
        check(wait([&] { return Shell::sheet(stage) == QLatin1String("question"); }), "with something in it, it asks");
        const QString text = stage.app.talk().sheet().value(QStringLiteral("text")).toString();
        check(text.contains(QLatin1Char('2')) && text.contains(QLatin1Char('1')), "and says what");
        stage.app.talk().answer(0);
        Q::pump(200);
        check(!tree(stage).join(QString()).contains(QLatin1String("Physik")) && stage.app.tabs().isEmpty() && there("Physik"), "gone from the launcher");
        stage.app.talk().undo();
        Q::pump(100);
        check(tree(stage).join(QString()).contains(QLatin1String("Physik")), "Undo");
        shelf(stage).removeFolder(LibraryModel::placeOf(at("Physik")));
        wait([&] { return Shell::sheet(stage) == QLatin1String("question"); });
        stage.app.talk().answer(0);
        Q::pump(100);
        stage.app.talk().forget();
        check(wait([&] { return !there("Physik"); }) && wait([&] { return NotebookLibrary::instance()->all().size() == 1; }), "then it goes with everything");
        shelf(stage).removeFolder(LibraryModel::placeOf(at("Chemistry")));
        check(wait([&] { return tree(stage).isEmpty(); }) && Shell::sheet(stage).isEmpty(), "an empty one without a question");
        stage.app.talk().forget();
        check(wait([&] { return !there("Chemistry"); }), "and it goes");

        // Another notes folder
        const QString second = QFileInfo(s_root).path() + QStringLiteral("/second");
        QDir().mkpath(second + QStringLiteral("/Work"));
        NotesFolders::setRoots({s_root, second});
        check(wait([&] { return tree(stage).size() == 2; }), "two notes folders are the top of the tree");
        QDir(second).removeRecursively();
        look(stage);
        check(wait([&] {
            const QAbstractItemModel* model = library(stage).tree();
            return model->rowCount() == 2 && !model->data(model->index(1, 0)).toMap().value(QStringLiteral("there")).toBool();
        }), "one that isn't there is still shown");
        shelf(stage).dropRoot(second);
        check(NotesFolders::roots() == QStringList(s_root), "until it is removed");
    }

    // ===== Marks =====

    static void marks()
    {
        make("One.snb");
        make("Two.snb");
        Stage stage;
        wait([&] { return library(stage).count() == 2; });
        library(stage).setPlace(QStringLiteral("all"));
        stage.app.run(QStringLiteral("file.export"));
        check(!stage.app.talk().isOpen(), "with nothing chosen a key does nothing");
        library(stage).pick(at("One.snb"));
        for (const auto& [action, sheet] : {std::pair{"file.export", "give"}, {"file.move", "moveTo"}, {"file.marks", "marks"}, {"file.rename", "text"}}) {
            library(stage).stopPicking();
            library(stage).pick(at("One.snb"));
            stage.app.run(QLatin1String(action));
            Q::pump(100);
            check(Shell::sheet(stage) == QLatin1String(sheet), action);
            stage.app.talk().close();
            Q::pump(300);
        }
        library(stage).stopPicking();
        stage.click(Q::Stage::find(book(stage, "One"), QLatin1String("more")));
        Q::pump(100);
        check(stage.click("bookMenu", "mark1") && stage.click("bookMenu", "mark4"), "marks are in the menu");
        QQuickItem* menu = Shell::find(stage, "bookMenu");
        const QRectF free = book(stage, "Two")->mapRectToScene(QRectF(8, 8, 60, 60));
        check(!menu->mapRectToScene(menu->boundingRect()).intersects(free), "the menu leaves the other notebook free");
        Q::click(stage, free.center());
        Q::pump(300);
        check(stage.app.panel().isEmpty() && stage.app.page() == QLatin1String("launcher") && !library(stage).isPicking(), "a tap beside it only closes it");
        const auto inFile = [](const char* name) { return NotebookFile::marksOf(NotebookFile::read(at(name)).json); };
        check(wait([&] { return inFile("One.snb") == QList<int>({1, 4}); }), "they are in the notebook");
        check(wait([&] { return !NotebookLibrary::instance()->find(at("One.snb"))->marksHere; }), "so not only here");
        stage.app.openNotebook(at("Two.snb"));
        Q::pump(300);
        shelf(stage).toggleMark({at("Two.snb")}, 1);
        stage.app.documents().saveAll();
        check(inFile("Two.snb") == QList<int>{1}, "of an open one, too");
        stage.app.showLauncher();
        Q::pump(400);
        stage.click("tree", "place mark:1");
        check(shown(stage).size() == 2 && library(stage).title() == LibraryModel::markName(1), "a mark at the side shows its notebooks");
        stage.click("nameMark");
        Q::pump(300);
        type(stage, QStringLiteral("Exam"));
        ok(stage);
        check(library(stage).title() == QLatin1String("Exam"), "it can have a name");
        shelf(stage).toggleMark({at("One.snb"), at("Two.snb")}, 1);
        Q::pump(50);
        check(library(stage).count() == 0 && !NotebookLibrary::instance()->find(at("Two.snb"))->marks.contains(1), "taken off");
        shelf(stage).toggleMark({at("One.snb")}, 3);
        check(NotebookLibrary::instance()->find(at("One.snb"))->isStarred && LibraryModel::markName(3) == QCoreApplication::translate("LibraryModel", "Starred"), "yellow is the star");
        shelf(stage).finish();
    }

    static void classification()
    {
        make("One.snb");
        make("Two.snb");
        Stage stage;
        LibraryModel& model = library(stage);
        const QString one = at("One.snb"), two = at("Two.snb");
        wait([&] { return model.count() == 2; });
        model.setPlace(QStringLiteral("all"));
        check(menu(stage, "One", "marks") && Shell::sheet(stage) == QLatin1String("marks"), "classify one notebook from its menu");
        Q::pump(300);
        check(Shell::clickIn(stage, Shell::top(stage), "rate4"), "choose four stars");
        check(Shell::clickIn(stage, Shell::top(stage), "category") && Shell::sheet(stage) == QLatin1String("text"), "enter a category");
        type(stage, QStringLiteral("  Research  "));
        ok(stage);
        ok(stage, "done");
        Q::pump(300);
        check(model.data(model.index(0), LibraryModel::CategoryRole).toString() == QStringLiteral("Research")
                  && model.data(model.index(0), LibraryModel::RatingRole).toInt() == 4, "the notebook has a category and rating");
        const QVariantMap both = model.classificationOf({one, two});
        check(both.value(QStringLiteral("mixed")).toBool() && both.value(QStringLiteral("rating")).toInt() == -1,
              "mixed values are not shown as a common choice");
        check(stage.click("tree", "showCategories") && Shell::sheet(stage) == QLatin1String("categories"), "browse categories");
        Q::pump(300);
        check(Shell::clickIn(stage, Shell::top(stage), "category:Research") && shown(stage) == QStringList(QStringLiteral("One")),
              "a category shows just its notebooks");
        model.setText(QStringLiteral("research"));
        check(model.count() == 1, "search matches a category");
        model.setText({});
        shelf(stage).setCategory({one, two}, QStringLiteral("Research"));
        check(model.count() == 2, "assign the category in bulk");
        model.setPlace(QStringLiteral("rating:4"));
        check(shown(stage) == QStringList(QStringLiteral("One")), "filter by rating");
        shelf(stage).setRating({one, two}, 5);
        check(model.count() == 0 && model.hasCategories(), "the rating filter updates without clearing the category");
        check(model.up(true) && model.place() == QLatin1String("marks"), "back to the phone's marks page");
        model.setPlace(QStringLiteral("category:Research"));
        shelf(stage).setCategory({one, two}, {});
        check(model.count() == 0 && !model.hasCategories() && model.hasRatings(), "clear only the category");
        shelf(stage).setRating({one, two}, 0);
        check(!model.hasRatings(), "clear ratings");
    }

    static void penScroll()
    {
        for (int i = 0; i < 16; ++i) {
            make(qPrintable(QStringLiteral("Book%1.snb").arg(i)));
        }
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Stage stage({360, 760});
        check(wait([&] { return library(stage).count() == 16; }), "the pen fixture has all sixteen notebooks");
        for (bool rows : {false, true}) {
            library(stage).setList(rows);
            Q::pump(250);
            const QQuickItem* view = Shell::find(stage, "books");
            check(view->property("contentHeight").toReal() > view->height(), "there are books below the fold");
            const qreal before = view->property("contentY").toReal();
            const QPointF from = view->mapToScene(QPointF(60, 380));
            stage.write(from, from - QPointF(0, 180), 120);
            printf("  pen scroll: %.1f to %.1f, picking=%d, sheet=%s\n", before, view->property("contentY").toReal(),
                   int(library(stage).isPicking()), qPrintable(Shell::sheet(stage)));
            check(view->property("contentY").toReal() > before + 80 && !library(stage).isPicking()
                      && stage.app.page() == QLatin1String("launcher") && !stage.app.talk().isOpen(),
                  rows ? "pen scrolls the list without opening a notebook" : "pen scrolls the covers without moving a notebook");
        }
    }

    // ===== New ones =====

    /// The notes folder is made with the first thing in it. Until then it isn't one that is gone.
    static void firstFolder()
    {
        Settings::set(Option::notesFolders, QStringList());
        const QString root = NotesFolders::usual();
        QDir(root).removeRecursively();  // of the test runs
        const QString elsewhere = QFileInfo(s_root).path() + QStringLiteral("/Else/Optics.snb");
        QDir().mkpath(QFileInfo(elsewhere).path());
        Document::createNew(QStringLiteral("Optics"))->saveBundle(elsewhere);
        NotebookLibrary::instance()->addToRecent(elsewhere);
        Stage stage;
        look(stage);
        stage.app.talk().open(QStringLiteral("moveTo"), {{QStringLiteral("paths"), QStringList{elsewhere}}});
        Q::pump(300);
        check(!QFileInfo::exists(root) && Shell::clickIn(stage, Shell::top(stage), LibraryModel::placeOf(root)), "it can be chosen");
        check(wait([&] { return QFileInfo::exists(root + QStringLiteral("/Optics.snb")); }) && !QFileInfo::exists(elsewhere) && idle(stage), "and is made");

        shelf(stage).newFolder(QString());
        Q::pump(300);
        const auto button = [&stage] { return Q::Stage::find(Shell::top(stage), QLatin1String("ok")); };
        check(button() && !button()->property("available").toBool(), "a folder needs a name");
        // As a keyboard does it that hasn't finished the word
        QInputMethodEvent composing(QStringLiteral("Phys"), {});
        QCoreApplication::sendEvent(Q::Stage::find(Shell::top(stage), QLatin1String("answer")), &composing);
        Q::pump(60);
        check(button()->property("available").toBool(), "an unfinished word is one");
        ok(stage);
        check(QFileInfo(root + QStringLiteral("/Phys")).isDir(), "and isn't lost");
        QDir(root).removeRecursively();
    }

    static void fresh()
    {
        const QString untitled = DocumentManager::tr("Untitled");  // Windows may speak Chinese
        const QString second = QStringLiteral("Physics/") + untitled + QStringLiteral(" 2.snb");
        make(qUtf8Printable(QStringLiteral("Physics/") + untitled + QStringLiteral(".snb")));
        Stage stage;
        wait([&] { return library(stage).count() == 1; });
        library(stage).setPlace(LibraryModel::placeOf(at("Physics")));
        stage.click("make");
        check(choose(stage, "newMenu", "pages"), "a new notebook");
        Q::pump(300);
        check(stage.app.tabs() == QStringList(untitled + QStringLiteral(" 2")) && !there(qUtf8Printable(second)), "the next name, and nothing on the disk");
        AppShellTests::tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        stage.app.run(QStringLiteral("file.save"));
        check(there(qUtf8Printable(second)) && Shell::sheet(stage).isEmpty(), "it is in the folder that was shown, without a question");
        stage.app.newNotebook(true);
        Q::pump(300);
        stage.app.giveName();
        Q::pump(300);
        type(stage, QStringLiteral("Plan"));
        ok(stage);
        check(stage.app.tabs().last() == QLatin1String("Plan") && !there("Physics/Plan.snb"), "a name before anything is in it");
        stage.write({400, 400}, {600, 430});
        stage.app.documents().saveAll();
        check(there("Physics/Plan.snb"), "counts afterwards");
        stage.app.newNotebook(false);
        Q::pump(200);
        stage.app.closeTab(2);
        Q::pump(200);
        check(stage.app.tabs().size() == 2 && QDir(at("Physics")).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() == 3, "an empty one leaves nothing");
        shelf(stage).duplicate({at("Physics/Plan.snb")});
        check(wait([&] { return QDir(at("Physics")).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() == 4; }) && idle(stage), "a copy next to it");
        look(stage);
        QSet<QString> ids;
        for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
            ids.insert(book.documentId);
        }
        check(ids.size() == 4, "is another notebook");
    }

    static void writePdf(const QString& path)
    {
        QDir().mkpath(QFileInfo(path).path());
        QPdfWriter writer(path);
        writer.setPageSize(QPageSize(QPageSize::A5));
        QPainter painter(&writer);
        painter.setFont(QFont(painter.font().family(), 40));
        painter.drawText(QPointF(500, 1500), QStringLiteral("Script"));
    }

    static void pdfs()
    {
        const QString pdf = QFileInfo(s_root).path() + QStringLiteral("/Downloads/Script.pdf");  // in a temporary folder
        writePdf(pdf);
        Stage stage;
        stage.app.openNotebook(pdf);
        Q::pump(300);
        check(stage.app.tabs().size() == 1 && QDir(s_root).isEmpty(), "reading one leaves nothing");
        AppShellTests::tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        stage.app.documents().saveAll();
        stage.app.documents().finishCopying();
        check(there("Script.snb") && there("Script.pdf") && stage.notebook()->pdfPath() == at("Script.pdf"), "with the first stroke, notebook and PDF are in the folder");
        stage.app.closeTab(0);
        Q::pump(200);
        stage.app.openNotebook(pdf);
        Q::pump(300);
        check(stage.notebook() && stage.notebook()->bundlePath() == at("Script.snb") && stage.app.talk().action() != QCoreApplication::translate("Talk", "Undo"), "opening the PDF again opens what was written on it");
        stage.click("undoTold");
        Q::pump(300);
        check(stage.app.tabs().size() == 2 && stage.notebook()->bundlePath().isEmpty(), "or a new one");
        stage.app.closeTab(1);
        QDir().mkpath(at("Physics"));
        shelf(stage).moveTo({at("Script.snb")}, LibraryModel::placeOf(at("Physics")));
        Q::pump(200);
        check(there("Physics/Script.snb") && there("Physics/Script.pdf") && !there("Script.pdf") && stage.notebook()->pdfPath() == at("Physics/Script.pdf") && stage.notebook()->isPdfLoaded(), "the PDF moves along, also while it is open");
        shelf(stage).remove({at("Physics/Script.snb")});
        Q::pump(200);
        shelf(stage).finish();
        check(!there("Physics/Script.snb") && !there("Physics/Script.pdf"), "and is deleted along, as the app has made that copy");
    }

    // ===== Pictures =====

    static VectorStroke line(QPointF from, QPointF to)
    {
        VectorStroke stroke;
        stroke.color = Qt::darkGreen;
        stroke.baseThickness = 12.0;
        for (int i = 0; i <= 10; ++i) {
            stroke.points.append({from + (to - from) * i / 10.0, 1.0});
        }
        stroke.updateBoundingBox();
        return stroke;
    }
    /// The files of a notebook and when they were written
    static QStringList files(const QString& path)
    {
        QStringList all;
        for (QDirIterator it(path, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); it.hasNext();) {
            it.next();
            all += it.filePath() + QString::number(it.fileInfo().size()) + it.fileInfo().lastModified().toString(Qt::ISODateWithMs);
        }
        all.sort();
        return all;
    }
    static QImage cover(const char* path)
    {
        const NotebookInfo* book = NotebookLibrary::instance()->find(at(path));
        return book ? QImage(NotebookLibrary::instance()->thumbnailOf(book->documentId)) : QImage();
    }

    static void covers()
    {
        const char* names[] = {"Pages.snb", "Canvas.snb", "Pdf.snb", "Old.snb"};
        QString page;
        {
            const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("Pages"));
            doc->page(0)->layer(0)->addStroke(line({100, 100}, {500, 700}));
            doc->addPage();
            doc->saveBundle(at(names[0]));
            page = doc->page(0)->uuid;
        }
        {
            const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("Canvas"), Document::Mode::Edgeless);
            doc->getOrCreateTile(7, -4)->layer(0)->addStroke(line({100, 100}, {900, 700}));
            doc->saveBundle(at(names[1]));
        }
        {
            const QString pdf = at("Script.pdf");
            writePdf(pdf);
            const std::unique_ptr<Document> doc = Document::createForPdf(QStringLiteral("Pdf"), pdf);
            doc->saveBundle(at(names[2]));
        }
        {
            // As 1.x writes it, with the drawn page from above
            QDir().mkpath(at("Old.snb/pages"));
            QFile::copy(at(names[0]) + QStringLiteral("/pages/") + page + QStringLiteral(".json"), at("Old.snb/pages/") + page + QStringLiteral(".json"));
            QFile main(at("Old.snb/document.json"));
            check(main.open(QIODevice::WriteOnly), "a notebook of 1.x");
            main.write(QJsonDocument(QJsonObject{
                {QStringLiteral("bundle_format_version"), 3}, {QStringLiteral("notebook_id"), QStringLiteral("cover-old")}, {QStringLiteral("name"), QStringLiteral("Old")},
                {QStringLiteral("mode"), QStringLiteral("paged")}, {QStringLiteral("page_order"), QJsonArray{page}},
                {QStringLiteral("page_metadata"), QJsonObject{{page, QJsonObject{{QStringLiteral("width"), 612}, {QStringLiteral("height"), 792}}}}}
            }).toJson());
        }
        QStringList before;
        for (const char* name : names) {
            before += files(at(name));
        }
        Stage stage;
        library(stage).setPlace(QStringLiteral("all"));
        look(stage);
        check(wait([&] { return !cover(names[0]).isNull() && !cover(names[1]).isNull() && !cover(names[2]).isNull() && !cover(names[3]).isNull(); }), "notebooks that nobody has opened get pictures");
        QStringList after;
        for (const char* name : names) {
            after += files(at(name));
        }
        check(before == after, "nothing in them has changed");
        for (const char* name : names) {
            const std::unique_ptr<Document> doc = Document::loadBundle(at(name));
            const QImage own = Notebooks::preview(*doc, 2.0).toImage().convertToFormat(QImage::Format_RGB32);
            const QImage made = cover(name).convertToFormat(QImage::Format_RGB32);
            int ink = 0;
            for (int y = 0; y < made.height(); ++y) {
                for (int x = 0; x < made.width(); ++x) {
                    ink += qGray(made.pixel(x, y)) < 120;
                }
            }
            printf("       %s: %d x %d, %d dark\n", name, made.width(), made.height(), ink);
            if (QFileInfo::exists(QStringLiteral("/shots"))) {
                made.save(QStringLiteral("/shots/cover-made-%1.png").arg(QLatin1String(name)));
                own.save(QStringLiteral("/shots/cover-own-%1.png").arg(QLatin1String(name)));
            }
            check(made.size() == own.size() && made == own && ink > 20, "the same as after opening it");
        }
        Q::pump(200);
        QQuickItem* item = book(stage, "Pages");
        check(item && item->property("pictured").toBool(), "and the launcher shows them");

        // Changed elsewhere, long after the picture was made
        const NotebookInfo* info = NotebookLibrary::instance()->find(at(names[0]));
        QFile picture(NotebookLibrary::instance()->thumbnailFile(info->documentId));
        const QImage first = cover(names[0]);
        check(picture.open(QIODevice::ReadWrite) && picture.setFileTime(QDateTime::currentDateTime().addDays(-2), QFileDevice::FileModificationTime), "an old picture");
        picture.close();
        {
            const std::unique_ptr<Document> doc = Document::loadBundle(at(names[0]));
            doc->page(0)->layer(0)->addStroke(line({500, 100}, {100, 700}));
            doc->markPageDirty(0);
            doc->saveBundle(at(names[0]));
        }
        Q::pump(1100);  // another second
        look(stage);
        check(wait([&] { return cover(names[0]) != first && !cover(names[0]).isNull(); }), "a notebook that was changed elsewhere gets a new one");
    }

    // ===== From 1.x =====

    static void old()
    {
        const QString elsewhere = QFileInfo(s_root).path() + QStringLiteral("/University");
        const QString own = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/notebooks");
        const auto put = [](const QString& path, const char* label = nullptr) {
            QDir().mkpath(QFileInfo(path).path());
            Document::createNew(QFileInfo(path).completeBaseName())->saveBundle(path);
            NotebookLibrary::instance()->addToRecent(path);
            if (label) {
                NotebookLibrary::instance()->createStarredFolder(QLatin1String(label));
                NotebookLibrary::instance()->setStarred(path, true);
                NotebookLibrary::instance()->setStarredFolder(path, QLatin1String(label));
            }
        };
        put(own + QStringLiteral("/Algebra.snb"), "Maths");
        put(own + QStringLiteral("/Loose.snb"));
        put(elsewhere + QStringLiteral("/Optics.snb"), "Physics");
        put(elsewhere + QStringLiteral("/Waves.snb"));
        Settings::set(Option::welcomed, false);
        Stage stage;
        Q::pump(300);
        check(stage.app.cover() == QLatin1String("welcome"), "the page after the update");
        const QVariantList places = shelf(stage).oldPlaces();
        check(places.size() == 2 && places[0].toMap().value(QStringLiteral("on")).toBool() && !places[1].toMap().value(QStringLiteral("on")).toBool(), "those in the app's storage are chosen, the user's own folder isn't");
        stage.click("details");
        Q::pump(200);
        stage.click("place1", "stay");
        stage.click("begin");
        check(wait([&] { return there("Maths/Algebra.snb") && there("Loose.snb"); }) && idle(stage), "a starred folder becomes a real one");
        Q::pump(100);
        check(NotesFolders::roots().contains(elsewhere) && QFileInfo::exists(elsewhere + QStringLiteral("/Optics.snb")), "the other folder is used as it is");
        const NotebookInfo* algebra = NotebookLibrary::instance()->find(at("Maths/Algebra.snb"));
        check(algebra && algebra->isStarred && algebra->starredFolder.isEmpty(), "the star stays");
        library(stage).setPlace(QStringLiteral("mark:3"));
        Q::pump(50);
        check(library(stage).insideCount() == 1 && stage.click("tile Physics") && shown(stage) == QStringList(QStringLiteral("Optics")), "one that didn't move keeps its label under the yellow mark");
        NotesFolders::setRoots({s_root});
        look(stage);
        library(stage).setPlace(QStringLiteral("other"));
        Q::pump(100);
        check(library(stage).count() == 2 && stage.click("bring") && Shell::sheet(stage) == QLatin1String("oldPlaces"), "later it is offered under \"Other places\"");
        Q::pump(300);
        Shell::clickIn(stage, Q::Stage::find(Shell::top(stage), QLatin1String("place0")), "move");
        ok(stage, "go");
        check(wait([&] { return there("Physics/Optics.snb") && there("University/Waves.snb"); }) && idle(stage), "a folder of one's own keeps its name");
    }

    /// Somebody looks through the folders just while the app moves a notebook
    static void meanwhile()
    {
        const QString from = at("Here.snb"), to = at("There.snb"), between = QFileInfo(s_root).path() + QStringLiteral("/between.snb");
        make("Here.snb");
        Stage stage;
        look(stage);
        NotebookLibrary::instance()->setStarred(from, true);  // only the list knows, as with 1.x
        NotesFolders::instance().finish();
        Q::pump(50);
        check(QDir().rename(from, between), "on its way");
        NotesFolders::instance().look();
        QCoreApplication::processEvents();  // begins it
        QThread::msleep(300);               // it has found that the notebook is gone, and can't tell yet
        NotesFolders::instance().hold();
        Q::pump(100);
        check(NotebookLibrary::instance()->find(from), "not taken for deleted");
        NotesFolders::instance().look();
        Q::pump(300);
        check(NotebookLibrary::instance()->find(from), "nor when something wants to look then");
        QDir().rename(between, to);
        NotebookLibrary::instance()->changeSeveral({{from, to}}, {});
        NotesFolders::instance().letGo();
        const auto fresh = [&] { const NotebookInfo* book = NotebookLibrary::instance()->find(to); return book && !book->stamp.isEmpty(); };
        check(wait(fresh) && NotebookLibrary::instance()->find(to)->isStarred && !NotebookLibrary::instance()->find(from), "looked at afterwards, with its star");
    }

    /// What the review of beta1 found
    static void trouble()
    {
        // Several open ones in a folder that gets another name
        for (const char* name : {"Physics/A.snb", "Physics/B.snb", "Physics/C.snb", "Else/D.snb", "Old/E.snb"}) {
            make(name);
        }
        Stage stage;
        wait([&] { return library(stage).count() == 5; });
        QList<Document*> open;
        for (const char* name : {"Physics/A.snb", "Physics/B.snb", "Physics/C.snb"}) {
            stage.app.openNotebook(at(name));
            Q::pump(200);
            open += stage.notebook();
        }
        AppShellTests::tools(stage)->pick(QStringLiteral("pen"));
        stage.app.showLauncher();
        library(stage).setPlace(LibraryModel::placeOf(at("Physics")));
        Q::pump(300);
        stage.click("folderMore");
        choose(stage, "folderMenu", "rename");
        type(stage, QStringLiteral("Physik"));
        ok(stage);
        Q::pump(300);
        bool right = open.size() == 3;
        for (int i = 0; right && i < 3; ++i) {
            const QString name = QString(QLatin1Char('A' + i));
            right = open[i]->bundlePath() == at("Physik/") + name + QStringLiteral(".snb") && open[i]->displayName() == name;
        }
        check(right, "each one still belongs to its own folder");
        stage.app.showNotebook();
        Q::pump(300);
        stage.write({400, 400}, {600, 430});
        bool closed = false;
        stage.app.closeAll([&] { closed = true; });
        check(wait([&] { return closed; }), "all can be closed");
        const auto strokes = [&](const char* name) {
            const auto doc = Document::loadBundle(at(name));
            return doc ? int(doc->page(0)->activeLayer()->strokes().size()) : -1;
        };
        check(strokes("Physik/A.snb") == 0 && strokes("Physik/B.snb") == 0 && strokes("Physik/C.snb") == 1, "and what was written is in the right one");

        // While it is on its way
        stage.app.showLauncher();
        look(stage);
        shelf(stage).moveTo({at("Else/D.snb")}, LibraryModel::placeOf(at("Old")));
        if (shelf(stage).isMoving(at("Else/D.snb"))) {
            stage.app.openNotebook(at("Else/D.snb"));
            check(stage.app.tabs().isEmpty() && !stage.app.talk().told().isEmpty(), "one that is being moved waits to be opened");
        } else {
            check(false, "it is being moved");
        }
        check(wait([&] { return there("Old/D.snb"); }) && !there("Else/D.snb") && idle(stage), "it arrives");
        stage.app.openNotebook(at("Old/D.snb"));
        Q::pump(200);
        check(stage.app.tabs().size() == 1, "and can be opened then");
        stage.app.closeTab(0);
        Q::pump(200);
        stage.app.showLauncher();

        // A new one while the folder that is shown is about to be deleted
        library(stage).setPlace(LibraryModel::placeOf(at("Old")));
        Q::pump(200);
        shelf(stage).removeFolder(LibraryModel::placeOf(at("Old")));
        if (wait([&] { return Shell::sheet(stage) == QLatin1String("question") || !tree(stage).join(QString()).contains(QLatin1String("Old")); }) && stage.app.talk().isOpen()) {
            stage.app.talk().answer(0);
        }
        Q::pump(200);
        stage.app.newNotebook(false);
        Q::pump(300);
        AppShellTests::tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        stage.app.talk().forget();
        check(wait([&] { return !there("Old"); }), "the folder goes");
        closed = false;
        stage.app.closeAll([&] { closed = true; });
        check(wait([&] { return closed; }), "closed");
        QStringList left;
        for (QDirIterator it(s_root, {QStringLiteral("*.snb")}, QDir::Dirs, QDirIterator::Subdirectories); it.hasNext();) {
            const QString path = it.next();
            const auto doc = Document::loadBundle(path);
            left += doc && !doc->page(0)->activeLayer()->strokes().isEmpty() && !path.contains(QLatin1String("Physik")) ? QStringList(path) : QStringList();
        }
        check(left.size() == 1, "but not the new notebook");
    }

    /// Prints what the new version has taken over.
    static void updated(const QString& out)
    {
        const auto say = [](const QString& what) { printf("  %s\n", qPrintable(what)); };
        const auto picture = [&](Stage& stage, const char* name) { Q::pump(500); stage.grab().save(QStringLiteral("%1/%2.png").arg(out, QLatin1String(name))); };
        const ShortcutManager& keys = *ShortcutManager::instance();
        for (const char* id : {"tool.pen", "edit.undo", "view.fullscreen", "navigation.launcher", "view.left_sidebar"}) {
            say(QStringLiteral("key %1: %2").arg(QLatin1String(id), keys.shortcutForAction(QLatin1String(id))));
        }
        const ToolState& tools = ToolState::instance();
        for (const Kit kit : {Kit::Pen, Kit::Marker, Kit::Highlighter, Kit::WholeEraser, Kit::PartialEraser}) {
            QString line = QStringLiteral("kit %1:").arg(int(kit));
            for (const QColor& color : kit == Kit::WholeEraser || kit == Kit::PartialEraser ? QList<QColor>() : tools.colors(kit)) {
                line += QLatin1Char(' ') + color.name(QColor::HexArgb);
            }
            for (const ToolState::Width& width : tools.widths(kit)) {
                line += QStringLiteral(" %1/%2").arg(width.width).arg(width.min);
            }
            say(line);
        }
        say(QStringLiteral("eraser %1, highlighter %2").arg(int(tools.eraserMode())).arg(int(tools.highlightStyle())));
        say(QStringLiteral("paper %1 x %2, %3, touch %4, language %5, notes in %6").arg(Settings::get(Option::pageWidth)).arg(Settings::get(Option::pageHeight))
                .arg(Settings::get(Option::paperColor)).arg(Settings::get(Option::touchGestureMode)).arg(Settings::get(Option::language), NotesFolders::main()));
        const auto books = [&](const char* when) {
            say(QStringLiteral("%1: %2 notebooks, folders: %3").arg(QLatin1String(when)).arg(NotebookLibrary::instance()->all().size()).arg(NotebookLibrary::instance()->starredFolders().join(QStringLiteral(", "))));
            for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
                QStringList marks;
                for (const int mark : book.marks) {
                    marks += QString::number(mark);
                }
                say(QStringLiteral("  %1 | %2 | star %3 | \"%4\" | marks %5").arg(book.bundlePath, book.name).arg(book.isStarred).arg(book.starredFolder, marks.join(QLatin1Char(','))));
            }
        };
        books("before");
        Stage stage;
        stage.app.restoreTabs();
        picture(stage, "1-welcome");
        say(QStringLiteral("page %1, cover %2, tabs: %3").arg(stage.app.page(), stage.app.cover(), stage.app.tabs().join(QStringLiteral(", "))));
        for (const QVariant& place : shelf(stage).oldPlaces()) {
            say(QStringLiteral("old place: ") + QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(place.toMap())).toJson(QJsonDocument::Compact)));
        }
        check(stage.click("begin"), "begun");
        Q::pump(3000);
        idle(stage);
        say(QStringLiteral("page %1, cover %2, tabs: %3").arg(stage.app.page(), stage.app.cover(), stage.app.tabs().join(QStringLiteral(", "))));
        picture(stage, "2-begun");
        if (stage.app.talk().isOpen()) {
            say(QStringLiteral("it says: ") + stage.app.talk().sheet().value(QStringLiteral("title")).toString() + QStringLiteral(" / ") + stage.app.talk().sheet().value(QStringLiteral("text")).toString());
            stage.app.talk().answer(0);
        }
        stage.app.showLauncher();
        library(stage).setPlace(QStringLiteral("all"));
        look(stage);
        picture(stage, "3-all");
        books("after");
        const QList<NotebookInfo> all = NotebookLibrary::instance()->all();
        int opened = 0, strokes = 0;
        for (const NotebookInfo& book : all) {
            stage.app.openNotebook(book.bundlePath);
            Q::pump(300);
            if (stage.notebook() && QFileInfo(stage.notebook()->bundlePath()) == QFileInfo(book.bundlePath)) {
                ++opened;
                strokes += int(Q::strokes(*stage.notebook()));
            }
        }
        picture(stage, "4-open");
        say(QStringLiteral("%1 of %2 open, %3 strokes on the pages in memory").arg(opened).arg(all.size()).arg(strokes));
        check(!all.isEmpty() && opened == all.size(), "all of them open");
        NotesFolders::instance().finish();
    }

    // ===== In and out =====

    static void inOut()
    {
        make("One.snb");
        make("Two.snb");
        Stage stage;
        wait([&] { return library(stage).count() == 2; });
        const QString out = QFileInfo(s_root).path() + QStringLiteral("/out");
        QDir().mkpath(out);
        shelf(stage).write({at("One.snb"), at("Two.snb")}, {{QStringLiteral("kind"), QStringLiteral("snbx")}}, out);
        check(wait([&] { return QFileInfo::exists(out + QStringLiteral("/One.snbx")) && QFileInfo::exists(out + QStringLiteral("/Two.snbx")); }) && idle(stage), "several as packages");
        shelf(stage).write({at("One.snb")}, {{QStringLiteral("kind"), QStringLiteral("pdf")}, {QStringLiteral("dpi"), 96}}, out + QStringLiteral("/One.pdf"));
        check(wait([&] { return QFileInfo::exists(out + QStringLiteral("/One.pdf")); }) && idle(stage), "one as a PDF");
        library(stage).setPlace(QStringLiteral("all"));
        shelf(stage).import({out + QStringLiteral("/One.snbx"), out + QStringLiteral("/Two.snbx")}, false);
        check(wait([&] { return there("One 2.snb") && there("Two 2.snb"); }) && idle(stage), "brought in again, next to the old ones");
        Q::pump(100);
        look(stage);
        QSet<QString> ids;
        for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
            ids.insert(book.documentId);
        }
        check(ids.size() == 4 && stage.app.page() == QLatin1String("launcher"), "as notebooks of their own");
        stage.app.openFile(out + QStringLiteral("/One.snbx"));
        check(wait([&] { return stage.app.page() == QLatin1String("notebook"); }) && there("One 3.snb"), "a single one is opened");
        QFile bad(out + QStringLiteral("/Bad.snbx"));
        check(bad.open(QIODevice::WriteOnly) && bad.write("nothing") > 0, "a broken one");
        bad.close();
        shelf(stage).import({bad.fileName()}, false);
        check(wait([&] { return Shell::sheet(stage) == QLatin1String("question"); }), "is told about");
        stage.app.talk().close();
        stage.click("other");  // nothing
    }

    /// While a notebook is open, somebody else moves it.
    static void others()
    {
        make("One.snb");
        Stage stage;
        wait([&] { return library(stage).count() == 1; });
        stage.app.openNotebook(at("One.snb"));
        Q::pump(300);
        AppShellTests::tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        stage.app.documents().saveAll();
        QDir().mkpath(at("Physics"));
        check(QFile::rename(at("One.snb"), at("Physics/Uno.snb")), "moved in the file manager");
        stage.write({400, 500}, {600, 530});
        stage.app.documents().saveAll();
        check(wait([&] { return stage.app.path() == at("Physics/Uno.snb"); }), "the tab goes along");
        stage.app.documents().saveAll();
        Q::pump(200);
        const auto doc = Document::loadBundle(at("Physics/Uno.snb"));
        check(doc && doc->page(0)->activeLayer()->strokes().size() == 2 && !there("One.snb"), "and nothing that was written is lost");
    }

    // ===== On a phone =====

    static void exportPicker()
    {
        struct Picker final : PlatformServices {
            QStringList files;
            QString type;
            ExportsSaved finish;
            bool canSaveExports() const override { return true; }
            void saveExports(const QStringList& paths, const QString& mime, const ExportsSaved& done) override
            {
                files = paths;
                type = mime;
                finish = done;
            }
        } picker;
        make("First.snb", false, 3);
        make("Second.snb");
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Settings::set(Option::exportKind, QStringLiteral("pdf"));
        PlatformServices::replace(&picker);
        {
            Stage stage({360, 760});
            wait([&] { return library(stage).count() == 2; });
            Q::pump(300);
            const auto tap = [&](QQuickItem* item) {
                if (!item || !item->isVisible() || !item->isEnabled()) {
                    return false;
                }
                Q::touch(stage, Shell::place(item).center());
                Q::pump(320);
                return true;
            };
            const auto action = [&](const char* name) {
                QQuickItem* top = Shell::top(stage);
                return top ? Q::Stage::find(top, QLatin1String(name)) : nullptr;
            };
            QQuickItem* first = book(stage, "First");
            check(first && tap(Q::Stage::find(first, QLatin1String("more"))) && tap(action("entry give"))
                  && Shell::sheet(stage) == QLatin1String("give"), "a finger opens export from a notebook's menu");
            stage.app.window().frame()->resize(760, 360);
            stage.app.talk().say(QStringLiteral("A long notification would cover the button on the export sheet"));
            Q::pump(400);
            check(action("shareExport") && action("shareExport")->isVisible() && tap(action("go")),
                  "both actions stay in reach on a short screen even with a message");
            check(wait([&] { return bool(picker.finish); }) && picker.type == QLatin1String("application/pdf")
                  && picker.files.size() == 1 && QFileInfo(picker.files.first()).size() > 0, "a PDF is ready before the picker opens");
            if (picker.finish) {
                picker.finish(-1);
                picker.finish = nullptr;
                check(!QFileInfo::exists(picker.files.first()) && stage.app.talk().work().isEmpty()
                      && !stage.app.talk().isOpen(), "cancelling removes the temporary file, without an error");
            }
            Settings::set(Option::exportKind, QStringLiteral("snbx"));
            library(stage).pick(at("First.snb"));
            library(stage).pick(at("Second.snb"));
            stage.app.talk().say(QStringLiteral("A message that would otherwise cover the export button"));
            Q::pump(400);
            check(tap(Shell::find(stage, "givePicked")) && tap(action("go")), "the selection bar exports even with a message");
            check(wait([&] { return bool(picker.finish); }) && picker.files.size() == 2
                  && picker.type == QLatin1String("application/octet-stream"), "a single picker receives both packages");
            if (picker.finish) {
                picker.finish(1);
                picker.finish = nullptr;
                check(stage.app.talk().isOpen() && !QFileInfo::exists(picker.files.first())
                      && there("First.snb") && there("Second.snb"), "partial failure is reported and both originals remain");
                stage.app.talk().close();
            }
        }
        PlatformServices::replace(nullptr);
    }

    static void phone()
    {
        make("Physics/Optics.snb");
        make("Meeting.snb");
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Stage stage({360, 760});
        wait([&] { return library(stage).count() == 2; });
        Q::pump(300);
        check(stage.click("bar folders") && Shell::find(stage, "phoneTree")->isVisible(), "folders have a page of their own");
        stage.click("phoneTree", LibraryModel::placeOf(at("Physics")));
        check(shown(stage) == QStringList(QStringLiteral("Optics")) && stage.click("up") && library(stage).place() == QLatin1String("folders"), "one of them, and back to all");
        check(stage.app.back() && library(stage).place() == QLatin1String("recent") && !stage.app.back(), "back leads to the first page, then out");
        const auto middle = [](QQuickItem* item) { return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)); };
        Q::touch(stage, middle(book(stage, "Meeting")), 650);
        check(library(stage).isPicking() && !stage.app.talk().isOpen() && stage.app.page() == QLatin1String("launcher"), "holding a notebook chooses it");
        library(stage).stopPicking();
        Q::pump(100);
        Q::touch(stage, middle(book(stage, "Meeting")));
        check(wait([&] { return stage.app.page() == QLatin1String("notebook"); }) && !stage.app.talk().isOpen(), "a finger opens it, and nothing else");
        stage.app.showLauncher();
        Q::pump(400);
        stage.click(Q::Stage::find(book(stage, "Meeting"), QLatin1String("more")));
        Q::pump(300);
        check(Shell::sheet(stage) == QLatin1String("book") && stage.app.talk().sheet().value(QStringLiteral("book")).toMap().value(QStringLiteral("name")) == QLatin1String("Meeting"), "its menu says whose it is");
        check(Shell::sheet(stage) == QLatin1String("book") && Shell::clickIn(stage, Shell::top(stage), "mark2"), "a notebook's menu is a sheet, with its marks");
        check(Shell::clickIn(stage, Shell::top(stage), "entry rename") && Shell::sheet(stage) == QLatin1String("text"), "and what can be done with it");
        stage.app.talk().close();
        Q::pump(300);
        stage.app.talk().say(QStringLiteral("A notebook with quite a long name is gone"), [] {});
        Q::pump(400);
        const auto place = [&](const char* name) {
            QQuickItem* item = Shell::find(stage, name);
            return item->mapRectToScene(item->boundingRect());
        };
        const QRectF both = place("undoTold") & place("otherNew");
        check(!both.isEmpty(), "a message lies on the small button");
        Q::click(stage, QPointF(place("told").left() + 30, place("told").center().y()));
        Q::pump(300);
        check(!stage.app.talk().isOpen() && !stage.app.talk().told().isEmpty(), "a tap on its words does nothing");
        Q::click(stage, both.center());
        Q::pump(400);
        check(!stage.app.talk().isOpen() && stage.app.talk().told().isEmpty(), "Undo is all that is pressed there");
        stage.click("bar marks");
        check(stage.click("markPage", "place mark:2") && shown(stage) == QStringList(QStringLiteral("Meeting")), "marks have a page, too");
        library(stage).setPlace(QStringLiteral("folders"));
        stage.app.window().frame()->resize(760, 360);
        Q::pump(400);
        check(library(stage).place() == QLatin1String("recent") && shown(stage).size() == 2, "turned, there is no empty page for folders");
        stage.app.window().frame()->resize(360, 760);
        Q::pump(400);
        library(stage).setPlace(QStringLiteral("recent"));
        stage.click("otherNew");
        Q::pump(300);
        check(Shell::sheet(stage) == QLatin1String("new"), "the small button has everything that is new");
        stage.app.talk().close();
        Q::pump(300);
        stage.click("round");
        Q::pump(300);
        check(stage.app.page() == QLatin1String("notebook") && stage.notebook()->isEdgeless(), "the large one makes a canvas at once");
    }

    // ===== Pictures =====

    /// As in AppWindowTests::pictures(), of what is new here
    static void pictures()
    {
        const QString out = qEnvironmentVariable("SN_TEST_PICTURES");
        const struct { const char* name; QSize size; bool touch; } sizes[] = {
            {"phone", {360, 800}, true}, {"phone-sideways", {800, 360}, true}, {"8inch", {600, 960}, true},
            {"10inch", {1143, 686}, true}, {"desktop", {1600, 1000}, false}};
        const QString onlySize = qEnvironmentVariable("SN_TEST_SIZE"), words = qEnvironmentVariable("SN_TEST_WORDS", QStringLiteral("plain"));
        AppWindowTests::Stretched other;
        other.chinese = words == QLatin1String("chinese");
        if (words != QLatin1String("plain")) {
            QCoreApplication::installTranslator(&other);
        }
        for (const auto& kind : sizes) {
            if (onlySize.isEmpty() || onlySize == QLatin1String(kind.name)) {
                SettingsFile settings;
                scenes(out, QLatin1String(kind.name), kind.size, kind.touch, words);
            }
        }
        QCoreApplication::removeTranslator(&other);
    }

    static void scenes(const QString& out, const QString& kind, QSize size, bool touch, const QString& words)
    {
        const QTemporaryDir folder;
        s_root = folder.filePath(QStringLiteral("notes"));
        Settings::set(Option::welcomed, true);
        Settings::set(Option::restoreTabs, false);
        Settings::set(Option::controlSize, touch ? QStringLiteral("touch") : QStringLiteral("dense"));
        Settings::set(Option::notesFolders, QStringList{s_root});
        Settings::set(Option::libraryOpenFolders, QStringList{NotesFolders::key(at("Physics"))});
        Settings::set(Option::markNames, QStringList{QStringLiteral("Exam"), {}, {}, {}, QStringLiteral("For the study group on Thursdays"), {}, {}});
        QStringList before;
        for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
            before += book.bundlePath;
        }
        NotebookLibrary::instance()->changeSeveral({}, before);
        make("Physics/Optics.snb", false, 12);
        make("Physics/Waves.snb", false, 3);
        make("Physics/Lab reports/Pendulum.snb", false, 7);
        make("Physics/Lab reports/A very long name that somebody has given to a notebook.snb");
        make("Physics/Relativity/Einstein.snb", true);
        make("Mathematics/Linear Algebra.snb", false, 24);
        make("\xe7\xba\xbf\xe6\x80\xa7\xe4\xbb\xa3\xe6\x95\xb0/\xe7\xac\xac\xe4\xb8\x89\xe7\xab\xa0.snb");
        make("Kitchen plan.snb", true);
        make("Meeting.snb", false, 2);
        const QString far = folder.filePath(QStringLiteral("University"));
        const QString own = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/notebooks");
        for (const QString& path : {far + QStringLiteral("/Analysis I.snb"), far + QStringLiteral("/Thermodynamics.snb"), own + QStringLiteral("/Untitled 3.snb"), own + QStringLiteral("/Sketches.snb")}) {
            QDir().mkpath(QFileInfo(path).path());
            Document::createNew(QFileInfo(path).completeBaseName())->saveBundle(path);
            NotebookLibrary::instance()->addToRecent(path);
        }
        Stage stage(size);
        wait([&] { return library(stage).tree()->rowCount() >= 3; });
        const auto mark = [](const char* path, QList<int> marks) {
            NotebookLibrary::instance()->setMarks({at(path)}, [&](NotebookInfo& book) { book.marks = marks; });
        };
        mark("Physics/Optics.snb", {1, 3});
        mark("Physics/Waves.snb", {5});
        mark("Meeting.snb", {3, 4, 6});
        QSet<QString> told;
        const auto all = [&](const char* what) {
            for (const auto& [style, look] : {std::pair{"material", "light"}, std::pair{"winui", "light"}, std::pair{"adwaita", "dark"}}) {
                if (words != QLatin1String("plain") && qstrcmp(style, "material")) {
                    continue;
                }
                Settings::set(Option::style, QLatin1String(style));
                Settings::set(Option::look, QLatin1String(look));
                Q::pump(150);
                stage.grab().save(QStringLiteral("%1/%2~%3~%4~%5~%6.png").arg(out, kind, QLatin1String(what), words, QLatin1String(style), QLatin1String(look)));
                QSet<QString> found;
                AppWindowTests::lookOver(stage.app.root(), QRectF(QPointF(), stage.app.root()->size()), touch, found);
                for (const QString& one : std::as_const(found)) {
                    if (!told.contains(one)) {
                        told.insert(one);
                        printf("  look: %s, %s, %s, %s: %s\n", qPrintable(kind), what, qPrintable(words), style, qPrintable(one));
                    }
                }
            }
        };
        const auto place = [&](const char* what, const QString& where) {
            library(stage).setPlace(where);
            Q::pump(400);
            all(what);
        };
        const auto sheet = [&](const char* what, const QString& name, const QVariantMap& values = {}) {
            stage.app.talk().open(name, values);
            Q::pump(400);
            all(what);
            stage.app.talk().close();
            Q::pump(320);
        };
        const bool narrow = stage.app.form().isNarrow();
        place("shelf-recent", QStringLiteral("recent"));
        place("shelf-all", QStringLiteral("all"));
        stage.click("asList");
        Q::pump(200);
        all("shelf-list");
        stage.click("asList");
        place("shelf-folder", LibraryModel::placeOf(at("Physics")));
        place("shelf-deep", LibraryModel::placeOf(at("Physics/Lab reports")));
        place("shelf-mark", QStringLiteral("mark:3"));
        place("shelf-other", QStringLiteral("other"));
        if (narrow) {
            place("shelf-folders", QStringLiteral("folders"));
            place("shelf-marks", QStringLiteral("marks"));
        }
        library(stage).setPlace(QStringLiteral("all"));
        library(stage).setText(QStringLiteral("l"));
        Q::pump(200);
        all("shelf-found");
        library(stage).setText({});
        Q::pump(200);
        const QVariantList paths{at("Meeting.snb"), at("Kitchen plan.snb")};
        library(stage).pick(at("Meeting.snb"));
        library(stage).pick(at("Kitchen plan.snb"));
        Q::pump(500);
        all("shelf-several");
        library(stage).stopPicking();
        Q::pump(300);
        if (QQuickItem* item = book(stage, "Kitchen plan")) {
            stage.click(Q::Stage::find(item, QLatin1String("more")));
            Q::pump(400);
            all("shelf-menu");
            stage.app.back();
            Q::pump(320);
        }
        sheet("sheet-new", QStringLiteral("new"));
        sheet("sheet-moveTo", QStringLiteral("moveTo"), {{QStringLiteral("paths"), paths}});
        sheet("sheet-marks", QStringLiteral("marks"), {{QStringLiteral("paths"), QVariantList{at("Meeting.snb")}}});
        sheet("sheet-give", QStringLiteral("give"), {{QStringLiteral("paths"), paths}});
        sheet("sheet-roots", QStringLiteral("roots"));
        sheet("sheet-oldPlaces", QStringLiteral("oldPlaces"));
        shelf(stage).rename(at("Meeting.snb"));
        Q::pump(400);
        type(stage, QStringLiteral("Kitchen plan"));
        all("sheet-name");
        stage.app.talk().close();
        Q::pump(320);
        QList<DeletedNotebooks::Entry> gone;
        for (const char* name : {"Old lecture plan", "Exam 2019"}) {
            DeletedNotebooks::Entry entry;
            entry.book.bundlePath = folder.filePath(QLatin1String(name));
            entry.book.name = QLatin1String(name);
            entry.since = QDateTime::currentDateTime().addDays(-4);
            gone += entry;
        }
        library(stage).setDeleted(gone);
        place("shelf-deleted", QStringLiteral("deleted"));
        library(stage).setPlace(QStringLiteral("recent"));
        stage.app.openSettings(QStringLiteral("books"));
        Q::pump(450);
        all("settings-books");
        stage.app.closeCover();
        Q::pump(400);
        stage.app.setCover(QStringLiteral("welcome"));
        Q::pump(300);
        all("welcome-update");
        if (QQuickItem* welcome = Shell::find(stage, "welcome")) {
            welcome->setProperty("details", true);
            Q::pump(200);
            all("welcome-update-list");
        }
        stage.app.closeCover();
        NotesFolders::instance().finish();
    }

    // ===== Two thousand =====

    static void many()
    {
        QList<NotebookInfo> books;
        const QDateTime now = QDateTime::currentDateTime();
        QList<NotesFolders::Folder> folders{{s_root, QStringLiteral("notes"), 0, true}};
        for (int i = 0; i < 100; ++i) {
            const QString name = QStringLiteral("Folder %1").arg(i, 3, 10, QLatin1Char('0'));
            folders += {s_root + QLatin1Char('/') + name, name, 1, true};
        }
        for (int i = 0; i < 2000; ++i) {
            NotebookInfo book;
            book.name = QStringLiteral("Notebook %1").arg(i * 7919 % 2000);
            book.bundlePath = folders[1 + i % 100].path + QStringLiteral("/%1.snb").arg(book.name);
            book.documentId = QString::number(i);
            book.lastModified = now.addSecs(-i * 100);
            book.marks = i % 5 == 0 ? QList<int>{1 + i % 7} : QList<int>();
            book.category = QString::number(i % 100);
            book.rating = i % 6;
            books += book;
        }
        Stage stage;
        NotesFolders::instance().finish();
        NotesFolders::instance().hold();  // it would find that there are no files, sooner or later
        NotebookLibrary::instance()->changeSeveral({}, {}, books);
        QElapsedTimer time;
        const auto took = [&](const char* what, qreal most, const std::function<void()>& run) {
            time.start();
            run();
            const qreal ms = time.nsecsElapsed() / 1e6;
            printf("  %s: %.1f ms\n", what, ms);
            check(ms < most, what);
        };
        took("all of them by name", 100, [&] { library(stage).setPlace(QStringLiteral("all")); });
        took("there and back", 100, [&] { library(stage).setPlace(QStringLiteral("recent")); library(stage).setPlace(QStringLiteral("all")); });
        took("one letter in the search", 40, [&] { library(stage).setText(QStringLiteral("1")); });
        library(stage).setText({});
        took("select one category", 40, [&] { library(stage).setPlace(QStringLiteral("category:42")); });
        check(library(stage).count() == 20, "only the notebooks with this category");
        library(stage).setPlace(QStringLiteral("all"));
        QStringList allPaths;
        for (const NotebookInfo& book : std::as_const(books)) {
            allPaths += book.bundlePath;
        }
        took("common marks and rating for all", 40, [&] {
            check(library(stage).marksOf(allPaths).isEmpty()
                      && library(stage).classificationOf(allPaths).value(QStringLiteral("rating")).toInt() == -1,
                  "mixed marks and ratings");
        });
        Q::pump(200);
        QQuickItem* view = Shell::find(stage, "books");
        const auto cells = [&] { return view->property("contentItem").value<QQuickItem*>()->childItems().size(); };
        check(cells() < 120, "only what is seen is there");
        view->setProperty("contentY", 5000.0);
        Q::pump(100);
        const qreal before = view->property("contentY").toReal();
        took("one of them goes", 40, [&] { NotebookLibrary::instance()->changeSeveral({}, {books[0].bundlePath}); });
        Q::pump(50);
        check(library(stage).count() == 1999 && qAbs(view->property("contentY").toReal() - before) < 300, "and the view stays where it is");
    }
};
