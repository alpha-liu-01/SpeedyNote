#pragma once

// ============================================================================
// AppDutiesTests - what the app has to do besides its looks (beta1)
// ============================================================================
//
//   speedynote --test-app-duties        (as --test-app-window; SN_TEST_PART as in AppShellTests)
//
// Every action, keys while typing, going back, what the system is asked for, and what
// the user has to know when saving doesn't work.
// ============================================================================

#include "NotebookPageTests.h"
#include "../../app/Back.h"
#include "../../platform/PlatformServices.h"

#include <QAction>

class AppDutiesTests {
    using N = NotebookPageTests;
    using Q = QuickHostTests;
    using Stage = AppWindowTests::Stage;
    using Shell = AppShellTests;

public:
    static bool runAllTests()
    {
        printf("\n=== What the app has to do (beta1) ===\n");
        Q::s_failures = 0;
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        QStandardPaths::setTestModeEnabled(true);
        AppWindow::registerTypes();
        const struct { const char* name; void (*run)(); } tests[] = {
            {"everyAction", everyAction}, {"letters", letters}, {"twoTabs", twoTabs}, {"fullScreen", fullScreen},
            {"asked", asked}, {"goingBack", goingBack}, {"unsaved", unsaved}, {"elsewhere", elsewhere},
            {"untouched", untouched}, {"applied", applied}, {"deletedPage", deletedPage}, {"readText", readText},
            {"marks", marks}, {"keptLayers", keptLayers}, {"trouble", trouble},
        };
        const QStringList only = qEnvironmentVariable("SN_TEST_PART").split(QLatin1Char('+'), Qt::SkipEmptyParts);
        for (const auto& test : tests) {
            if (!only.isEmpty() && !only.contains(QLatin1String(test.name))) {
                continue;
            }
            printf(" %s\n", test.name);
            SettingsFile settings;
            const QTemporaryDir folder;
            N::s_folder = folder.path();
            Settings::set(Option::welcomed, true);
            Settings::set(Option::look, QStringLiteral("light"));
            ToolState::instance().load();  // a dark system has light pens
            Settings::set(Option::style, QStringLiteral("adwaita"));
            Settings::set(Option::controlSize, QStringLiteral("dense"));
            Settings::set(Option::restoreTabs, false);
            Settings::set(Option::notesFolders, QStringList{N::s_folder});
            test.run();
            NotesFolders::instance().finish();
        }
        QStandardPaths::setTestModeEnabled(false);
        printf("%s\n", Q::s_failures ? "=== What the app has to do: FAILED ===" : "=== What the app has to do: PASSED ===");
        return Q::s_failures == 0;
    }

private:
    static void check(bool ok, const char* what) { Q::check(ok, what); }
    static ShortcutManager& shortcuts() { return *ShortcutManager::instance(); }

    /// What the system answers. Tests don't ask the real one.
    struct System final : PlatformServices {
        QStringList asked;
        QString pdf;  ///< What the user will choose

        System() { replace(this); }
        ~System() override { replace(nullptr); }
        void pickPdf(const QString&, const QString& folder, const Picked& done) override
        {
            asked += folder;
            if (!pdf.isEmpty()) {
                done(pdf, QStringLiteral("/where/it/was"));
            }
        }
        bool toBackground() override
        {
            asked += QStringLiteral("background");
            return true;
        }
    };

    static void everyAction()
    {
        Stage stage;
        N::open(stage, N::make(QStringLiteral("One"), 2));
        QStringList idle;
        const QStringList all = shortcuts().allActionIds();
        for (const QString& id : all) {
            // Those of a text are the editor's, while one is written
            if (!Actions::instance().exists(id) && !WordEditor::names().contains(id)) {
                idle += id;
            }
        }
        check(all.size() > 90 && idle.isEmpty(), qPrintable(QStringLiteral("each of %1 actions does something %2").arg(all.size()).arg(idle.join(QLatin1Char(' ')))));
        check(!Actions::instance().run(QStringLiteral("no.such")), "an unknown one doesn't");
    }

    static void letters()
    {
        Settings::set(Option::sidebarOpen, true);
        Stage stage;
        N::open(stage, N::make(QStringLiteral("One"), 2));
        Shell::tools(stage)->pick(QStringLiteral("pen"));
        FindModel& find = N::part<FindModel>(stage);
        stage.app.run(QStringLiteral("app.find"));
        Q::pump(400);
        QObject* const field = QGuiApplication::focusObject();
        if (!find.isOpen() || !field || !field->inherits("QQuickTextInput")) {
            printf("       (not tested: the window didn't get the focus)\n");
            return;
        }
        N::type(stage, QStringLiteral("ehc"));
        check(find.text() == QLatin1String("ehc") && stage.view()->currentTool() == ToolType::Pen, "letters are for the text");
        // The menu bar of the Mac takes the keys first
        const auto fromMenu = [](const char* id) { shortcuts().action(QLatin1String(id))->trigger(); };
        fromMenu("edit.select_all");
        fromMenu("edit.copy");
        Q::pump(50);
        check(QGuiApplication::clipboard()->text() == QLatin1String("ehc"), "Copy in a menu is about the text, too");
        fromMenu("edit.delete");
        check(find.text().isEmpty() && Q::strokes(*stage.notebook()) == 3, "so is Delete");
        fromMenu("edit.paste");
        check(find.text() == QLatin1String("ehc"), "and Paste");
        check(Actions::instance().run(QStringLiteral("tool.eraser")) && stage.view()->currentTool() == ToolType::Eraser, "a button works all the same");
    }

    static void twoTabs()
    {
        Stage stage;
        N::open(stage, N::make(QStringLiteral("One"), 3));
        DocumentViewport* const one = stage.view();
        QuickTools& tools = *Shell::tools(stage);
        tools.pickPen(0);
        N::open(stage, N::make(QStringLiteral("Two"), 3));
        DocumentViewport* const two = stage.view();
        check(one != two && stage.app.tabs().size() == 2, "two tabs");
        const QColor was = one->penColor();
        tools.pickPen(0);
        tools.changePen(0, QStringLiteral("color"), QColor(1, 2, 3));
        check(was != QColor(1, 2, 3) && two->penColor() == QColor(1, 2, 3), "another colour for a pen");
        stage.app.run(QStringLiteral("navigation.next_tab"));
        Q::pump(200);
        tools.pickPen(0);
        check(stage.view() == one && one->penColor() == QColor(1, 2, 3), "is right in the other tab, too");
        stage.app.run(QStringLiteral("navigation.next_page"));
        Q::pump(100);
        check(one->currentPageIndex() == 1 && two->currentPageIndex() == 0, "pages turn in the tab in use");
        stage.app.run(QStringLiteral("tool.eraser"));
        check(one->currentTool() == ToolType::Eraser, "it gets the tool");
        stage.app.run(QStringLiteral("navigation.prev_tab"));
        Q::pump(200);
        check(stage.view() == two && tools.tool() == (two->currentTool() == ToolType::Eraser ? QLatin1String("eraser") : QLatin1String("pen")),
              "the buttons show what the tab in use has");
    }

    static void fullScreen()
    {
        Stage stage;
        QWindow* const frame = stage.app.window().frame();
        // Systems say a moment later what the window is now
        const auto becomes = [&](Qt::WindowStates state) { return N::wait([&] { return frame->windowStates() == state; }, 2000); };
        const auto toggle = [&] { stage.app.run(QStringLiteral("view.fullscreen")); };
        toggle();
        check(becomes(Qt::WindowFullScreen) && stage.app.fillsScreen(), "on");
        toggle();
        check(becomes(Qt::WindowNoState) && !stage.app.fillsScreen(), "off");
        frame->showMaximized();
        Q::pump(300);
        toggle();
        check(becomes(Qt::WindowFullScreen | Qt::WindowMaximized), "from a maximized window");
        toggle();
        Q::pump(300);
        check(becomes(Qt::WindowMaximized), "which it is again");
    }

    static void asked()
    {
        System system;
        Stage stage;
        stage.app.openPdf();
        Q::pump(300);
        check(stage.app.tabs().isEmpty() && system.asked.size() == 1, "nothing chosen, nothing opened");
        system.pdf = N::makePdf(QStringLiteral("Two"), 2);
        stage.app.openPdf();
        check(N::wait([&] { return stage.view() != nullptr; }) && stage.notebook()->pageCount() == 2, "the PDF that was chosen");
        check(Settings::get(Option::lastOpenFolder) == QLatin1String("/where/it/was"), "and where it was");
        stage.app.openPdf();
        check(system.asked.last() == QDir::homePath() || system.asked.last() == QLatin1String("/where/it/was"), "to begin there");
    }

    /// What the review of beta1 found
    static void trouble()
    {
        System system;
        Stage stage;
        // A PDF nobody has written on is open already
        const QString pdf = N::makePdf(QStringLiteral("Paper"), 2);
        stage.app.openNotebook(pdf);
        Q::pump(300);
        stage.app.openNotebook(pdf);
        Q::pump(300);
        check(stage.app.tabs().size() == 1, "opened again, it is only shown");

        // Pasted with the text tool, and closed: no tool to go back to is left
        QuickTools* tools = Shell::tools(stage);
        N::open(stage, N::make(QStringLiteral("One"), 1));
        tools->pick(QStringLiteral("pen"));
        stage.write({500, 400}, {600, 430});
        stage.app.run(QStringLiteral("edit.select_all"));
        Q::pump(100);
        stage.app.run(QStringLiteral("edit.copy"));
        stage.app.clearSelection();
        tools->pick(QStringLiteral("text"));
        stage.app.run(QStringLiteral("edit.paste"));
        Q::pump(200);
        while (!stage.app.tabs().isEmpty()) {
            stage.app.closeTab(0);
            Q::pump(300);
        }
        check(!tools->tool().isEmpty(), "there is always a tool");

        // "Undo" in a message means what the message says
        N::open(stage, N::make(QStringLiteral("Two"), 1));
        LayersModel& layers = N::part<LayersModel>(stage);
        stage.app.run(QStringLiteral("view.layers"));
        Q::pump(200);
        stage.click("layerNew");
        tools->pick(QStringLiteral("pen"));
        stage.write({700, 400}, {800, 430});
        stage.app.run(QStringLiteral("edit.select_all"));
        Q::pump(100);
        layers.takeSelection(1);
        stage.app.clearSelection();
        Q::pump(100);
        check(!stage.app.talk().told().isEmpty(), "it says where it is now");
        tools->pick(QStringLiteral("pen"));
        stage.write({700, 500}, {800, 530});
        const auto had = Q::strokes(*stage.notebook());
        stage.app.talk().undo();
        Q::pump(100);
        check(Q::strokes(*stage.notebook()) == had, "and doesn't take back what was written since");

        // The list of headings may be there twice for a moment
        HeadingsModel& headings = N::part<HeadingsModel>(stage);
        headings.show(true);
        headings.show(true);
        headings.show(false);
        check(headings.isShown(), "one of two that show it went");
        headings.show(false);
        check(!headings.isShown(), "both");
        check(stage.notebook() != nullptr, "still open");
    }

    /// Android's Back, one step each
    static void goingBack()
    {
        System system;
        Stage stage({700, 800});
        Back::setHandler([&] { return stage.app.back(); });  // as main() does
        const QString path = N::make(QStringLiteral("One"), 2);
        N::open(stage, path);
        Q::pump(300);
        FindModel& find = N::part<FindModel>(stage);
        stage.app.setSidebarOpen(true);
        find.setOpen(true);
        stage.write({300, 500}, {400, 530});
        stage.app.setSidebarOpen(true);  // it goes when the page is touched
        stage.app.run(QStringLiteral("edit.select_all"));
        Q::pump(200);
        check(!stage.app.selection().isEmpty(), "something is selected");
        stage.app.setPanel(QStringLiteral("more"));
        stage.app.talk().open(QStringLiteral("handwriting"));
        Q::pump(300);
        check(Back::go() && !stage.app.talk().isOpen() && stage.app.panel() == QLatin1String("more"), "first the sheet");
        check(Back::go() && stage.app.panel().isEmpty() && !stage.app.selection().isEmpty(), "the menu");
        check(Back::go() && find.isOpen(), "the selection");
        Q::pump(200);
        check(stage.app.selection().isEmpty(), "is gone");
        check(Back::go() && !find.isOpen() && stage.app.isSidebarOpen(), "the search");
        check(Back::go() && !stage.app.isSidebarOpen() && stage.app.page() == QLatin1String("notebook"), "the sidebar");
        check(Back::go() && stage.app.page() == QLatin1String("launcher") && system.asked.isEmpty(), "the launcher is shown");
        check(N::wait([&] { return !stage.app.documents().hasUnsavedChanges(stage.app.documents().documentAt(0)); }), "and the notebook saved");
        check(Back::go() && system.asked == QStringList{QStringLiteral("background")}, "then the app goes away");
        Back::setHandler(nullptr);
    }

    /// For what must not take as long as in the app
    struct Quick {
        AutoSave::Times before = AutoSave::times;
        Quick() { AutoSave::times = {200, 1000, 50, 300, 600}; }
        ~Quick() { AutoSave::times = before; }
    };

    static void unsaved()
    {
        const Quick quick;
        const QTemporaryDir away;  // where nobody looks for it
        QDir(N::s_folder).mkdir(QStringLiteral("stick"));
        const QString stick = N::s_folder + QStringLiteral("/stick"), gone = away.filePath(QStringLiteral("stick"));
        const QString path = N::make(QStringLiteral("stick/One"), 1);
        Stage stage;
        N::open(stage, path);
        check(stage.app.notice().isEmpty(), "nothing to say");
        if (!QDir().rename(stick, gone)) {
            printf("       (not tested: this system keeps the folder)\n");
            return;
        }
        Shell::tools(stage)->pick(QStringLiteral("pen"));
        stage.write({500, 400}, {600, 430});
        check(N::wait([&] { return !stage.app.notice().isEmpty(); }), "it can't be saved, and says so");
        check(!stage.app.noticeAction().isEmpty(), "and what can be done");
        check(!QFileInfo::exists(path), "nothing is made where it was");
        QDir().rename(gone, stick);
        check(N::wait([&] { return stage.app.notice().isEmpty(); }), "the folder is back: the notice goes by itself");
        check(N::wait([&] { return !stage.app.documents().hasUnsavedChanges(stage.notebook()); }), "all is saved");
    }

    static void elsewhere()
    {
        const Quick quick;
        const QString path = N::make(QStringLiteral("One"), 2);
        Stage stage;
        N::open(stage, path);
        const auto theirs = [&] {
            QFile file(path + QStringLiteral("/pages/%1.json").arg(stage.notebook()->pageUuidAt(0)));
            QJsonObject page = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
            file.close();
            Revision revision = Revision::read(page);
            revision.next();
            revision.by = QStringLiteral("another device");
            revision.write(page);
            check(file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(page).toJson()) > 0, "changed on another device");
        };
        Shell::tools(stage)->pick(QStringLiteral("pen"));
        theirs();
        stage.write({500, 400}, {600, 430});
        check(N::wait([&] { return !stage.app.notice().isEmpty(); }) && stage.app.noticeAction() == QLatin1String("History"), "both changes are there: it says so");
        stage.write({500, 500}, {600, 530});
        Q::pump(600);
        check(!stage.app.notice().isEmpty(), "until it is closed");
        stage.click("closeNotice");
        check(stage.app.notice().isEmpty(), "closed");
        theirs();
        stage.write({500, 600}, {600, 630});
        check(N::wait([&] { return !stage.app.notice().isEmpty(); }), "the next time is news again");
    }

    /// Looking at the settings changes nothing.
    static void untouched()
    {
        Stage stage;
        N::open(stage, N::make(QStringLiteral("One"), 1));
        QStringList changed;
        QObject::connect(&Settings::instance(), &Settings::changed, stage.content(), [&](const QString& key) { changed += key; });
        stage.app.run(QStringLiteral("app.settings"));
        Q::pump(400);
        for (const char* page :
             {"about", "books", "keys", "language", "look", "paper", "pen"}) {
            stage.app.setPart(QLatin1String(page));
            Q::pump(200);
        }
        stage.app.back();
        stage.app.run(QStringLiteral("document.settings"));
        Q::pump(400);
        stage.app.back();
        Q::pump(300);
        check(changed.isEmpty(), qPrintable(QStringLiteral("no setting has changed ") + changed.join(QLatin1Char(' '))));
        check(!stage.notebook()->modified, "nor has the notebook");
        check(!Settings::has(Option::paperColor), "and new paper goes on following dark mode");
    }

    static void applied()
    {
        Stage stage;
        N::open(stage, N::make(QStringLiteral("One"), 1));
        DocumentViewport::followSettings();
        const QColor accent = N::part<QuickTheme>(stage).accent();
        Settings::set(Option::pdfDarkMode, false);
        Settings::set(Option::wheelScrollSpeed, 90);
        Settings::set(Option::panOutsidePages, false);
        Settings::set(Option::eraserUndoGrouping, 1);
        Settings::set(Option::autoSave, false);
        Settings::set(Option::useCustomAccentColor, true);
        Settings::set(Option::customAccentColor, QStringLiteral("#c02040"));
        Q::pump(200);
        check(!stage.view()->isPdfDarkModeEnabled(), "PDFs keep their colours");
        check(DocumentViewport::wheelScrollSpeed() == 90 && !DocumentViewport::panOutsidePagesEnabled(), "scrolling");
        check(DocumentViewport::eraserUndoGrouping() == DocumentViewport::EraserUndoGrouping::PerStroke, "eraser");
        check(!AutoSave::isOn(), "autosave");
        const QColor now = N::part<QuickTheme>(stage).accent();
        check(now != accent && now.red() > now.blue() && now.blue() > now.green(), "accent colour");
        Settings::set(Option::pdfDarkMode, true);
        Settings::set(Option::wheelScrollSpeed, 40);
        Settings::set(Option::panOutsidePages, true);
        Settings::set(Option::eraserUndoGrouping, 0);
        Settings::set(Option::autoSave, true);
    }

    static void deletedPage()
    {
        Stage stage;
        N::open(stage, N::make(QStringLiteral("One"), 4));
        Document* const one = stage.notebook();
        N::open(stage, N::make(QStringLiteral("Two"), 5));
        Document* const two = stage.notebook();
        PagesModel& pages = N::pagesOf(stage);
        const QString uuid = two->pageUuidAt(2);
        pages.pick(3);
        pages.remove();
        Q::pump(200);
        check(two->pageCount() == 4 && two->pageIndexByUuid(uuid) < 0, "the page that was meant");
        stage.app.run(QStringLiteral("navigation.next_tab"));
        Q::pump(200);
        check(stage.notebook() == one, "the other notebook");
        stage.app.talk().undo();
        Q::pump(200);
        check(two->pageCount() == 5 && two->pageIndexByUuid(uuid) == 2 && one->pageCount() == 4, "taken back where it was");
    }

    /// A double click on text that was read: to change it
    static void readText()
    {
        Stage stage;
        N::open(stage, N::make(QStringLiteral("One"), 1));
        stage.notebook()->setOcrTextVisible(true);
        OcrTextBlock block;
        block.id = QStringLiteral("b");
        block.text = QStringLiteral("read");
        block.boundingRect = QRectF(150, 300, 200, 40);
        auto text = OcrTextObject::createFromBlock(block, Qt::black, false);
        text->visible = true;
        stage.notebook()->page(0)->addObject(std::move(text));
        stage.view()->update();
        stage.view()->setCurrentTool(ToolType::ObjectSelect);
        Q::pump(300);
        const QPointF at = stage.view()->documentToViewport(stage.view()->pagePosition(0) + QPointF(250, 320))
            + Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
        Q::click(stage, at);
        Q::click(stage, at);
        Q::pump(400);
        check(N::boxes(stage).size() == 1 && N::words(stage) == QLatin1String("read"), "it is a text box");
        check(N::wordsOf(stage).isOn(), "and is written in");
        N::type(stage, QStringLiteral("y"));
        stage.app.back();
        check(N::words(stage).contains(QLatin1Char('y')), "it gets what is typed");
        stage.notebook()->clearModified();
    }

    /// In every direction pages can follow each other, a mark is where its page is.
    static void marks()
    {
        Settings::set(Option::scrollBarPinned, true);
        Stage stage;
        N::open(stage, N::make(QStringLiteral("One"), 20));
        PagesModel& pages = N::pagesOf(stage);
        for (const int page : {3, 15}) {
            stage.app.goToPage(page);
            Q::pump(100);
            pages.toggleBookmark();
        }
        ScrollModel& scroll = N::part<ScrollModel>(stage);
        for (const char* layout : {"", "view.layout_sideways", "view.right_to_left"}) {
            if (*layout) {
                stage.app.run(QLatin1String(layout));
                Q::pump(300);
            }
            const bool there = N::wait([&] { return scroll.marks().size() == 2; });
            bool right = there;
            for (int i = 0; there && i < 2; ++i) {
                scroll.goAlong(scroll.marks()[i].toMap().value(QStringLiteral("at")).toReal());
                Q::pump(100);
                const QVector<int> seen = stage.view()->visiblePages();
                right = right && (seen.contains(2) || seen.contains(14));
            }
            check(right, *layout ? layout : "downwards");
        }
    }

    static void keptLayers()
    {
        const QString path = N::make(QStringLiteral("One"), 1);
        {
            Stage stage;
            N::open(stage, path);
            stage.app.run(QStringLiteral("view.layers"));
            Q::pump(300);
            LayersModel& layers = N::part<LayersModel>(stage);
            layers.add();
            stage.write({700, 500}, {800, 520});
            layers.toggleShown(1);
            check(layers.count() == 2, "a second layer, the first one hidden");
            stage.app.run(QStringLiteral("file.save"));
            check(N::wait([&] { return !stage.app.documents().hasUnsavedChanges(stage.notebook()); }), "saved");
        }
        const std::unique_ptr<Document> doc = Document::loadBundle(path);
        const Page* page = doc ? doc->page(0) : nullptr;
        check(page && page->layerCount() == 2 && !page->layer(0)->visible && page->layer(1)->visible
                  && page->layer(1)->strokes().size() == 1, "and there again");
    }
};
