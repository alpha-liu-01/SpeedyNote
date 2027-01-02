#pragma once

// ============================================================================
// AppShellTests - layouts, sheets, settings, starting and closing of the new UI (beta1 Phase 1)
// ============================================================================
//
//   speedynote --test-app-shell         (as --test-app-window)
// ============================================================================

#include "AppWindowTests.h"
#include "WheelGlide.h"
#include "../../app/OwnFilesTests.h"
#include "../../app/Thorough.h"
#include "../../core/AutoSave.h"
#include "../../core/BundleSave.h"

#include <QElapsedTimer>

class AppShellTests {
    using Q = QuickHostTests;
    using Stage = AppWindowTests::Stage;
    friend class LauncherTests;
    friend class NotebookPageTests;
    friend class PaneTests;
    friend class AppDutiesTests;

public:
    static bool runAllTests()
    {
        printf("\n=== The shell of the new UI (beta1) ===\n");
        Q::s_failures = 0;
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        QStandardPaths::setTestModeEnabled(true);
        AppWindow::registerTypes();
        {
            SettingsFile settings;
            const QTemporaryDir folder;
            QStringList before;
            for (const NotebookInfo& book : NotebookLibrary::instance()->recentNotebooks()) {
                before += book.bundlePath;
            }
            Settings::set(Option::welcomed, true);
            Settings::set(Option::look, QStringLiteral("light"));
            ToolState::instance().load();  // a dark system has light pens
            Settings::set(Option::style, QStringLiteral("adwaita"));
            Settings::set(Option::controlSize, QStringLiteral("dense"));
            Settings::set(Option::restoreTabs, false);
            // Only these parts, while working on them
            const QStringList only = qEnvironmentVariable("SN_TEST_PART").split(QLatin1Char('+'), Qt::SkipEmptyParts);
            const auto part = [&](const char* name, const std::function<void()>& run) {
                if (only.isEmpty() || only.contains(QLatin1String(name))) {
                    printf(" %s\n", name);
                    run();
                }
            };
            part("layouts", [&] { layouts(folder); });
            part("pens", [&] { pens(folder); });
            part("sheets", [&] { sheets(folder); });
            part("messages", [&] { messages(folder); });
            part("settings", [&] { settingsPage(folder); });
            part("shortcuts", [&] { shortcuts(folder); });
            part("tray", [&] { tray(folder); });
            part("restore", [&] { restore(folder); });
            part("closing", [&] { closing(folder); });
            part("upgrade", [&] { upgrade(folder); });
            part("choosing", [&] { choosing(folder); });
            part("tabbing", [&] { tabbing(folder); });
            part("leaving", [&] { leaving(folder); });
            part("system", [&] { system(folder); });
            for (const NotebookInfo& book : NotebookLibrary::instance()->recentNotebooks()) {
                if (!before.contains(book.bundlePath)) {
                    NotebookLibrary::instance()->removeFromRecent(book.bundlePath);
                }
            }
            NotebookLibrary::instance()->save();
        }
        QStandardPaths::setTestModeEnabled(false);
        printf("%s\n", Q::s_failures ? "=== The shell: FAILED ===" : "=== The shell: PASSED ===");
        return Q::s_failures == 0;
    }

private:
    static void check(bool ok, const char* what) { Q::check(ok, what); }
    static QuickTools* tools(Stage& stage) { return stage.app.findChild<QuickTools*>(); }
    static QString sheet(Stage& stage) { return stage.app.talk().sheet().value(QStringLiteral("name")).toString(); }
    static QString title(Stage& stage) { return stage.app.talk().sheet().value(QStringLiteral("title")).toString(); }

    static QQuickItem* find(Stage& stage, const char* name) { return Q::Stage::find(stage.app.root(), QLatin1String(name)); }

    /// The one in front: sheets that slide away are still there.
    static QQuickItem* top(Stage& stage)
    {
        QQuickItem* found = nullptr;
        for (QQuickItem* frame : find(stage, "sheets")->childItems()) {
            if (frame->property("open").toBool() && (!found || frame->z() > found->z())) {
                found = frame;
            }
        }
        return found ? Q::Stage::find(found, QLatin1String("sheet")) : nullptr;
    }
    static void shot(Stage& stage, const char* name)
    {
        if (qEnvironmentVariableIsSet("SN_TEST_SHOT")) {
            stage.grab().save(QStringLiteral("%1/%2.png").arg(qEnvironmentVariable("SN_TEST_SHOT"), QLatin1String(name)));
        }
    }
    static QRectF place(const QQuickItem* item) { return item->mapRectToScene(QRectF(0, 0, item->width(), item->height())); }

    static bool clickIn(Stage& stage, QQuickItem* where, const char* name)
    {
        return where && stage.click(Q::Stage::find(where, QLatin1String(name)));
    }

    /// A notebook with a name and a stroke, saved
    static QString book(Stage& stage, const QTemporaryDir& folder, const QString& name, bool edgeless = false)
    {
        stage.app.newNotebook(edgeless);
        Q::pump(300);
        stage.notebook()->name = name;
        tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        const QString path = folder.filePath(name + QStringLiteral(".snb"));
        QDir(path).removeRecursively();
        check(stage.app.documents().saveDocumentAs(stage.notebook(), path), "a notebook");
        return path;
    }

    static void size(Stage& stage, QSize to)
    {
        stage.app.window().frame()->resize(to);
        Q::pump(400);
    }

    static void layouts(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        book(stage, folder, QStringLiteral("Layouts"));
        FormFactor& form = stage.app.form();
        check(form.layout() == QLatin1String("tray") && form.isRoomy() && find(stage, "tray"), "tabs and tray in a large window");
        tools(stage)->pick(QStringLiteral("lasso"));
        size(stage, {400, 800});
        check(form.layout() == QLatin1String("phone") && find(stage, "rail") && !find(stage, "tray"), "a phone's when it is narrow");
        check(place(find(stage, "rail")).bottom() >= 799 && place(find(stage, "rail")).width() == 400, "with the pens at the lower edge");
        check(tools(stage)->tool() == QLatin1String("lasso"), "the tool stays in the hand");
        const QSizeF canvas(stage.view()->width(), stage.view()->height());
        check(canvas == QSizeF(400, 800), "the page has the whole window");
        size(stage, {800, 400});
        check(form.layout() == QLatin1String("pens") && form.isLow() && place(find(stage, "rail")).left() <= 0, "pens at the side when it is low");
        check(place(find(stage, "rail")).bottom() <= 400 && place(find(stage, "add")).bottom() <= 400, "all of it inside");
        size(stage, {1200, 800});
        check(form.layout() == QLatin1String("tray"), "and back");
        stage.app.run(QStringLiteral("view.pens_at_edge"));
        Q::pump(300);
        check(form.layout() == QLatin1String("pens") && Settings::get(Option::layout) == QLatin1String("pens"), "the user can have the pens there, too");
        Settings::set(Option::hand, QStringLiteral("left"));
        Q::pump(300);
        check(form.side() == QLatin1String("right") && place(find(stage, "rail")).right() >= 1199, "for the left hand they are at the right");
        Settings::remove(Option::hand);
        stage.app.run(QStringLiteral("view.pens_at_edge"));
        Q::pump(300);

        for (int i = 0; i < 300; ++i) {
            stage.view()->session()->appendPage();
        }
        emit stage.app.changed();
        const qreal wide = stage.view()->width();
        stage.click("sidebarButton");
        Q::pump(300);
        check(stage.app.isSidebarOpen() && qAbs(wide - stage.view()->width() - 320) < 1, "the sidebar makes room for itself");
        QQuickItem* pages = find(stage, "pages");
        const auto cells = [&] { return pages ? pages->property("contentItem").value<QQuickItem*>()->childItems().size() : 0; };
        check(cells() > 10 && cells() < 80, "with only the pages that are seen");
        stage.click("pages", "page5");
        check(stage.app.pageNumber() == 5, "a tap goes to one");
        size(stage, {700, 800});
        check(stage.view()->width() == 700, "where there is less room it covers the page");
        Q::click(stage, {600, 500});
        Q::pump(300);
        check(!stage.app.isSidebarOpen(), "and goes when the page is touched");
        size(stage, {1200, 800});
        stage.app.setSidebarOpen(false);
        Settings::remove(Option::sidebarOpen);
        Q::pump(300);
        stage.click("pageSign");
        check(stage.app.talk().sheet().value(QStringLiteral("name")) == QLatin1String("pages"), "the sign with the page opens the overview");
        stage.app.back();
        Q::pump(300);
        stage.app.setSidebarOpen(false);
        Settings::remove(Option::sidebarOpen);
        stage.notebook()->clearModified();
    }

    static void pens(const QTemporaryDir& folder)
    {
        Settings::set(Option::layout, QStringLiteral("pens"));
        Stage stage({1200, 800});
        book(stage, folder, QStringLiteral("Pens"));
        QuickTools* all = tools(stage);
        const qsizetype had = all->pens().size();
        check(had == 4 && all->pen() >= 0, "four finished pens, and one of them is in the hand");
        stage.click("rail", "pen1");
        check(all->pen() == 1, "a tap takes one");
        stage.click("rail", "pen1");
        QQuickItem* beside = find(stage, "beside");
        check(stage.app.panel() == QLatin1String("pen") && beside->isVisible(), "another one opens what it is");
        const QColor before = all->pens()[1].toMap().value(QStringLiteral("color")).value<QColor>();
        stage.click("beside", "color2");
        const QColor now = all->pens()[1].toMap().value(QStringLiteral("color")).value<QColor>();
        check(now != before && all->pens().size() == had, "another colour, for this pen only");
        stage.click("beside", "kind");
        clickIn(stage, Q::Stage::find(beside, QLatin1String("kind")), "choice1");
        check(all->tool() == QLatin1String("marker") && all->pen() == 1, "it can become a marker");
        clickIn(stage, Q::Stage::find(beside, QLatin1String("kind")), "choice0");
        stage.click("beside", "addPen");
        check(all->pens().size() == had + 1 && all->pen() == int(had), "a new one like it");
        stage.click("beside", "removePen");
        check(all->pens().size() == had && all->pen() >= 0, "and gone again");
        check(stage.app.talk().canUndo() && stage.click("undoTold") && all->pens().size() == had + 1, "which can be taken back");
        stage.app.removePen(int(had));
        stage.click("rail", "pen2");
        const QColor ink = all->pens()[2].toMap().value(QStringLiteral("color")).value<QColor>();
        stage.write({400, 500}, {600, 530});
        check(lastStroke(stage) == ink, "it writes in its colour");
        stage.click("rail", "eraser");
        check(all->tool() == QLatin1String("eraser"), "the eraser lies beside them");
        stage.click("rail", "eraser");
        stage.click("beside", "mode1");
        check(stage.app.panel() == QLatin1String("eraser") && all->eraserMode() == 1, "with what it takes away");
        stage.click("rail", "add");
        stage.click("beside", "laser");
        check(all->tool() == QLatin1String("laser") && stage.app.panel().isEmpty(), "other tools are under +");
        stage.click("rail", "text");
        check(all->tool() == QLatin1String("text"), "text is beside the pens");
        stage.click("name");
        check(stage.app.panel() == QLatin1String("tabs") && find(stage, "tabs")->isVisible(), "the name opens the open notebooks");
        stage.app.back();
        size(stage, {400, 800});
        stage.click("rail", "pen0");
        stage.click("rail", "pen0");
        Q::pump(300);
        check(sheet(stage) == QLatin1String("pen") && top(stage) && place(top(stage)).left() == 0, "on a phone they open from below");
        stage.app.back();
        ToolState::instance().setEraserMode(EraserMode(0));
        Settings::remove(Option::layout);
        stage.notebook()->clearModified();
    }

    static QColor lastStroke(Stage& stage)
    {
        const Page* page = stage.notebook()->page(0);
        const VectorLayer* layer = page ? page->activeLayer() : nullptr;
        return layer && !layer->strokes().isEmpty() ? layer->strokes().last().color : QColor();
    }

    static void sheets(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        book(stage, folder, QStringLiteral("Sheets"));
        Talk& talk = stage.app.talk();
        const qsizetype had = Q::strokes(*stage.notebook());
        int answer = -2;
        talk.ask(QStringLiteral("First?"), QString(), {QStringLiteral("Yes"), QStringLiteral("No")}, [&](int button) { answer = button; });
        talk.open(QStringLiteral("licences"));
        Q::pump(400);
        QQuickItem* second = top(stage);
        check(second && qAbs(place(second).center().x() - 600) < 1 && qAbs(place(second).center().y() - 400) < 20 && place(second).bottom() < 790, "in the middle of a large window");
        check(sheet(stage) == QLatin1String("licences"), "one over the other");
        stage.app.back();
        Q::pump(400);
        check(sheet(stage) == QLatin1String("question") && answer == -2, "Back closes only the one on top");
        clickIn(stage, top(stage), "button1");
        check(answer == 1 && !talk.isOpen(), "the other one still wants its answer");
        talk.open(QStringLiteral("licences"));
        Q::pump(400);
        Q::click(stage, {60, 700});
        Q::pump(400);
        check(!talk.isOpen() && Q::strokes(*stage.notebook()) == had, "a tap beside it closes it, and writes nothing");

        talk.askForText(QStringLiteral("Name"), QString(), QStringLiteral("abc"), [](int, const QString&) {});
        size(stage, {400, 800});
        check(talk.isOpen() && top(stage) && place(top(stage)).left() == 0 && place(top(stage)).bottom() >= 800, "from below when the window gets narrow");
        check(Q::Stage::find(top(stage), QLatin1String("answer"))->property("text").toString() == QLatin1String("abc"), "with what was typed");
        stage.app.form().setKeyboard(330);
        Q::pump(400);
        check(place(Q::Stage::find(top(stage), QLatin1String("ok"))).bottom() < 800 - 330, "above the keyboard");
        size(stage, {800, 360});
        stage.app.form().setKeyboard(200);
        Q::pump(500);
        const QRectF field = place(Q::Stage::find(top(stage), QLatin1String("answer")));
        check(field.top() > 0 && field.bottom() < 160, "what is typed into is seen, also where there is hardly any room");
        stage.app.form().setKeyboard(0);
        stage.app.back();

        size(stage, {400, 800});
        talk.open(QStringLiteral("licences"));
        Q::pump(400);
        const QRectF at = place(top(stage));
        const QPointF handle(200, at.top() + 14);
        Q::mouse(stage, QEvent::MouseButtonPress, handle, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 10; ++i) {
            Q::mouse(stage, QEvent::MouseMove, handle + QPointF(0, 16 * i), Qt::NoButton, Qt::LeftButton);
            Q::pump(10);
        }
        check(place(top(stage)).top() > at.top() + 80, "it follows the finger");
        Q::mouse(stage, QEvent::MouseButtonRelease, handle + QPointF(0, 160), Qt::LeftButton, Qt::NoButton);
        Q::pump(400);
        check(!talk.isOpen(), "and closes when it is pulled down");
        check(find(stage, "sheets")->childItems().isEmpty(), "nothing is left of them");
        stage.notebook()->clearModified();
    }

    static void messages(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        book(stage, folder, QStringLiteral("Messages"));
        Talk& talk = stage.app.talk();
        bool undone = false;
        talk.say(QStringLiteral("Something is gone"), [&] { undone = true; });
        Q::pump(400);
        QQuickItem* told = find(stage, "told");
        check(told && told->isVisible() && told->opacity() > 0.9, "a message");
        const qsizetype had = Q::strokes(*stage.notebook());
        tools(stage)->pick(QStringLiteral("pen"));
        stage.write({400, 300}, {500, 330});
        check(Q::strokes(*stage.notebook()) == had + 1, "doesn't keep anybody from writing");
        stage.click("undoTold");
        Q::pump(400);
        check(undone && talk.told().isEmpty() && !told->isVisible(), "what it tells can be taken back");

        bool stopped = false;
        const int work = talk.beginWork(QStringLiteral("Working"), [&] { stopped = true; });
        const int other = talk.beginWork(QStringLiteral("Something else"), {});
        talk.setWork(work, 0.4);
        talk.openWork(work, [&] { stopped = true; });
        Q::pump(400);
        talk.endWork(other);
        Q::pump(400);
        check(sheet(stage) == QLatin1String("work") && !talk.work().isEmpty(), "other work ends without taking the sheet along");
        Q::pump(200);
        const auto shown = [&] { return talk.work().value(QStringLiteral("part")).toDouble(); };
        check(qFuzzyCompare(shown(), 0.4), "long work says how far it is");
        check(sheet(stage) == QLatin1String("work"), "in a sheet, if nothing else may be done");
        talk.endWork(work);
        Q::pump(400);
        check(!talk.isOpen() && talk.work().isEmpty() && !stopped, "which goes with it");
        stage.notebook()->clearModified();

        Stage phone({400, 800});
        book(phone, folder, QStringLiteral("Messages on a phone"));
        phone.app.talk().say(QStringLiteral("Something with quite a few words is gone"), [] {});
        Q::pump(400);
        check(place(find(phone, "told")).bottom() < place(find(phone, "redo")).top(), "a message covers no button on a phone");
        phone.notebook()->clearModified();
    }

    /// Qt keeps the moves of a finger for the next frame. While nothing has changed there may be none
    static void fingerAlone()
    {
        QQmlEngine engine;
        QQmlComponent part(&engine);
        part.setData("import QtQuick\nFlickable { contentHeight: 3000; boundsBehavior: Flickable.StopAtBounds }", QUrl());
        struct Plain {
            QuickWindow window;
            QQuickWindow* content() const { return window.content(); }
        } plain;
        auto* const list = qobject_cast<QQuickItem*>(part.create());
        list->setParent(&engine);
        plain.content()->resize(400, 400);
        plain.window.setItem(list);
        plain.window.show();
        Q::pump(500);
        QPointF at(200, 350);
        Q::fingers(plain, QEvent::TouchBegin, {{1, QEventPoint::Pressed, at}});
        Q::pump(300);
        for (int i = 0; i < 60; ++i) {
            at -= QPointF(0, 2);
            Q::fingers(plain, QEvent::TouchUpdate, {{1, QEventPoint::Updated, at}});
        }
        Q::pump(50);
        check(list->property("contentY").toReal() > 60, "a list follows the finger, not only once it is lifted");
        Q::fingers(plain, QEvent::TouchEnd, {{1, QEventPoint::Released, at}});
        list->setParentItem(nullptr);
    }

    static void settingsPage(const QTemporaryDir& folder)
    {
        fingerAlone();
        Stage stage({1200, 800});
        book(stage, folder, QStringLiteral("Settings"));
        stage.app.run(QStringLiteral("app.settings"));
        Q::pump(500);
        QQuickItem* page = find(stage, "settings");
        check(page && stage.app.cover() == QLatin1String("settings"), "the settings are a page");
        if (!page) {
            return;
        }
        const bool before = Settings::get(Option::trayFolds);
        stage.click("option ui/trayFolds");
        check(Settings::get(Option::trayFolds) != before, "a tap on a line changes it");
        stage.click("option ui/trayFolds");
        clickIn(stage, find(stage, "option touchGestureMode"), "choice1");
        check(Settings::get(Option::touchGestureMode) == 1 && stage.view()->touchGestureMode() == TouchGestureMode::YAxisOnly, "at once, also for what is open");
        Settings::remove(Option::touchGestureMode);
        const auto height = [&](const char* name) { return find(stage, name) ? find(stage, name)->height() : 0.0; };
        check(height("option palmRejection/delayMs") < 1, "what makes no sense isn't there");
        stage.click("option palmRejection/enabled");
        Q::pump(100);
        check(height("option palmRejection/delayMs") > 40, "until it does");
        Settings::remove(Option::palmRejection);

        stage.click("part look");
        Q::pump(200);
        stage.click("style material");
        check(Settings::get(Option::style) == QLatin1String("material"), "another style");
        stage.click("settings", "style adwaita");
        {
            struct System final : OwnFilesTests::Place {
                QStringList chosen;
                void pickFiles(const QString&, const QString&, const QStringList&, const PickedFiles& done) override { done(chosen, true); }
            } chooser;
            const auto until = [](const std::function<bool()>& there) {
                for (int i = 0; i < 60 && !there(); ++i) {
                    Q::pump(50);
                }
                return there();
            };
            stage.click("option own");
            Q::pump(400);
            QQuickItem* own = find(stage, "own");
            check(sheet(stage) == QLatin1String("own") && own && own->property("count").toInt() == 0, "a sheet for one's own fonts and styles");
            chooser.chosen = QStringList{chooser.put(QStringLiteral("Kaveet.ttf"), OwnFilesTests::fontCalled("Kaveet")),
                                        chooser.put(QStringLiteral("sea.json"), R"({"name": "Sea", "basedOn": "winui"})")};
            stage.click("sheet", "add");
            check(until([&] { return own->property("count").toInt() == 2; }), "what was chosen is there");
            check(!QFileInfo::exists(chooser.chosen.first()), "the copy of it isn't");
            if (const QString out = qEnvironmentVariable("SN_TEST_PICTURES"); !out.isEmpty() && QDir().mkpath(out)) {
                for (const QSize& window : {QSize(1200, 800), QSize(360, 800)}) {
                    size(stage, window);
                    for (const char* look : {"light", "dark"}) {
                        Settings::set(Option::look, QLatin1String(look));
                        Settings::set(Option::style, QLatin1String(*look == 'l' ? "adwaita" : "material"));
                        Q::pump(400);
                        stage.grab().save(QStringLiteral("%1/own-%2-%3.png").arg(out).arg(window.width()).arg(QLatin1String(look)));
                    }
                }
                stage.app.talk().close();
                Q::pump(400);
                stage.grab().save(out + QStringLiteral("/own-page.png"));
                Settings::set(Option::look, QStringLiteral("light"));
                Settings::set(Option::style, QStringLiteral("adwaita"));
                size(stage, {1200, 800});
                stage.grab().save(out + QStringLiteral("/own-page-wide.png"));
                stage.app.talk().open(QStringLiteral("own"));
                Q::pump(400);
                own = find(stage, "own");
            }
            chooser.chosen = QStringList{chooser.from.filePath(QStringLiteral("film.mp4"))};
            stage.click("sheet", "add");
            check(until([&] { return sheet(stage) == QLatin1String("question"); }), "what can't be used is told");
            stage.app.talk().close();
            Q::pump(400);
            stage.app.talk().close();
            Q::pump(400);
            check(find(stage, "style sea") != nullptr, "the style is among the others");
            stage.click("style sea");
            check(Settings::get(Option::style) == QLatin1String("sea"), "and can be chosen");
            stage.app.talk().open(QStringLiteral("own"));
            Q::pump(400);
            clickIn(stage, find(stage, "own0"), "drop");
            Q::pump(400);
            check(sheet(stage) == QLatin1String("question"), "nothing goes without a question");
            stage.app.talk().answer(0);
            Q::pump(400);
            check(find(stage, "own")->property("count").toInt() == 1 && !Settings::has(Option::style), "the usual style is back");
            stage.app.talk().close();
            Q::pump(400);
            Settings::set(Option::style, QStringLiteral("adwaita"));
        }
        stage.click("part paper");
        Q::pump(200);
        stage.click("option paper/size");
        Q::pump(300);
        check(stage.app.panel() == QLatin1String("option"), "a list");
        stage.click("optionMenu", "entry2");
        check(Settings::get(Option::pageWidth) == 794 && Settings::get(Option::pageHeight) == 1123, "A4");
        clickIn(stage, find(stage, "option paper/color"), "color #fdf8ea");
        check(Settings::get(Option::paperColor) == QLatin1String("#fdf8ea"), "the colour of the paper");
        clickIn(stage, find(stage, "option paper/color"), "color ");
        check(!Settings::has(Option::paperColor), "and as light as the app again");
        Settings::remove(Option::pageWidth);
        Settings::remove(Option::pageHeight);

        page->setProperty("text", QStringLiteral("palm"));
        Q::pump(300);
        QQuickItem* list = find(stage, "options");
        const int found = list->property("count").toInt();
        check(found >= 3 && found < 8 && find(stage, "option palmRejection/enabled"), "searching finds it");
        page->setProperty("text", QStringLiteral("no such thing"));
        Q::pump(200);
        check(list->property("count").toInt() == 0, "or nothing");
        page->setProperty("text", QString());

        stage.click("part keys");
        Q::pump(300);
        const qsizetype rows = list->property("contentItem").value<QQuickItem*>()->childItems().size();
        check(list->property("count").toInt() > 80 && rows < 45, "of a hundred shortcuts only those are made that are seen");
        {
            const auto turn = [&](int notches, int angle) {
                const QPointF at = list->mapToScene(QPointF(list->width() / 2, list->height() / 2));
                for (int i = 0; i < notches; ++i) {
                    QWheelEvent wheel(at, stage.content()->mapToGlobal(at), QPoint(), QPoint(0, angle), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
                    QCoreApplication::sendEvent(stage.content(), &wheel);
                    Q::pump(15);
                }
                Q::pump(300);
                return list->property("contentY").toReal();  // (where it begins is only guessed on the way)
            };
            const qreal notch = WheelGlide::notch();
            const qreal little = notch / 9;  // the list may find out on the way that it begins a few pixels lower
            check(qAbs(turn(10, -120) - 10 * notch) < little, "ten notches of the wheel go ten times as far as one, however fast");
            check(qAbs(turn(12, -30) - 13 * notch) < little, "a wheel with finer steps, too");
            check(qAbs(turn(3, 120) - 10 * notch) < little, "and back");
            check(turn(30, 120) < 1, "not beyond the end");
            stage.click("part language");
            Q::pump(200);
            check(find(stage, "option app/language") && find(stage, "option handwriting/byItself") && find(stage, "option reading"), "the language has a page, with that of the handwriting");
        }
        // Every page to its end, with a finger, also where only a little of it fits
        auto* const thorough = stage.app.findChild<Thorough*>();
        const auto swipe = [&stage, thorough](QPointF from, QPointF to) {
            Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, from}});
            for (int i = 1; i <= 12; ++i) {
                Q::pump(16);
                emit thorough->changed();  // as while handwriting is read
                emit stage.app.state().viewChanged(stage.app.state().view());
                Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, from + (to - from) * i / 12.0}});
            }
            Q::pump(100);  // it stands still, so it doesn't go on by itself
            Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, to}});
        };
        for (const QSize& window : {QSize(720, 360), QSize(1200, 800)}) {
            size(stage, window);
            for (const char* part : {"look", "language", "paper", "books", "about", "pen"}) {
                stage.app.setPart(QLatin1String(part));
                Q::pump(300);
                const auto left = [&] { return list->property("originY").toReal() + list->property("contentHeight").toReal() - list->height() - list->property("contentY").toReal(); };
                for (int i = 0; i < 12 && left() > 1; ++i) {
                    const QPointF at = list->mapToScene(QPointF(list->width() - 20, list->height() - 20));
                    swipe(at, at - QPointF(0, list->height() - 40));
                    Q::pump(300);
                }
                check(left() < 2, part);
            }
        }
        for (const char* part : {"books", "about", "look", "pen"}) {
            stage.click(qPrintable(QStringLiteral("part ") + QLatin1String(part)));
            Q::pump(200);
            check(list->property("count").toInt() > 3, part);
        }
        const qsizetype had = Q::strokes(*stage.notebook());
        stage.write({500, 700}, {700, 720});
        check(Q::strokes(*stage.notebook()) == had, "a pen on it doesn't write below");

        // The sizes come a moment after the page, and the line may break then
        for (const QSize& window : {QSize(1200, 800), QSize(600, 960), QSize(700, 900), QSize(230, 800)}) {
            size(stage, window);
            stage.click("part about");
            Q::pump(200);
            stage.click("part books");
            Q::pump(600);
            list->setProperty("contentY", list->property("contentHeight").toReal() - list->height() + list->property("originY").toReal());
            Q::pump(300);
            QQuickItem* row = find(stage, "option storage");
            QQuickItem* legend = find(stage, "legend");
            const qreal below = row && legend ? row->height() - legend->mapToItem(row, QPointF(0, legend->childrenRect().bottom())).y() : -1;
            check(below > 8 && below < 30, "what takes room is told in full");
            const auto line = [&] { return row->parentItem()->parentItem(); };
            check(row && qAbs(line()->height() - row->height()) < 1, "and its line in the list is as high");
        }
        size(stage, {1200, 800});

        size(stage, {400, 800});
        stage.app.setPart(QString());
        Q::pump(200);
        check(stage.click("part paper") && stage.app.part() == QLatin1String("paper"), "on a phone first the list, then the page");
        Q::pump(200);
        stage.click("option paper/size");
        Q::pump(400);
        check(sheet(stage) == QLatin1String("choice"), "a list comes from below there");
        stage.app.back();
        check(stage.app.back() && stage.app.part().isEmpty() && !stage.app.cover().isEmpty(), "Back goes to the list");
        check(stage.app.back() && stage.app.cover().isEmpty() && stage.app.page() == QLatin1String("notebook"), "and then to the notebook");
        Q::pump(500);
        check(!find(stage, "settings"), "nothing is kept of it");
        stage.notebook()->clearModified();
    }

    static void shortcuts(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        book(stage, folder, QStringLiteral("Shortcuts"));
        if (QGuiApplication::focusWindow() != stage.app.window().frame()) {
            printf("       (not tested: the window didn't get the focus)\n");
            return;
        }
        ShortcutManager* keys = ShortcutManager::instance();
        const auto record = [&](const char* id, const std::function<void()>& press) {
            stage.app.talk().open(QStringLiteral("key"), {{QStringLiteral("id"), QLatin1String(id)}});
            Q::pump(400);
            press();
            const bool used = Q::Stage::find(top(stage), QLatin1String("used"))->isVisible();
            clickIn(stage, top(stage), "ok");
            Q::pump(350);
            return used;
        };
        check(!record("tool.pen", [&] { Q::key(stage, Qt::Key_Q, QStringLiteral("q")); }), "a free key");
        check(keys->shortcutForAction(QStringLiteral("tool.pen")) == QLatin1String("Q"), "is recorded");
        tools(stage)->pick(QStringLiteral("lasso"));
        Q::key(stage, Qt::Key_B, QStringLiteral("b"));
        check(tools(stage)->tool() == QLatin1String("lasso"), "the old one does nothing now");
        Q::key(stage, Qt::Key_Q, QStringLiteral("q"));
        check(tools(stage)->tool() == QLatin1String("pen"), "the new one does");
        check(record("tool.pen", [&] { Q::key(stage, Qt::Key_E, QStringLiteral("e")); }), "one that is used says so");
        check(keys->shortcutForAction(QStringLiteral("tool.pen")) == QLatin1String("E")
                  && keys->shortcutForAction(QStringLiteral("tool.eraser")).isEmpty(), "and is taken away there");
        record("tool.pen", [&] { Q::key(stage, Qt::Key_Tab, QStringLiteral("\t"), Qt::ControlModifier | Qt::AltModifier); });
        check(keys->shortcutForAction(QStringLiteral("tool.pen")) == QLatin1String("Ctrl+Alt+Tab"), "Tab is a key like others there");
        check(keys->shortcutForAction(QStringLiteral("tool.eraser")) == QLatin1String("E"), "what gave way comes back");
        record("tool.pen", [&] { clickIn(stage, top(stage), "wipe key"); });
        check(keys->shortcutForAction(QStringLiteral("tool.pen")).isEmpty(), "none at all");
        keys->loadUserShortcuts();
        check(keys->shortcutForAction(QStringLiteral("tool.pen")).isEmpty() && keys->isUserOverridden(QStringLiteral("tool.pen")), "also after the next start");
        record("tool.pen", [&] {
            QQuickItem* field = Q::Stage::find(top(stage), QLatin1String("keys"));
            Q::click(stage, field->mapToScene(QPointF(20, 20)), Qt::MiddleButton);
        });
        check(keys->mouseForAction(QStringLiteral("tool.pen")) == QLatin1String("Middle"), "a button of the mouse");
        keys->resetAllToDefaults();
        keys->saveUserShortcuts();
        check(keys->shortcutForAction(QStringLiteral("tool.pen")) == QLatin1String("B"), "all as it was");
        Q::key(stage, Qt::Key_2, QStringLiteral("2"));
        check(tools(stage)->pen() == 1, "2 takes the second finished pen");
        stage.notebook()->clearModified();
    }

    static void tray(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        book(stage, folder, QStringLiteral("Tray"));
        QuickTools* all = tools(stage);
        const QStringList usual = all->tray();
        stage.app.talk().open(QStringLiteral("tray"));
        Q::pump(400);
        clickIn(stage, Q::Stage::find(top(stage), QLatin1String("tool laser")), "turn");
        check(!all->tray().contains(QStringLiteral("laser")) && !stage.in("tray", "laser"), "a tool can be left out of the tray");
        clickIn(stage, Q::Stage::find(top(stage), QLatin1String("tool laser")), "turn");
        check(all->tray().last() == QLatin1String("laser"), "and comes back at the end");
        const QQuickItem* grip = Q::Stage::find(Q::Stage::find(top(stage), QLatin1String("tool eraser")), QLatin1String("grip"));
        Q::pump(300);
        const QPointF from = grip->mapToScene(QPointF(22, 24));
        Q::mouse(stage, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 20; ++i) {
            Q::mouse(stage, QEvent::MouseMove, from - QPointF(0, i * 7.5), Qt::NoButton, Qt::LeftButton);
            Q::pump(10);
        }
        Q::mouse(stage, QEvent::MouseButtonRelease, from - QPointF(0, 150), Qt::LeftButton, Qt::NoButton);
        Q::pump(300);
        check(all->tray().first() == QLatin1String("eraser"), "dragged to the beginning");
        check(top(stage) != nullptr, "which doesn't close the sheet");
        clickIn(stage, top(stage), "reset");
        check(all->tray() == usual, "as it was");
        stage.app.back();
        all->pickPen(0);
        QQuickItem* tray = find(stage, "tray");
        tray->setProperty("more", true);
        Q::pump(300);
        stage.click("tray", "pen1");
        check(all->pen() == 1, "finished pens are first under the pen");
        const qreal low = tray->height();
        const auto place = [&](const char* name) { return find(stage, name)->mapToScene(QPointF()); };
        const qreal before = place("pen0").x();
        stage.click("tray", "shapes");
        Q::pump(700);
        shot(stage, "shapes");
        check(qAbs(tray->height() - low) < 1 && place("pen0").x() < before - 40 && qAbs(place("polygon").y() - place("shapes").y()) < 2 && place("line").x() > place("shapes").x(),
              "shapes are in the row of the pens, which make room");
        stage.click("tray", "line");
        check(all->isStraight(), "and straight lines");
        stage.click("tray", "rectangle");
        check(all->shape() == QLatin1String("rectangle"), "or other shapes");
        stage.click("tray", "shapes");
        stage.notebook()->clearModified();
    }

    static void restore(const QTemporaryDir& folder)
    {
        Settings::set(Option::restoreTabs, true);
        QStringList paths;
        {
            Stage stage({1200, 800});
            for (const char* name : {"One", "Two", "Three"}) {
                paths += book(stage, folder, QLatin1String(name));
            }
            stage.app.setTab(1);
            Q::pump(200);
            stage.app.keepSession();
        }
        const QStringList names{QStringLiteral("One"), QStringLiteral("Two"), QStringLiteral("Three")};
        const auto again = [&](const std::function<void(Stage&)>& look) {
            Stage stage({1200, 800});
            stage.app.restoreTabs();
            Q::pump(300);
            look(stage);
        };
        again([&](Stage& stage) {
            check(stage.app.tabs() == names && stage.app.tab() == 1 && stage.app.page() == QLatin1String("notebook"), "what was open is open again");
            check(stage.app.documents().documentCount() == 1, "but only the one that is seen is loaded");
            stage.click("tab2");
            Q::pump(200);
            check(stage.app.documents().documentCount() == 2 && Q::strokes(*stage.notebook()) == 1, "another one when it is looked at");
            stage.app.closeTab(0);
            Q::pump(100);
            check(stage.app.tabs() == names.mid(1) && stage.app.tab() == 1, "one that wasn't looked at can be closed");
            stage.app.openNotebook(paths[0]);
            Q::pump(200);
            check(stage.app.tabs().size() == 3, "and opened again");
            stage.app.openNotebook(paths[1]);
            check(stage.app.tabs().size() == 3 && stage.app.tab() == 0, "none is opened twice");
            QQuickItem* second = find(stage, "tab1");
            Q::touch(stage, second->mapToScene(QPointF(40, second->height() / 2)));
            Q::pump(300);
            check(stage.app.tabs().size() == 3 && stage.app.tab() == 1, "a finger changes the tab, and closes none");
            stage.app.setTab(0);
            Q::pump(300);
            stage.app.showLauncher();
            stage.app.keepSession();
        });
        again([&](Stage& stage) {
            check(stage.app.page() == QLatin1String("launcher") && stage.app.tabs().size() == 3, "it was the launcher: it is again");
            check(stage.app.documents().documentCount() == 0, "with nothing loaded");
            stage.app.run(QStringLiteral("navigation.launcher"));
            Q::pump(300);
            check(stage.app.page() == QLatin1String("notebook") && stage.view(), "the notebook is one step away");
            stage.app.keepSession();
        });
        QDir(paths[2]).rename(paths[2], paths[2] + QStringLiteral(".gone"));
        Settings::set(Option::openingTabs, true);
        again([&](Stage& stage) {
            check(stage.app.page() == QLatin1String("launcher"), "if it crashed while opening them, it begins with the launcher");
            check(stage.app.tabs().size() == 2, "what is gone is no tab");
            stage.app.setTab(0);
            Q::pump(300);
            check(stage.view() != nullptr, "the user can try again");
        });
        const QString pdf = folder.filePath(QStringLiteral("Only read.pdf"));
        {
            QPdfWriter writer(pdf);
            QPainter(&writer).drawText(400, 400, QStringLiteral("A page"));
        }
        again([&](Stage& stage) {
            stage.app.openFile(pdf);
            Q::pump(300);
            check(stage.view() != nullptr, "a PDF");
            stage.app.saveNow();
        });
        again([&](Stage& stage) {
            check(stage.app.tabs().last() == QLatin1String("Only read") && stage.notebook() && stage.notebook()->pdfPath() == pdf, "that was only read is there again");
        });
        Settings::set(Option::restoreTabs, false);
        again([&](Stage& stage) { check(stage.app.tabs().isEmpty(), "not if the user doesn't want it"); });
        Settings::remove(Option::lastOpenTabs);
    }

    static void closing(const QTemporaryDir& folder)
    {
#ifdef Q_OS_UNIX
        Stage stage({1200, 800});
        const QString first = book(stage, folder, QStringLiteral("First"));
        const QString path = book(stage, folder, QStringLiteral("Locked"));
        stage.write({400, 500}, {600, 530});
        const auto lock = [&](bool on) {
            QDirIterator it(path, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            QStringList all{path};
            while (it.hasNext()) {
                all += it.next();
            }
            for (const QString& dir : std::as_const(all)) {
                QFile::setPermissions(dir, on ? QFile::ReadOwner | QFile::ExeOwner : QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            }
        };
        lock(true);
        if (QTemporaryFile probe(path + QStringLiteral("/probe")); probe.open()) {
            lock(false);
            printf("       (not tested: this user may write everywhere)\n");
            stage.notebook()->clearModified();
            return;
        }
        stage.app.setTab(0);
        bool closed = false;
        stage.app.closeAll([&] { closed = true; });
        Q::pump(500);
        check(!closed && sheet(stage) == QLatin1String("question") && title(stage).contains(QLatin1String("Locked")), "one can't be saved: it asks");
        check(stage.app.tab() == 1 && stage.app.tabs().size() == 2, "shows which, and has closed none");
        stage.app.quit();  // the X once more
        check(!stage.app.m_quitting, "the question comes first");
        clickIn(stage, top(stage), "button1");
        Q::pump(300);
        check(!closed && stage.app.tabs().size() == 2 && !stage.app.talk().isOpen(), "kept open, all stay");
        stage.app.closeAll([&] { closed = true; });
        Q::pump(300);
        stage.app.back();
        Q::pump(300);
        check(!closed && stage.app.tabs().size() == 2, "so they do without an answer");
        stage.app.closeTab(1);
        Q::pump(300);
        lock(false);
        stage.app.back();
        stage.write({400, 550}, {600, 580});
        stage.app.closeTab(1);
        Q::pump(400);
        check(stage.app.tabs().size() == 1, "once it can be saved it closes without a word");
        stage.app.openNotebook(path);
        Q::pump(300);
        check(Q::strokes(*stage.notebook()) == 3, "with all that was written");
        stage.write({400, 600}, {600, 630});
        lock(true);
        stage.app.closeAll([&] { closed = true; });
        Q::pump(400);
        clickIn(stage, top(stage), "button2");
        Q::pump(300);
        check(closed && stage.app.tabs().isEmpty(), "or it closes without the changes");
        lock(false);
#endif
    }

    /// A notebook of 1.6.3: the copy for 1.x is made in the background, and is asked about if it can't be.
    static void upgrade(const QTemporaryDir& folder)
    {
        const QString from = QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/notebooks/v3/");
        const QStringList old = QDir(from).entryList({QStringLiteral("*.snb")}, QDir::Dirs);
        if (old.isEmpty()) {
            check(false, "there are old notebooks");
            return;
        }
        Settings::remove(Option::toldAboutUpgrade);
        const auto bring = [&](const char* where, qint64 more) {
            const QString path = folder.filePath(QLatin1String(where) + QLatin1Char('/') + old.first());
            QDir().mkpath(QFileInfo(path).absolutePath());
            BundleSave::copyFolder(from + old.first(), path);
            QFile::copy(from + QStringLiteral("paper.pdf"), QFileInfo(path).absolutePath() + QStringLiteral("/paper.pdf"));
            if (more > 0) {
                QFile big(path + QStringLiteral("/assets/big.bin"));
                QDir().mkpath(path + QStringLiteral("/assets"));
                if (big.open(QIODevice::WriteOnly)) {
                    const QByteArray block(1 << 20, 'x');
                    for (qint64 i = 0; i < more; ++i) {
                        big.write(block);
                    }
                }
            }
            return path;
        };
        Stage stage({1200, 800});
        const QString small = bring("small", 0);
        stage.app.openNotebook(small);
        Q::pump(400);
        if (!stage.view() || !stage.notebook()->needsOldCopy()) {
            check(false, "an old notebook opens");
            return;
        }
        tools(stage)->pick(QStringLiteral("pen"));
        stage.write({500, 400}, {600, 430});
        stage.app.closeTab(0);
        Q::pump(700);
        check(stage.app.tabs().isEmpty() && QFileInfo(QFileInfo(small).absolutePath() + QStringLiteral("/SpeedyNote 1.x copies/") + old.first()).isDir(),
              "a small one is copied and closed");
        check(sheet(stage) == QLatin1String("question"), "the user is told once");
        stage.app.back();
        Q::pump(300);

        const QString large = bring("large", 900);
        stage.app.openNotebook(large);
        Q::pump(400);
        stage.write({500, 400}, {600, 430});
        bool closed = false;
        stage.app.closeAll([&] { closed = true; });
        const bool shown = sheet(stage) == QLatin1String("work");
        if (shown) {
            stage.app.back();
            for (int i = 0; i < 100 && !stage.app.talk().work().isEmpty(); ++i) {
                Q::pump(100);
            }
            if (closed) {
                printf("       (the copy was there before it could be stopped)\n");
            } else {
                check(stage.app.tabs().size() == 1, "a large one shows how far it is, and can be stopped: it stays open");
                stage.app.closeAll([&] { closed = true; });
            }
        } else {
            printf("       (the disk is too fast to see the copy being made)\n");
        }
        QElapsedTimer copying;
        copying.start();
        while (!closed && copying.elapsed() < 90000) {  // 900 MB, on whatever disk
            Q::pump(100);
        }
        printf("       (copied in %.1f s)\n", double(copying.elapsed()) / 1000.0);
        check(closed && stage.app.tabs().isEmpty(), "and closes when the copy is there");
        for (int i = 0; i < 20 && stage.app.talk().isOpen(); ++i) {
            Q::pump(50);
        }
        check(!stage.app.talk().isOpen(), "nothing is left to say");
    }

    /// Whatever is left when the engine is gone crashes later, when the program ends
    static void leaving(const QTemporaryDir& folder)
    {
        QList<QPointer<QQuickItem>> all;
        {
            Stage stage({1200, 800});
            book(stage, folder, QStringLiteral("Leaving"));
            Q::pump(400);
            const std::function<void(QQuickItem*)> add = [&](QQuickItem* item) {
                all += item;
                for (QQuickItem* child : item->childItems()) {
                    add(child);
                }
            };
            add(stage.app.root());
        }
        const auto left = std::count_if(all.cbegin(), all.cend(), [](const QPointer<QQuickItem>& item) { return !item.isNull(); });
        printf("       (%lld of %lld items left)\n", (long long)left, (long long)all.size());
        check(all.size() > 50 && left == 0, "nothing of the window outlives it");
    }

    /// Notes what the UI asks the system for
    struct Pretended final : PlatformServices {
        QList<bool> awake;
        int ticks = 0;
        QColor bar, words;
        Contrast strong;
        bool canKeepAwake() const override { return true; }
        void keepAwake(bool on) override { awake += on; }
        void tick() override { ++ticks; }
        void colorTitleBar(QWindow*, const QColor& back, const QColor& text) override { bar = back; words = text; }
        Contrast contrast() const override { return strong; }
    };

    static void system(const QTemporaryDir& folder)
    {
        Pretended pretended;
        PlatformServices::replace(&pretended);
        {
            Stage stage({1200, 800});
            const QuickTheme& theme = *stage.app.findChild<QuickTheme*>();
            check(pretended.bar == theme.page() && pretended.words == theme.text(), "the title bar is as the launcher");
            check(pretended.awake.isEmpty(), "where nobody writes the screen may go dark");
            book(stage, folder, QStringLiteral("System"));
            check(pretended.awake == QList<bool>{true}, "it stays on in a notebook, said once");
            check(pretended.bar == theme.bar() && theme.bar() != theme.page(), "the title bar is as the tabs");
            stage.app.m_awake.setInterval(300);
            Q::pump(500);
            stage.write({400, 500}, {600, 530});
            pretended.awake.clear();
            Q::pump(200);
            check(pretended.awake.isEmpty(), "for a while after the last touch");
            Q::pump(300);
            check(pretended.awake == QList<bool>{false}, "and no longer");
            stage.write({400, 550}, {600, 580});
            check(pretended.awake == QList<bool>({false, true}), "the next stroke turns it on again");
            Settings::set(Option::keepAwake, false);
            stage.write({400, 600}, {600, 630});
            check(pretended.awake == QList<bool>({false, true, false}), "not if the user doesn't want it");
            Settings::set(Option::keepAwake, true);
            stage.app.showLauncher();
            Q::pump(300);
            check(pretended.awake == QList<bool>({false, true, false, true, false}), "nor in the launcher");
            stage.app.showNotebook();
            Q::pump(800);
            tools(stage)->pick(QStringLiteral("pen"));
            const auto open = [&] { return find(stage, "tray")->property("opened").toBool(); };
            const bool before = open();
            emit Actions::instance().colorsWanted();
            Q::pump(400);
            check(open() != before, "a tap on the pen itself shows its colours");
            if (!open()) {
                emit Actions::instance().colorsWanted();
                Q::pump(400);
            }
            QQuickItem* pen = find(stage, "pen1");
            check(pen && open(), "and the next one hides them");
            if (pen) {
                const QPointF at = pen->mapToScene(QPointF(pen->width() / 2, pen->height() / 2));
                tools(stage)->pick(QStringLiteral("marker"));  // a tap on the pen in use shows its sheet
                Q::pump(200);
                Q::touch(stage, at);
                check(pretended.ticks == 0, "no tick for a tap");
                Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, at}});
                for (int i = 0; i < 100 && pretended.ticks == 0; ++i) {
                    Q::pump(50);
                }
                Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, at}});
                Q::pump(200);
                check(pretended.ticks == 1 && sheet(stage) == QLatin1String("pen"), "one under a finger that holds it");
                printf("       (%d ticks, sheet %s)\n", pretended.ticks, qPrintable(sheet(stage)));
                stage.app.talk().close();
                Q::pump(300);
            }

            pretended.strong = {QColor(0, 0, 0), QColor(255, 255, 255), QColor(26, 235, 255), QColor(0, 0, 0), QColor(255, 255, 0)};
            ThemeManager::instance().setLook(ThemeManager::Look::System);
            check(theme.dark() && theme.page() == QColor(0, 0, 0) && theme.text() == QColor(255, 255, 255), "a contrast theme: its colours at once");
            shot(stage, "contrast-dark");
            pretended.strong = {QColor(255, 255, 255), QColor(0, 0, 0), QColor(55, 0, 110), QColor(255, 255, 255), QColor(0, 0, 159)};
            ThemeManager::instance().setLook(ThemeManager::Look::Dark);
            check(!theme.dark() && theme.page() == QColor(255, 255, 255) && theme.text() == QColor(0, 0, 0), "a light one is light whatever was chosen here");
            shot(stage, "contrast-light");
            pretended.strong = {};
            ThemeManager::instance().setLook(ThemeManager::Look::Light);
        }
        PlatformServices::replace(nullptr);
    }

    static void choosing(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        book(stage, folder, QStringLiteral("Choosing"));
        stage.write({400, 500}, {600, 530});
        stage.app.run(QStringLiteral("edit.select_all"));
        Q::pump(200);
        check(!stage.app.selection().isEmpty() && stage.app.selection().height() > 100, "everything on the page is chosen");
        stage.app.run(QStringLiteral("edit.deselect"));
        Q::pump(200);
        check(stage.app.selection().isEmpty() && Q::strokes(*stage.notebook()) == 2, "and nothing any more");
        stage.app.run(QStringLiteral("edit.select_all"));
        Q::pump(200);
        stage.app.run(QStringLiteral("edit.delete"));
        check(Q::strokes(*stage.notebook()) == 0, "it can be deleted");
        stage.app.run(QStringLiteral("edit.undo"));
        check(Q::strokes(*stage.notebook()) == 2, "and brought back");
        if (QGuiApplication::focusWindow() == stage.app.window().frame()) {
            // Keys whose names are written in more than one way
            stage.app.run(QStringLiteral("edit.select_all"));
            Q::pump(100);
            Q::key(stage, Qt::Key_Delete);
            check(Q::strokes(*stage.notebook()) == 0, "with its key, too");
            stage.app.run(QStringLiteral("edit.undo"));
            stage.app.run(QStringLiteral("document.add_page"));
            Q::key(stage, Qt::Key_Home);
            Q::pump(100);
            const int first = stage.app.pageNumber();
            Q::key(stage, Qt::Key_PageDown);
            Q::pump(100);
            check(first == 1 && stage.app.pageNumber() == 2, "Page Down");
            Q::key(stage, Qt::Key_PageUp);
            Q::pump(100);
        }
        stage.app.run(QStringLiteral("edit.select_all"));
        Q::pump(100);
        stage.app.run(QStringLiteral("navigation.escape"));
        Q::pump(100);
        check(stage.app.selection().isEmpty() && stage.app.page() == QLatin1String("notebook"), "Escape first ends that");
        stage.app.run(QStringLiteral("navigation.escape"));
        Q::pump(400);
        check(stage.app.page() == QLatin1String("launcher"), "then goes to the launcher");
        stage.app.run(QStringLiteral("navigation.escape"));
        Q::pump(400);
        check(stage.app.page() == QLatin1String("notebook"), "and back");
        stage.notebook()->clearModified();
    }

    /// With Tab through everything that is there. What it finds, in order
    static QStringList walk(Stage& stage, int most)
    {
        QStringList found;
        QQuickItem* first = nullptr;
        for (int i = 0; i < most; ++i) {
            Q::key(stage, Qt::Key_Tab, QStringLiteral("\t"));
            QQuickItem* now = stage.content()->activeFocusItem();
            if (now == first) {
                break;
            }
            if (!first) {
                first = now;
            }
            const QVariant says = now ? now->property("says") : QVariant();
            const QObject* named = now ? qmlAttachedAccessible(now) : nullptr;
            QString name = says.toString();
            if (name.isEmpty() && named) {
                name = named->property("name").toString();
            }
            if (name.isEmpty() && !qobject_cast<CanvasItem*>(now)) {
                name = QStringLiteral("?? %1 in %2").arg(now ? QLatin1String(now->metaObject()->className()) : QLatin1String("nothing"),
                                                         now && now->parentItem() ? QLatin1String(now->parentItem()->metaObject()->className()) : QLatin1String("-"));
            }
            found += name;
        }
        return found;
    }

    static const QObject* qmlAttachedAccessible(QQuickItem* item)
    {
        for (const QObject* child : item->children()) {
            if (qstrcmp(child->metaObject()->className(), "QQuickAccessibleAttached") == 0) {
                return child;
            }
        }
        return nullptr;
    }

    static void tabbing(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        if (QGuiApplication::focusWindow() != stage.app.window().frame()) {
            printf("       (not tested: the window didn't get the focus)\n");
            return;
        }
        const auto look = [&](const char* where, const QStringList& wanted, const QStringList& without = {}) {
            const QStringList all = walk(stage, 90);
            const bool nameless = std::any_of(all.begin(), all.end(), [](const QString& name) { return name.startsWith(QLatin1String("??")); });
            const bool has = std::all_of(wanted.begin(), wanted.end(), [&](const QString& name) { return all.contains(name); });
            const bool strange = std::any_of(without.begin(), without.end(), [&](const QString& name) { return all.contains(name); });
            if (nameless || !has || strange) {
                printf("       %s: %s\n", where, qPrintable(all.join(QStringLiteral(" | "))));
            }
            check(!nameless && has && !strange, where);
        };
        look("Tab goes through the launcher", {QStringLiteral("New"), QStringLiteral("Recent"), QStringLiteral("Search notebooks"), QStringLiteral("Settings")},
             {QStringLiteral("Undo")});
        check(stage.app.form().usesKeys(), "and shows where it is");
        book(stage, folder, QStringLiteral("Tabbing"));
        Q::pump(300);
        check(!stage.app.form().usesKeys(), "not to someone with a pen");
        look("through tabs and tray", {QStringLiteral("Pen"), QStringLiteral("Undo"), QStringLiteral("More"), QStringLiteral("Notebooks")},
             {QStringLiteral("Search notebooks")});
        const auto reach = [&](const char* name) {
            for (int i = 0; i < 90; ++i) {
                Q::key(stage, Qt::Key_Tab, QStringLiteral("\t"));
                const QQuickItem* now = stage.content()->activeFocusItem();
                if (now && now->property("says").toString() == QLatin1String(name)) {
                    return true;
                }
            }
            return false;
        };
        check(reach("More"), "to a button");
        Q::key(stage, Qt::Key_Space, QStringLiteral(" "));
        Q::pump(300);
        check(stage.app.panel() == QLatin1String("more"), "that Space presses");
        Q::key(stage, Qt::Key_Down);
        const QString second = stage.content()->activeFocusItem()->property("says").toString();
        check(!second.isEmpty() && second != QLatin1String("More"), "arrows go through the menu");
        Q::key(stage, Qt::Key_Escape);
        Q::pump(200);
        check(stage.app.panel().isEmpty() && stage.content()->activeFocusItem()
                  && stage.content()->activeFocusItem()->property("says").toString() == QLatin1String("More"), "Escape closes it, and the button has the focus again");
        Q::key(stage, Qt::Key_Escape);
        check(stage.app.page() == QLatin1String("notebook") && stage.app.state().view()->host().canvasHasFocus(), "once more, and it is with the page");
        stage.app.run(QStringLiteral("app.settings"));
        Q::pump(500);
        look("through the settings, and nothing below them", {QStringLiteral("Back"), QStringLiteral("Search settings"), QStringLiteral("Appearance"), QStringLiteral("Soft start")},
             {QStringLiteral("Undo"), QStringLiteral("Notebooks, ")});
        Q::key(stage, Qt::Key_Escape);
        Q::pump(500);
        check(stage.app.cover().isEmpty(), "Escape leaves them");
        stage.app.talk().open(QStringLiteral("width"), {{QStringLiteral("index"), 0}});
        Q::pump(400);
        look("through a sheet, and nothing below it", {QStringLiteral("Width"), QStringLiteral("Done")}, {QStringLiteral("Undo"), QStringLiteral("More")});
        stage.app.back();
        Settings::set(Option::layout, QStringLiteral("pens"));
        Q::pump(400);
        look("through the pens at the edge", {QStringLiteral("Pen 1"), QStringLiteral("Eraser"), QStringLiteral("Text"), QStringLiteral("More tools"), QStringLiteral("Undo")});
        Settings::remove(Option::layout);
        stage.notebook()->clearModified();
    }
};
