#pragma once

// ============================================================================
// ActionsTests - what is in use, and what keys and buttons do (alpha3, Phase 2)
// ============================================================================
// Run with: speedynote --test-actions (debug-output builds)
//
// Keys go to the window as from a keyboard, so Qt finds the shortcuts itself.
// ============================================================================

#include "Actions.h"
#include "AppState.h"
#include "SettingsTests.h"
#include "../MainWindow.h"
#include "../ui/SplitViewManager.h"
#include "../ui/TabManager.h"
#include "../ui/Toolbar.h"
#include "../ui/actionbars/LassoActionBar.h"
#include "../ui/actionbars/PagePanelActionBar.h"
#include "../ui/widgets/ColorPresetButton.h"

#include <QAction>
#include <QLineEdit>
#include <QTest>
#include <QWindow>

class ActionsTests : private AppTests
{
public:
    static bool runAllTests()
    {
        QTemporaryDir folder;
        shortcuts().setConfigFilePath(folder.filePath(QStringLiteral("shortcuts.json")));
        const bool ok = run({
            {"signals come from the view in use", following},
            {"what can be done", possible},
            {"the tool before", previousTool},
            {"a tool lent to the view beside", lending},
            {"every shortcut does something", everyAction},
            {"press", press},
            {"hold", hold},
            {"the end of holding", holdEnds},
            {"switch", takeTurns},
            {"holding what is on or off", holdSwitch},
            {"a highlighter style, and back", highlighterStyle},
            {"how the pages are arranged", arranging},
            {"while typing", typing},
            {"mouse buttons", mouseButtons},
            {"kept in shortcuts.json", stored},
            {"two windows", twoWindows},
            {"the app: two tabs with different pens", app},
        });
        shortcuts().resetAllToDefaults();
        return ok;
    }

private:
    using View = DocumentViewport;
    using How = ShortcutManager::How;

    static ShortcutManager& shortcuts() { return *ShortcutManager::instance(); }

    /// A window with one view and nothing else. The keys of all actions work in it.
    struct Window : QWidget
    {
        explicit Window(bool edgeless = false, int pages = 5)
            : doc(edgeless ? Document::createNew(QStringLiteral("Actions"), Document::Mode::Edgeless)
                           : Document::createNew(QStringLiteral("Actions")))
            , view(CanvasWidget::create(this))
        {
            resize(800, 600);
            CanvasWidget::of(view)->resize(800, 600);
            for (int i = 1; i < pages && !edgeless; ++i) {
                doc->addPage();
            }
            view->followTools();
            view->setDocument(doc.get());
            app.setView(view);
            for (const QString& id : shortcuts().allActionIds()) {
                if (Actions::instance().exists(id)) {
                    addAction(shortcuts().action(id));
                }
            }
            show();
            use();
            view->setFocus();
        }
        ~Window() override
        {
            Actions::instance().setApp(nullptr);
            app.setView(nullptr);
            delete CanvasWidget::of(view);  // before its notebook
        }
        void use()
        {
            activateWindow();
            check(QTest::qWaitForWindowActive(this), "the window is in use");
            Actions::instance().setApp(&app);
        }
        void down(Qt::Key key, Qt::KeyboardModifiers keys = {}) { QTest::keyPress(windowHandle(), key, keys); }
        void up(Qt::Key key, Qt::KeyboardModifiers keys = {}) { QTest::keyRelease(windowHandle(), key, keys); }
        void type(Qt::Key key, Qt::KeyboardModifiers keys = {})
        {
            down(key, keys);
            up(key, keys);
        }
        ToolType tool() const { return view->currentTool(); }

        std::unique_ptr<Document> doc;
        View* view;
        AppState app;
    };

    /// The defaults again, whatever a test has changed
    struct Defaults
    {
        ~Defaults() { shortcuts().resetAllToDefaults(); }
    };

    static void arranging()
    {
        const SettingsFile file;
        const Defaults defaults;
        Window window;
        Actions& actions = Actions::instance();
        const auto layout = [&] { return window.view->pageLayout().toString(); };
        const auto run = [&](const char* id) { actions.run(QLatin1String(id)); };
        run("view.layout_sideways");
        check(layout() == QLatin1String("sideways"), "sideways");
        run("view.layout_single");
        check(layout() == QLatin1String("single"), "one at a time instead");
        run("view.two_pages");
        run("view.cover_alone");
        check(layout() == QLatin1String("single two cover"), "two, and the cover alone");
        check(Settings::get(Option::pageLayout) == layout(), "the next notebook begins like that");
        run("view.auto_layout");
        check(layout() == QLatin1String("single auto cover"), "two if they fit");
        run("view.auto_layout");
        run("view.cover_alone");
        run("view.layout_single");
        check(layout() == QLatin1String("down"), "all again: as before");
        run("view.right_to_left");
        check(window.doc->rightToLeft, "from right to left");
        run("view.right_to_left");
        check(!window.doc->rightToLeft, "and back");

        // Any key or mouse button can turn pages, or hold a layout
        run("view.layout_single");
        shortcuts().setUserShortcut(QStringLiteral("navigation.next_page"), QStringLiteral("F9"));
        window.type(Qt::Key_F9);
        check(QTest::qWaitFor([&] { return !window.view->isGestureActive(); }, 3000)
                  && window.view->currentPageIndex() == 1, "a key turns the page");

        Window edgeless(true);
        const QString before = Settings::get(Option::pageLayout);
        for (const char* id : {"view.layout_sideways", "view.two_pages", "view.right_to_left", "navigation.next_page"}) {
            run(id);
        }
        check(!edgeless.doc->rightToLeft && Settings::get(Option::pageLayout) == before, "nothing without pages");
    }

    static void following()
    {
        const SettingsFile file;
        const auto doc = Document::createNew(QStringLiteral("a"));
        CanvasWidget widgets[2];
        View& first = widgets[0].viewport();
        View& second = widgets[1].viewport();
        first.setDocument(doc.get());
        second.setDocument(doc.get());
        AppState app;
        QList<ToolType> tools;
        app.follow(&View::toolChanged, &app, [&](ToolType tool) { tools.append(tool); });
        first.setCurrentTool(ToolType::Eraser);
        check(tools.isEmpty(), "nothing in use yet");
        app.setView(&first);
        first.setCurrentTool(ToolType::Marker);
        second.setCurrentTool(ToolType::Lasso);
        check(tools == QList<ToolType>{ToolType::Marker}, "only the view in use");
        auto* listener = new QObject;
        int heard = 0;
        app.follow(&View::straightLineModeChanged, listener, [&heard](bool) { ++heard; });
        first.setStraightLineMode(true);
        app.setView(&second);
        app.setView(&second);
        first.setCurrentTool(ToolType::Pen);
        second.setCurrentTool(ToolType::Pen);
        second.setStraightLineMode(true);
        check(tools.size() == 2 && heard == 2, "the other one after a change, and once");
        delete listener;
        app.setView(&first);
        first.setStraightLineMode(false);
        check(heard == 2, "a listener that is gone");
        app.setView(nullptr);
        first.setCurrentTool(ToolType::Lasso);
        check(tools.size() == 2 && !app.view() && !app.hasNotebook() && app.pageCount() == 0, "nothing in use again");
    }

    static void possible()
    {
        const SettingsFile file;
        Window window;
        QSignalSpy changed(&window.app, &AppState::changed);
        check(window.app.isPaged() && window.app.pageCount() == 5 && window.app.page() == 0, "pages");
        check(!window.app.canUndo() && !window.app.hasStrokesSelected(), "nothing to undo or selected");
        window.view->deletePagesWithUndo({4});
        check(window.app.canUndo() && !window.app.canRedo() && !changed.isEmpty(), "something to undo");
        Actions::instance().run(QStringLiteral("edit.undo"));
        check(!window.app.canUndo() && window.app.canRedo() && window.app.pageCount() == 5, "undone");
        check(!shortcuts().action(QStringLiteral("object.bring_front"))->isEnabled(), "no object to bring to the front");
        check(shortcuts().action(QStringLiteral("navigation.next_page"))->isEnabled()
                  && !shortcuts().action(QStringLiteral("edgeless.home"))->isEnabled(), "keys for pages");
        window.doc->ocrAutoRecognize = true;
        emit window.app.changed();
        check(shortcuts().action(QStringLiteral("ocr.auto_ocr"))->isChecked(), "check marks in menus");
        const Window canvas(true);
        check(!shortcuts().action(QStringLiteral("navigation.next_page"))->isEnabled()
                  && shortcuts().action(QStringLiteral("edgeless.home"))->isEnabled()
                  && !shortcuts().action(QStringLiteral("ocr.auto_ocr"))->isChecked(), "keys for a canvas without pages");
    }

    static void previousTool()
    {
        const SettingsFile file;
        Window window;
        window.app.pickTool(ToolType::Marker);
        window.app.pickTool(ToolType::Eraser);
        window.app.pickTool(ToolType::Eraser);
        check(window.app.previousTool() == ToolType::Marker, "remembered");
        window.down(Qt::Key_H);
        window.up(Qt::Key_H);
        check(window.tool() == ToolType::Eraser && window.app.previousTool() == ToolType::Marker,
              "a tool that is only held doesn't count");
    }

    static void lending()
    {
        const SettingsFile file;
        const auto doc = Document::createNew(QStringLiteral("a"));
        CanvasWidget widgets[2];
        View& left = widgets[0].viewport();
        View& right = widgets[1].viewport();
        left.setDocument(doc.get());
        right.setDocument(doc.get());
        right.setCurrentTool(ToolType::Marker);
        AppState app;
        app.setOtherView([&] { return app.view() == &left ? &right : &left; });
        app.setView(&left);
        app.lendTool(ToolType::Lasso);
        check(right.currentTool() == ToolType::Lasso && left.currentTool() == ToolType::Pen, "ready to paste there");
        app.lendTool(ToolType::ObjectSelect);
        app.pasted();
        check(right.currentTool() == ToolType::Marker, "pasted here, so it gets its own back");
        app.lendTool(ToolType::Lasso);
        app.setView(&right);
        app.pasted();
        check(right.currentTool() == ToolType::Lasso, "pasted there, it stays");
        app.setView(&left);
        app.lendTool(ToolType::ObjectSelect);
        app.endLending(false);
        app.endLending(true);
        check(right.currentTool() == ToolType::ObjectSelect, "the window isn't split any more");
    }

    static void everyAction()
    {
        const SettingsFile file;
        MainWindow window;
        const Actions& actions = Actions::instance();
        QStringList idle;
        for (const QString& id : shortcuts().allActionIds()) {
            if (!actions.exists(id)) {
                idle.append(id);
            } else if (!window.actions().contains(shortcuts().action(id))) {
                check(false, qPrintable(id + QStringLiteral(" has no key in the window")));
            }
        }
        idle.sort();
        // Never did anything, but the user may have given them keys
        check(idle == QStringList({QStringLiteral("edit.deselect"), QStringLiteral("edit.select_all"),
                                   QStringLiteral("navigation.escape")}), qPrintable(idle.join(QLatin1Char(' '))));
        check(!Actions::instance().run(QStringLiteral("no.such")), "an unknown one");
    }

    static void press()
    {
        const SettingsFile file;
        Window window;
        window.type(Qt::Key_E);
        check(window.tool() == ToolType::Eraser, "a tool");
        window.type(Qt::Key_E);
        check(window.tool() == ToolType::Eraser, "again");
        window.type(Qt::Key_B);
        const int color = window.view->toolChoice()->colorIndex(Kit::Pen);
        window.type(Qt::Key_C);
        check(window.view->toolChoice()->colorIndex(Kit::Pen) == (color + 1) % 3
                  && window.view->penColor() == window.view->toolChoice()->color(Kit::Pen), "the next color");
        window.type(Qt::Key_PageDown);
        window.type(Qt::Key_PageDown);
        window.type(Qt::Key_PageUp);
        check(window.app.page() == 1, "pages");
        window.type(Qt::Key_End);
        window.type(Qt::Key_PageDown);
        check(window.app.page() == 4, "no page after the last");
        const qreal zoom = window.view->zoomLevel();
        window.type(Qt::Key_1, Qt::ControlModifier);
        window.type(Qt::Key_Minus, Qt::ControlModifier);
        check(window.view->zoomLevel() != zoom, "zoom");
        window.type(Qt::Key_T, Qt::ControlModifier);
        check(window.tool() == ToolType::ObjectSelect
                  && window.view->objectInsertMode() == View::ObjectInsertMode::Text, "a tool with a mode");
    }

    static void hold()
    {
        const SettingsFile file;
        const Defaults defaults;
        Window window;
        window.app.pickTool(ToolType::Marker);
        window.down(Qt::Key_H);
        check(window.tool() == ToolType::Pan && Actions::instance().isHolding(), "while it is down");
        QKeyEvent repeat(QEvent::KeyPress, Qt::Key_H, {}, QStringLiteral("h"), true);
        QCoreApplication::sendEvent(CanvasWidget::of(window.view), &repeat);
        QKeyEvent repeatUp(QEvent::KeyRelease, Qt::Key_H, {}, QStringLiteral("h"), true);
        QCoreApplication::sendEvent(CanvasWidget::of(window.view), &repeatUp);
        check(window.tool() == ToolType::Pan, "however long");
        window.up(Qt::Key_H);
        check(window.tool() == ToolType::Marker && !Actions::instance().isHolding(), "and back");

        window.type(Qt::Key_H, Qt::ControlModifier);
        check(window.tool() == ToolType::Highlighter, "Ctrl+H is another shortcut, not a held H");
        window.app.pickTool(ToolType::Pen);

        shortcuts().setHow(QStringLiteral("tool.eraser"), How::Hold);
        window.down(Qt::Key_E);
        check(window.tool() == ToolType::Eraser, "any tool can be held");
        window.down(Qt::Key_H);
        window.up(Qt::Key_H);
        check(window.tool() == ToolType::Eraser, "one at a time");
        window.up(Qt::Key_E);
        check(window.tool() == ToolType::Pen, "back to the pen");

        shortcuts().setUserShortcut(QStringLiteral("tool.lasso"), QStringLiteral("Ctrl+Shift+3"));
        shortcuts().setHow(QStringLiteral("tool.lasso"), How::Hold);
        window.down(Qt::Key_NumberSign, Qt::ControlModifier | Qt::ShiftModifier);
        check(window.tool() == ToolType::Lasso, "with other keys");
        window.up(Qt::Key_NumberSign);
        check(window.tool() == ToolType::Pen, "which may be released first");

        shortcuts().setHow(QStringLiteral("tool.pan"), How::Press);
        window.type(Qt::Key_H);
        check(window.tool() == ToolType::Pan, "H can be pressed, too");
        check(!Actions::instance().allows(QStringLiteral("edit.undo"), How::Hold)
                  && !Actions::instance().allows(QStringLiteral("edit.undo"), How::Switch), "undo can't be held");
        shortcuts().setHow(QStringLiteral("zoom.in"), How::Hold);
        const qreal zoom = window.view->zoomLevel();
        window.type(Qt::Key_Plus, Qt::ControlModifier);
        check(window.view->zoomLevel() == zoom && !Actions::instance().isHolding(), "a file that says so is wrong");
    }

    static void holdEnds()
    {
        const SettingsFile file;
        Window window;
        const auto start = [&] {
            window.app.pickTool(ToolType::Marker);
            window.down(Qt::Key_H);
            check(window.tool() == ToolType::Pan, "held");
        };
        start();
        QEvent away(QEvent::ApplicationDeactivate);
        QCoreApplication::sendEvent(qApp, &away);
        check(window.tool() == ToolType::Marker, "another app is in front");
        window.up(Qt::Key_H);
        check(window.tool() == ToolType::Marker, "the key comes up later");

        start();
        QEvent left(QEvent::WindowDeactivate);
        QCoreApplication::sendEvent(&window, &left);
        check(window.tool() == ToolType::Marker, "another window is in front");
        window.up(Qt::Key_H);

        start();
        window.app.pickTool(ToolType::Eraser);
        window.up(Qt::Key_H);
        check(window.tool() == ToolType::Eraser, "a tool picked meanwhile stays");

        start();
        CanvasWidget otherWidget(&window);
        View& other = otherWidget.viewport();
        other.setDocument(window.doc.get());
        window.app.setView(&other);
        check(window.tool() == ToolType::Marker && other.currentTool() == ToolType::Pen, "another tab");
        window.up(Qt::Key_H);
        window.app.setView(window.view);

        start();
        Actions::instance().setApp(nullptr);
        check(window.tool() == ToolType::Marker, "the window is closed");
        window.up(Qt::Key_H);
        window.type(Qt::Key_E);
        check(window.tool() == ToolType::Marker, "and no key does anything");
    }

    static void takeTurns()
    {
        const SettingsFile file;
        const Defaults defaults;
        Window window;
        shortcuts().setHow(QStringLiteral("tool.eraser"), How::Switch);
        window.app.pickTool(ToolType::Marker);
        window.type(Qt::Key_E);
        check(window.tool() == ToolType::Eraser, "there");
        window.type(Qt::Key_E);
        check(window.tool() == ToolType::Marker, "and back");
        window.type(Qt::Key_E);
        window.app.pickTool(ToolType::Pen);
        window.type(Qt::Key_E);
        check(window.tool() == ToolType::Eraser, "not back to where the user has left since");
        window.type(Qt::Key_E);
        check(window.tool() == ToolType::Pen, "but to the last tool");
        window.app.pickTool(ToolType::Lasso);
        window.app.pickTool(ToolType::Eraser);
        window.type(Qt::Key_E);
        check(window.tool() == ToolType::Lasso, "also if the eraser was picked by hand");
        window.type(Qt::Key_E);
        window.type(Qt::Key_H);
        window.type(Qt::Key_E);
        check(window.tool() == ToolType::Lasso, "a held tool in between doesn't matter");
    }

    static void holdSwitch()
    {
        const SettingsFile file;
        const Defaults defaults;
        Window window;
        bool shown = false;
        window.app.provide(QStringLiteral("ocr.show_text"), [&] { shown = !shown; }, [&] { return shown; });
        window.addAction(shortcuts().action(QStringLiteral("ocr.show_text")));
        window.type(Qt::Key_F6);
        check(shown, "pressed: on");
        window.type(Qt::Key_F6);
        check(!shown, "pressed: off");
        shortcuts().setHow(QStringLiteral("ocr.show_text"), How::Hold);
        window.down(Qt::Key_F6);
        check(shown, "held: on");
        window.up(Qt::Key_F6);
        check(!shown, "released: off");
        shown = true;
        window.down(Qt::Key_F6);
        const bool during = shown;
        window.up(Qt::Key_F6);
        check(during && shown, "on before, on after");
        check(!Actions::instance().allows(QStringLiteral("ocr.show_text"), How::Switch), "it is a switch already");
    }

    static void highlighterStyle()
    {
        const SettingsFile file;
        const Defaults defaults;
        Window window;
        ToolState& tools = ToolState::instance();
        shortcuts().setHow(QStringLiteral("highlighter.style_underline"), How::Hold);
        tools.setHighlightOnRelease(false);
        window.down(Qt::Key_U, Qt::ControlModifier);
        check(window.tool() == ToolType::Highlighter && tools.highlightStyle() == HighlightStyle::Underline
                  && tools.highlightOnRelease(), "underlining");
        window.up(Qt::Key_U, Qt::ControlModifier);
        check(window.tool() == ToolType::Pen && tools.highlightStyle() == HighlightStyle::Cover
                  && !tools.highlightOnRelease(), "all as before");
        window.type(Qt::Key_H, Qt::ControlModifier | Qt::ShiftModifier);
        check(window.tool() == ToolType::Highlighter && !tools.highlightOnRelease(), "only selecting");
        window.type(Qt::Key_T, Qt::ControlModifier | Qt::AltModifier);
        check(tools.highlighterMode() == HighlighterMode::Ocr, "text from OCR");
    }

    static void typing()
    {
        const SettingsFile file;
        const Defaults defaults;
        Window window;
        QLineEdit field(&window);
        field.show();
        field.setFocus();
        window.type(Qt::Key_E);
        window.type(Qt::Key_H);
        window.type(Qt::Key_C);
        check(window.tool() == ToolType::Pen && field.text() == QLatin1String("ehc"), "letters are for the text");
        shortcuts().setHow(QStringLiteral("highlighter.style_cover"), How::Hold);
        window.down(Qt::Key_H, Qt::ControlModifier);
        check(window.tool() == ToolType::Highlighter, "but not with Ctrl");
        window.up(Qt::Key_H, Qt::ControlModifier);
        check(Actions::instance().run(QStringLiteral("tool.eraser")) && window.tool() == ToolType::Eraser,
              "a button works all the same");
    }

    static void mouseButtons()
    {
        const SettingsFile file;
        const Defaults defaults;
        Window window;
        const auto click = [&](Qt::MouseButton button, Qt::KeyboardModifiers keys = {}) {
            QTest::mouseClick(CanvasWidget::of(window.view), button, keys, QPoint(300, 300));
        };
        click(Qt::ForwardButton);
        click(Qt::ForwardButton);
        click(Qt::BackButton);
        check(window.app.page() == 1, "the side buttons turn pages, one each");
        QTest::mouseDClick(window.windowHandle(), Qt::ForwardButton, {}, QPoint(300, 300));
        check(window.app.page() == 3, "also if they are as fast as a double click");
        QTest::mouseDClick(window.windowHandle(), Qt::BackButton, {}, QPoint(300, 300));
        check(window.app.page() == 1, "and back");
        shortcuts().setMouse(QStringLiteral("navigation.next_page"), QString());
        click(Qt::ForwardButton);
        check(window.app.page() == 1, "unless nobody wants that");

        shortcuts().setMouse(QStringLiteral("tool.eraser"), QStringLiteral("Forward"));
        shortcuts().setHow(QStringLiteral("tool.eraser"), How::Hold);
        QTest::mousePress(CanvasWidget::of(window.view), Qt::ForwardButton, {}, QPoint(300, 300));
        check(window.tool() == ToolType::Eraser, "held");
        QTest::mouseRelease(CanvasWidget::of(window.view), Qt::ForwardButton, {}, QPoint(300, 300));
        check(window.tool() == ToolType::Pen, "and back");
        window.down(Qt::Key_E);
        check(window.tool() == ToolType::Eraser, "the key does the same");
        window.up(Qt::Key_E);

        shortcuts().setMouse(QStringLiteral("tool.lasso"), QStringLiteral("Ctrl+Middle"));
        click(Qt::MiddleButton);
        check(window.tool() == ToolType::Pen, "the middle button alone is the canvas's");
        click(Qt::MiddleButton, Qt::ControlModifier);
        check(window.tool() == ToolType::Lasso, "with Ctrl it isn't");
        check(ShortcutManager::mouseName({}, Qt::LeftButton).isEmpty()
                  && ShortcutManager::mouseName(Qt::ShiftModifier, Qt::ExtraButton3) == QLatin1String("Shift+Button6"),
              "names");
        QWidget elsewhere;
        elsewhere.show();
        elsewhere.activateWindow();
        check(QTest::qWaitForWindowActive(&elsewhere), "another window");
        const int page = window.app.page();
        QTest::mouseClick(&elsewhere, Qt::BackButton);
        check(window.app.page() == page, "has its own buttons");
    }

    static void stored()
    {
        const Defaults defaults;
        ShortcutManager& keys = shortcuts();
        QFile file(keys.configFilePath());
        const auto write = [&](const QByteArray& content) {
            check(file.open(QIODevice::WriteOnly), "written");
            file.write(content);
            file.close();
            keys.resetAllToDefaults();
            keys.loadUserShortcuts();
        };
        write(R"({"version": 1, "overrides": {"tool.pen": "P", "tool.pan": "Space"}})");
        check(keys.shortcutForAction(QStringLiteral("tool.pen")) == QLatin1String("P"), "a file of 1.x");
        check(keys.shortcutForAction(QStringLiteral("tool.laser")).isEmpty(), "the new default gives way to it");
        keys.clearUserShortcut(QStringLiteral("tool.pen"));
        check(keys.shortcutForAction(QStringLiteral("tool.laser")) == QLatin1String("P")
                  && keys.action(QStringLiteral("tool.laser"))->shortcut() == QKeySequence(Qt::Key_P), "until it is free");
        keys.setUserShortcut(QStringLiteral("tool.pen"), QStringLiteral("P"));
        check(keys.how(QStringLiteral("tool.pan")) == How::Hold
                  && keys.shortcutForAction(QStringLiteral("tool.pan")) == QLatin1String("Space"), "its held key");

        keys.setHow(QStringLiteral("tool.pen"), How::Switch);
        keys.setMouse(QStringLiteral("navigation.prev_page"), QString());
        keys.setMouse(QStringLiteral("tool.lasso"), QStringLiteral("Middle"));
        keys.saveUserShortcuts();
        keys.resetAllToDefaults();
        check(keys.how(QStringLiteral("tool.pen")) == How::Press
                  && keys.mouseForAction(QStringLiteral("navigation.prev_page")) == QLatin1String("Back")
                  && !keys.isUserOverridden(QStringLiteral("tool.lasso")), "all reset");
        keys.loadUserShortcuts();
        check(keys.how(QStringLiteral("tool.pen")) == How::Switch
                  && keys.mouseForAction(QStringLiteral("navigation.prev_page")).isEmpty()
                  && keys.mouseForAction(QStringLiteral("tool.lasso")) == QLatin1String("Middle"), "all back");
        check(keys.shortcutForAction(QStringLiteral("tool.pen")) == QLatin1String("P"), "the key, too");

        check(file.open(QIODevice::ReadOnly), "read");
        const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        check(root.value(QLatin1String("version")).toInt() == 1
                  && root.value(QLatin1String("overrides")).toObject().size() == 2, "1.x finds its keys, and no others");

        write(R"({"version": 1, "how": {"tool.pen": "dance", "no.such": "hold"}, "mouse": {"no.such": "Back"}})");
        check(keys.how(QStringLiteral("tool.pen")) == How::Press && !keys.hasAction(QStringLiteral("no.such")), "nonsense");
    }

    static void twoWindows()
    {
        const SettingsFile file;
        Window first;
        Window second;
        second.type(Qt::Key_E);
        check(second.tool() == ToolType::Eraser && first.tool() == ToolType::Pen, "the one in front");
        first.use();
        first.down(Qt::Key_H);
        check(first.tool() == ToolType::Pan && second.tool() == ToolType::Eraser, "holding, too");
        first.up(Qt::Key_H);
        check(first.tool() == ToolType::Pen, "back");
    }

    static void app()
    {
        const SettingsFile file;
        const Defaults defaults;
        MainWindow window;
        window.resize(1200, 800);
        window.addNewTab();
        window.addNewTab();
        window.show();
        window.activateWindow();
        check(QTest::qWaitForWindowActive(&window), "in use");
        QTest::qWait(150);  // the constructor's timers
        TabManager* tabs = window.m_splitViewManager->activeTabManager();
        View* first = tabs->viewportAt(0);
        View* second = tabs->viewportAt(1);
        const auto type = [&](Qt::Key key, Qt::KeyboardModifiers keys = {}) {
            QTest::keyClick(window.windowHandle(), key, keys);
        };
        window.currentViewport()->setFocus();
        check(window.currentViewport() == second && window.m_app->view() == second, "the second tab");
        type(Qt::Key_M);
        type(Qt::Key_C);
        check(second->currentTool() == ToolType::Marker && second->toolChoice()->colorIndex(Kit::Marker) == 1, "its marker");

        tabs->switchToNextTab();
        check(window.m_app->view() == first && first->currentTool() == ToolType::Pen, "the first tab");
        first->setFocus();
        const auto pens = window.m_toolbar->findChildren<ColorPresetButton*>().mid(0, 3);
        QTest::mouseClick(pens.at(0), Qt::LeftButton);
        ToolState& tools = ToolState::instance();
        check(first->penColor() == tools.colors(Kit::Pen)[0] && second->penColor() == tools.colors(Kit::Pen)[2],
              "a button picks for this tab only");
        tools.setColor(Kit::Pen, 2, QColor(1, 2, 3));
        tools.setColor(Kit::Marker, 1, QColor(4, 5, 6));
        check(second->penColor() == QColor(1, 2, 3) && first->penColor() == tools.colors(Kit::Pen)[0]
                  && second->markerColor().rgb() == QColor(4, 5, 6).rgb() && pens.at(2)->color() == QColor(1, 2, 3),
              "a changed color is right in both, and on the button");
        check(window.m_lassoActionBar->overrideColor() == first->penColor(), "the lasso's color follows the pen");
        tabs->switchToNextTab();
        check(pens.at(2)->isSelected() && !pens.at(0)->isSelected(), "the buttons show the other tab's again");

        window.addPageToDocument();
        window.addPageToDocument();
        second->setFocus();
        type(Qt::Key_PageDown);
        check(second->currentPageIndex() == 1 && first->currentPageIndex() == 0, "pages turn in this tab");
        emit window.m_pagePanelActionBar->pageDownClicked();
        check(second->currentPageIndex() == 2, "with its button, too");
        type(Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier);
        const bool left = window.m_leftSidebar->isVisible();
        type(Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier);
        check(left != window.m_leftSidebar->isVisible(), "the sidebar");

        window.m_splitViewManager->splitTab(1, SplitViewManager::Left);
        View* other = window.m_splitViewManager->inactiveViewport();
        check(window.m_splitViewManager->isSplit() && other && other != window.m_app->view(), "side by side");
        type(Qt::Key_3, Qt::ControlModifier);
        View* before = window.m_app->view();
        type(Qt::Key_4, Qt::ControlModifier);
        check(before != window.m_app->view(), "from one pane to the other");
        window.m_app->view()->setFocus();
        type(Qt::Key_E);
        check(window.m_app->view()->currentTool() == ToolType::Eraser && before->currentTool() != ToolType::Eraser,
              "a tool for this pane");
        for (int i = 0; i < window.m_documentManager->documentCount(); ++i) {
            window.m_documentManager->documentAt(i)->clearModified();
        }
    }
};
