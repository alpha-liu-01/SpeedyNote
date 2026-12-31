#pragma once

// ============================================================================
// AppWindowTests - the new UI, by clicking, writing and typing in it (alpha3 7.5)
// ============================================================================
//
//   speedynote --test-app-window        (as --test-quick-host)
//
// SN_TEST_PICTURES=<folder>: only pictures of every page, menu and sheet: in every
// style, light and dark, at the sizes of phones, tablets and a desktop, and with long
// and with Chinese texts. Says which texts don't fit. SN_TEST_SIZE=<name>: one size,
// SN_TEST_WORDS=<plain, long or chinese>.
// SN_TEST_ROUNDS=<number>: instead, opens, uses and closes notebooks that often, and
// says how much memory that takes. It shouldn't grow (Linux).
// ============================================================================

#include "AppWindow.h"
#include "FormFactor.h"
#include "LibraryModel.h"
#include "QuickTheme.h"
#include "QuickTools.h"
#include "Talk.h"
#include "../QuickHostTests.h"
#include "../../app/Actions.h"
#include "../../app/AppState.h"
#include "../../app/Settings.h"
#include "../../app/SettingsTests.h"
#include "../../core/DocumentManager.h"
#include "../../core/NotebookLibrary.h"
#include "../../theme/ThemeManager.h"

#include <QFontDatabase>
#include <QGlyphRun>
#include <QRawFont>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTextLayout>

class AppWindowTests {
    friend class AppShellTests;
    friend class LauncherTests;
    friend class NotebookPageTests;
    friend class PaneTests;
    friend class AppDutiesTests;
    using Q = QuickHostTests;

public:
    static bool runAllTests()
    {
        printf("\n=== The new UI (alpha3) ===\n");
        Q::s_failures = 0;
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        QStandardPaths::setTestModeEnabled(true);
        AppWindow::registerTypes();
        {
            SettingsFile settings;
            const QDateTime began = QDateTime::currentDateTime().addSecs(-1);
            QStringList before;
            for (const NotebookInfo& book : NotebookLibrary::instance()->recentNotebooks()) {
                before += book.bundlePath;
            }
            Settings::set(Option::welcomed, true);
            Settings::set(Option::restoreTabs, false);  // only where it is tested
            Settings::set(Option::look, QStringLiteral("light"));
            ToolState::instance().load();  // a dark system has light pens
            Settings::set(Option::style, QStringLiteral("adwaita"));
            Settings::set(Option::controlSize, QStringLiteral("dense"));
            if (const int rounds = qEnvironmentVariableIntValue("SN_TEST_ROUNDS"); rounds > 0) {
                longUse(rounds);
            } else if (qEnvironmentVariableIsSet("SN_TEST_PICTURES")) {
                pictures();
            } else {
                started();
                writing();
                keys();
                looks();
                fonts();
                questions();
            }
            // Someone's own notebooks may be beside them
            for (const NotebookInfo& book : NotebookLibrary::instance()->recentNotebooks()) {
                if (!before.contains(book.bundlePath)) {
                    if (DocumentManager::isInUnnamedFolder(book.bundlePath) && book.lastAccessed >= began) {
                        QDir(book.bundlePath).removeRecursively();
                    }
                    NotebookLibrary::instance()->removeFromRecent(book.bundlePath);
                }
            }
            NotebookLibrary::instance()->save();
        }
        QStandardPaths::setTestModeEnabled(false);
        printf("%s\n", Q::s_failures ? "=== The new UI: FAILED ===" : "=== The new UI: PASSED ===");
        return Q::s_failures == 0;
    }

private:
    struct Stage {
        AppWindow app;
        bool ok = false;

        explicit Stage(QSize size = {1200, 800})
        {
            app.window().frame()->setPosition(40, 40);
            ok = app.start();
            app.window().frame()->resize(size);
            Q::pump(500);
            const QQuickWindow* in = content();
            const bool focus = QGuiApplication::focusWindow() == app.window().frame();
            if (in->size() != size || !focus) {
                printf("       (the window has %dx%d instead of %dx%d, and %s)\n", in->width(), in->height(), size.width(),
                       size.height(), focus ? "the focus" : "not the focus");
            }
        }
        ~Stage()
        {
            for (int i = 0; i < app.documents().documentCount(); ++i) {
                app.documents().documentAt(i)->clearModified();
            }
        }
        QQuickWindow* content() const { return const_cast<AppWindow&>(app).window().content(); }
        DocumentViewport* view() { return app.state().view(); }
        Document* notebook() { return app.state().notebook(); }

        QQuickItem* in(const char* where, const char* name) const
        {
            QQuickItem* parent = Q::Stage::find(app.root(), QLatin1String(where));
            return parent ? Q::Stage::find(parent, QLatin1String(name)) : nullptr;
        }
        bool click(QQuickItem* item)
        {
            if (!item || !item->isVisible()) {
                return false;
            }
            // SN_TEST_FINGER: all buttons are pressed with a finger, which Qt handles differently
            static const bool finger = qEnvironmentVariableIsSet("SN_TEST_FINGER");
            const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
            finger ? Q::touch(*this, at) : Q::click(*this, at);
            Q::pump(200);
            return true;
        }
        // What was made anew a moment ago has no place yet
        bool click(const char* name)
        {
            Q::pump(20);
            return click(Q::Stage::find(app.root(), QLatin1String(name)));
        }
        bool click(const char* where, const char* name)
        {
            Q::pump(20);
            return click(in(where, name));
        }

        void write(QPointF from, QPointF to, int waitMs = 0)
        {
            Q::pen(*this, QEvent::TabletPress, from);
            for (int i = 1; i <= 12; ++i) {
                Q::pen(*this, QEvent::TabletMove, from + (to - from) * i / 12.0);
                Q::pump(waitMs / 12);
            }
            Q::pen(*this, QEvent::TabletRelease, to);
            Q::pump(40);
        }
        QImage grab() const { return content()->grabWindow(); }
    };

    static void check(bool ok, const char* what) { Q::check(ok, what); }
    static QString tool(Stage& stage) { return stage.app.findChild<QuickTools*>()->tool(); }

    static void writing()
    {
        printf(" a notebook\n");
        Stage stage;
        check(stage.ok && stage.app.page() == QLatin1String("launcher"), "it begins with the launcher");
        check(stage.click("make") && stage.click("newMenu", "entry0"), "a new notebook");
        Q::pump(400);
        check(stage.app.page() == QLatin1String("notebook") && stage.app.tabs().size() == 1 && stage.app.isPaged(),
              "opens, and the launcher is gone");
        if (!stage.view()) {
            return;
        }
        check(stage.click("tray", "pen") || tool(stage) == QLatin1String("pen"), "the pen is in the tray");
        const auto count = [&] { return Q::strokes(*stage.notebook()); };
        stage.write({400, 400}, {600, 430});
        check(count() == 1 && stage.app.canUndo(), "the pen writes");
        stage.click("tray", "undo");
        check(count() == 0 && stage.app.canRedo(), "undo in the tray");
        stage.click("tray", "redo");
        check(count() == 1, "and redo");

        stage.click("tray", "marker");
        check(tool(stage) == QLatin1String("marker"), "another tool");
        QQuickItem* tray = Q::Stage::find(stage.app.root(), QLatin1String("tray"));
        const bool open = tray->property("opened").toBool();
        stage.click("tray", "marker");
        check(tray->property("opened").toBool() != open, "a second tap opens and closes its options");
        if (open) {
            stage.click("tray", "marker");
        }
        Q::pump(300);
        QuickTools* tools = stage.app.findChild<QuickTools*>();
        const int other = tools->color() == 1 ? 0 : 1;
        stage.click("swatches", qPrintable(QStringLiteral("color%1").arg(other)));
        check(tools->color() == other, "another colour");
        stage.click("swatches", qPrintable(QStringLiteral("color%1").arg(other)));
        Q::pump(350);
        check(stage.app.talk().sheet().value(QStringLiteral("name")) == QLatin1String("color"), "the one in use can be changed");
        const QColor before = tools->colors().value(other).value<QColor>();
        stage.click("sheet", "color10");
        check(tools->colors().value(other).value<QColor>() != before, "at once");
        stage.app.back();
        check(stage.app.talk().sheet().isEmpty(), "Back closes the sheet");

        stage.click("tray", "pen");
        const qreal wide = tray->width();
        Q::mouse(stage, QEvent::MouseMove, {300, 500}, Qt::NoButton, Qt::NoButton);  // as the system does with a pen
        Q::pen(stage, QEvent::TabletPress, {300, 500});
        Q::pen(stage, QEvent::TabletMove, {310, 505});
        Q::pump(800);
        check(tray->width() < 80 && wide > 300, "the tray is small while writing");
        Q::pen(stage, QEvent::TabletRelease, {310, 505});
        Q::pump(300);
        check(tray->width() < 80, "and stays so between two words");
        Q::mouse(stage, QEvent::MouseMove, tray->mapToScene(QPointF(30, 30)), Qt::NoButton, Qt::NoButton);
        Q::pump(500);
        check(qAbs(tray->width() - wide) < 1, "until the pen or mouse comes near");

        const qsizetype had = count();
        const QPointF edge(stage.content()->width() - 20, 420);  // some systems decide how large a window is
        const QPointF grip = stage.in("tray", "grip")->mapToScene(QPointF(13, 20));
        Q::mouse(stage, QEvent::MouseButtonPress, grip, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 10; ++i) {
            Q::mouse(stage, QEvent::MouseMove, grip + (edge - grip) * i / 10.0, Qt::NoButton, Qt::LeftButton);
            Q::pump(10);
        }
        Q::mouse(stage, QEvent::MouseButtonRelease, edge, Qt::LeftButton, Qt::NoButton);
        Q::pump(500);
        check(stage.app.trayEdge() == QLatin1String("right") && tray->x() > edge.x() - 100 && tray->height() > tray->width(),
              "it can be moved to another edge");
        check(count() == had, "which writes nothing");
        stage.app.setTrayEdge(QStringLiteral("top"));
        Q::pump(300);

        stage.click("tray", "lasso");
        const QPolygonF loop({{360, 360}, {640, 360}, {640, 470}, {360, 470}, {362, 364}});
        for (int i = 0; i < 40; ++i) {
            const QPointF at = loop[i / 10] + (loop[i / 10 + 1] - loop[i / 10]) * (i % 10) / 10.0;
            Q::pen(stage, i ? QEvent::TabletMove : QEvent::TabletPress, at);
        }
        Q::pen(stage, QEvent::TabletRelease, loop.last());
        Q::pump(200);
        check(!stage.app.selection().isEmpty() && stage.in("selection", "delete"), "the lasso has a menu");
        stage.click("selection", "delete");
        check(count() == had - 1 && stage.app.selection().isEmpty(), "which deletes what is selected");

        stage.click("moreButton");
        const int pages = stage.app.pageCount();
        const auto entry = [&](const char* icon) {
            // By what it does: the first entries depend on the notebook
            const QVariantList all = Q::Stage::find(stage.app.root(), QLatin1String("more"))->property("entries").value<QJSValue>().toVariant().toList();
            for (int i = 0; i < all.size(); ++i) {
                if (all[i].toMap().value(QStringLiteral("key")) == QLatin1String(icon)) {
                    return QStringLiteral("entry%1").arg(i);
                }
            }
            return QString();
        };
        stage.click("more", qPrintable(entry("view.layers")));
        check(stage.app.areLayersOpen() && stage.app.panel().isEmpty(), "layers, from the menu");
        stage.app.setLayersOpen(false);
        stage.app.run(QStringLiteral("document.add_page"));
        check(stage.app.pageCount() == pages + 1, "a page more");

        stage.app.newNotebook(true);
        Q::pump(400);
        check(stage.app.tabs().size() == 2 && !stage.app.isPaged(), "a canvas beside it");
        stage.app.setPanel(QStringLiteral("canvas"));
        stage.click("tab0");
        check(stage.app.tab() == 0 && stage.app.isPaged(), "tabs switch between them");
        check(stage.app.panel().isEmpty(), "a menu of the other one closes");
        const QPointF place(500, 500);
        Q::mouse(stage, QEvent::MouseButtonPress, place, Qt::LeftButton, Qt::LeftButton);
        check(stage.app.isWriting(), "the mouse writes");
        Q::mouse(stage, QEvent::MouseMove, place + QPointF(10, 0), Qt::NoButton, Qt::NoButton);
        check(!stage.app.isWriting(), "until it moves without its button, as after a dialog");
        stage.notebook()->clearModified();
        stage.click("home");
        Q::pump(500);
        check(stage.app.page() == QLatin1String("launcher") && !stage.view()->host().canvasVisible(),
              "the launcher covers it, and it isn't drawn");
        check(!stage.app.back(), "there Back leaves the app");
    }

    static void keys()
    {
        printf(" keys\n");
        Stage stage;
        stage.app.newNotebook(false);
        Q::pump(500);
        const auto count = [&] { return Q::strokes(*stage.notebook()); };
        if (QGuiApplication::focusWindow() != stage.app.window().frame()) {
            printf("       (not tested: the window didn't get the focus, as over SSH on macOS)\n");
            return;
        }
        QuickTools* tools = stage.app.findChild<QuickTools*>();
        tools->pick(QStringLiteral("pen"));
        stage.write({400, 400}, {600, 430});
        const auto press = [&](const char* id) {
            const QKeySequence keys(ShortcutManager::instance()->shortcutForAction(QLatin1String(id)));
            check(!keys.isEmpty(), id);
            Q::key(stage, keys[0].key(), QString(), keys[0].keyboardModifiers());
        };
        press("edit.undo");
        check(count() == 0, "undo");
        press("edit.redo");
        check(count() == 1, "redo, once for each key");
        press("tool.eraser");
        check(tool(stage) == QLatin1String("eraser"), "a tool");
        const int pages = stage.app.pageCount();
        press("document.add_page");
        check(stage.app.pageCount() == pages + 1, "what the window does");

        stage.app.talk().open(QStringLiteral("text"), {{QStringLiteral("title"), QStringLiteral("Name")}});
        Q::pump(400);
        press("tool.pen");
        press("edit.undo");
        check(tool(stage) == QLatin1String("eraser") && stage.app.pageCount() == pages + 1, "nothing while a sheet is open");
        Q::type(stage, QStringLiteral("abc"));
        check(stage.in("sheet", "answer")->property("text").toString().endsWith(QLatin1String("abc")), "it can be typed into");
        Q::key(stage, Qt::Key_Escape);
        check(stage.app.talk().sheet().isEmpty(), "Escape closes it");

        press("navigation.launcher");
        Q::pump(400);
        check(stage.app.page() == QLatin1String("launcher"), "to the launcher");
        press("tool.pen");
        check(tool(stage) == QLatin1String("eraser"), "where the keys of tools do nothing");
        press("document.add_page");
        check(stage.app.pageCount() == pages + 1, "nor does one that adds a page to what isn't seen");
        QQuickItem* search = Q::Stage::find(stage.app.root(), QLatin1String("search"));
        stage.click(search);
        Q::type(stage, QStringLiteral("zz"));
        check(stage.app.findChild<LibraryModel*>()->text() == QLatin1String("zz"), "searching for a notebook");
        press("navigation.launcher");
        check(stage.app.page() == QLatin1String("notebook"), "and back");
    }

    /// Most of the notebook's page is made a little after the start, while the launcher is there. It must be complete then.
    static void started()
    {
        printf(" started in the launcher\n");
        Stage stage;
        stage.app.showLauncher();
        Q::pump(1200);
        check(Q::Stage::find(stage.app.root(), QLatin1String("textBar")) != nullptr, "the bar for text is made without being asked for");
        check(Q::Stage::find(stage.app.root(), QLatin1String("selection")) != nullptr, "and the menu at a selection");
        stage.app.newNotebook(false);
        Q::pump(600);
        stage.app.run(QStringLiteral("tool.highlighter"));
        if (QQuickItem* tray = Q::Stage::find(stage.app.root(), QLatin1String("tray"))) {
            tray->setProperty("more", true);
        }
        Q::pump(400);
        int rows = 0;
        const std::function<void(QQuickItem*)> look = [&](QQuickItem* item) {
            if (!item->isVisible()) {
                return;
            }
            if (item->property("stacked").isValid() && item->property("wanted").isValid()) {
                ++rows;
                const QVariantList choices = item->property("choices").value<QJSValue>().toVariant().toList();
                check(item->width() > 40.0 * choices.size(), "a row of choices has room for its words");
            }
            for (QQuickItem* child : item->childItems()) {
                look(child);
            }
        };
        look(stage.app.root());
        check(rows > 0, "there is one in the tray");
    }

    static void looks()
    {
        printf(" light and dark while running\n");
        Stage stage;
        stage.app.newNotebook(false);
        Q::pump(1000);
        const QImage light = stage.grab();
        const QColor around = stage.view()->m_backgroundColor;
        Settings::set(Option::look, QStringLiteral("dark"));
        Q::pump(300);
        const QImage dark = stage.grab();
        check(light.pixelColor(light.width() / 2, 6).lightness() > 180 && dark.pixelColor(dark.width() / 2, 6).lightness() < 90,
              "the bars change");
        check(stage.view()->m_backgroundColor != around, "and what is around the page");
        Settings::set(Option::look, QStringLiteral("light"));
        Q::pump(300);
        const QImage back = stage.grab();
        if (const QString out = qEnvironmentVariable("SN_TEST_PICTURES"); !out.isEmpty() && QDir().mkpath(out)) {
            light.save(out + QStringLiteral("/light.png"));
            back.save(out + QStringLiteral("/light-again.png"));
        }
        check(Q::same(light, back), "and back, to the pixel");
        Settings::set(Option::style, QStringLiteral("material"));
        Q::pump(300);
        check(light != stage.grab() && ThemeManager::instance().style().id() == QLatin1String("material"), "another style");
        Settings::set(Option::style, QStringLiteral("adwaita"));
        Q::pump(300);
        check(Q::same(light, stage.grab()), "and back again");
    }

    static qint64 memoryKb()
    {
        QFile file(QStringLiteral("/proc/self/statm"));
        return file.open(QIODevice::ReadOnly) ? file.readAll().split(' ').value(1).toLongLong() * 4 : 0;
    }

    static void longUse(int rounds)
    {
        printf(" long use\n");
        QTemporaryDir folder;
        Stage stage;
        QStringList paths;
        for (const bool edgeless : {false, true}) {
            stage.app.newNotebook(edgeless);
            Q::pump(300);
            for (int i = 0; i < 8 && !edgeless; ++i) {
                stage.app.run(QStringLiteral("document.add_page"));
            }
            stage.app.findChild<QuickTools*>()->pick(QStringLiteral("pen"));
            for (int i = 0; i < 10; ++i) {
                stage.write({300, 200.0 + 40 * i}, {900, 230.0 + 40 * i});
            }
            paths.append(folder.filePath(edgeless ? QStringLiteral("Canvas.snb") : QStringLiteral("Pages.snb")));
            check(stage.app.documents().saveDocumentAs(stage.notebook(), paths.last()), "saved");
        }
        stage.app.closeAll([] {});
        Q::pump(200);
        for (int round = 0; round < rounds; ++round) {
            for (const QString& path : std::as_const(paths)) {
                stage.app.openNotebook(path);
                Q::pump(60);
                DocumentViewport& view = *stage.view();
                view.setZoomLevel(0.4);
                Q::pump(30);
                view.setZoomLevel(1.5);
                Q::pump(30);
                view.zoomToActualSize();
                for (int i = 0; i < 4 && !stage.notebook()->isEdgeless(); ++i) {
                    view.scrollToPage(i * 2);
                    Q::pump(20);
                }
                stage.write({400, 400}, {600, 430});
                stage.app.run(QStringLiteral("edit.undo"));
            }
            stage.app.setPanel(QStringLiteral("more"));
            Q::pump(40);
            stage.app.setPanel(QString());
            stage.click("tab0");
            stage.app.showLauncher();
            Q::pump(60);
            stage.app.closeAll([] {});
            Q::pump(40);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);  // as app.exec() does
            if (round % 20 == 19) {
                printf("   %4d: %lld MB\n", round + 1, static_cast<long long>(memoryKb() / 1024));
                fflush(stdout);
            }
        }
        check(stage.app.tabs().isEmpty(), "all closed");
    }

    /// The font that draws this character
    static QString drawnWith(const QFont& font, const QString& character)
    {
        QTextLayout layout(character, font);
        layout.beginLayout();
        layout.createLine();
        layout.endLayout();
        const QList<QGlyphRun> runs = layout.glyphRuns();
        return runs.isEmpty() ? QString() : runs.first().rawFont().familyName();
    }

    static void fonts()
    {
        printf(" fonts\n");
        const QString han = QStringLiteral("\u4e2d");
        const QStringList system = QGuiApplication::font().families();
        // The platform's first with Chinese; without one Qt chooses, and there is nothing to compare
        QString wanted;
        for (const QString& family : system) {
            if (QFontDatabase::hasFamily(family)
                && QRawFont::fromFont(QFont(family)).supportsCharacter(han.at(0))) {
                wanted = drawnWith(QFont(family), han);
                break;
            }
        }
        printf("   Chinese with \"%s\"\n", qUtf8Printable(wanted));
        for (const QString& style : Style::available()) {
            Settings::set(Option::style, style);
            const QuickTheme theme;
            bool all = true, same = true;
            for (const int size : {theme.small(), theme.normal(), theme.large()}) {
                for (const int weight : {400, theme.strong()}) {
                    const QFont font = theme.font(size, weight);
                    all &= font.pixelSize() == size && font.weight() == weight;
                    for (const QString& family : system) {
                        all &= font.families().contains(family);
                    }
                    same &= wanted.isEmpty() || drawnWith(font, han) == wanted;
                }
            }
            check(all, "the platform's fonts come after the style's");
            check(same, "and draw Chinese in every size and weight");
        }
        Settings::set(Option::style, QStringLiteral("adwaita"));
    }

    static void questions()
    {
        printf(" closing\n");
        QTemporaryDir folder;
        Stage stage;
        const QString path = folder.filePath(QStringLiteral("Mine.snb"));
        stage.app.newNotebook(false);
        Q::pump(400);
        stage.write({400, 400}, {600, 430});
        stage.notebook()->name = QStringLiteral("Mine");
        check(stage.app.documents().saveDocumentAs(stage.notebook(), path), "it is saved");
        stage.app.findChild<QuickTools*>()->pick(QStringLiteral("pen"));
        stage.write({400, 500}, {600, 530});
        Settings::set(Option::autoSave, false);
        stage.app.closeTab(0);
        Q::pump(400);
        check(stage.app.talk().sheet().value(QStringLiteral("name")) == QLatin1String("question") && stage.app.tabs().size() == 1,
              "without auto save it asks first");
        stage.app.talk().close();
        Q::pump(300);
        check(stage.app.tabs().size() == 1, "no answer: it stays open");
        stage.app.closeTab(0);
        stage.app.closeTab(0);
        stage.app.closeAll([] {});
        Q::pump(400);
        stage.click("sheet", "button0");
        Q::pump(500);
        check(stage.app.talk().sheet().isEmpty(), "asked once, however often it is closed");
        check(stage.app.tabs().isEmpty() && stage.app.page() == QLatin1String("launcher"), "saved and closed, back in the launcher");
        Settings::remove(Option::autoSave);
        stage.app.openNotebook(path);
        Q::pump(500);
        check(stage.app.tabs() == QStringList(QStringLiteral("Mine")) && Q::strokes(*stage.notebook()) == 2, "all of it is there again");
        stage.app.openNotebook(path);
        check(stage.app.tabs().size() == 1, "it isn't opened twice");
        stage.app.openNotebook(folder.filePath(QStringLiteral("none.snb")));
        Q::pump(300);
        check(stage.app.talk().sheet().value(QStringLiteral("name")) == QLatin1String("question"), "one that is gone: it says so");
        stage.app.talk().close();
        bool closed = false;
        stage.app.closeAll([&] { closed = true; });
        Q::pump(100);
        check(closed && stage.app.tabs().isEmpty(), "all closed");
    }

    /// What the texts of the UI may be like in another language.
    struct Stretched final : QTranslator {
        bool chinese = false;
        bool isEmpty() const override { return false; }
        QString translate(const char* context, const char* source, const char*, int) const override
        {
            // Those that the canvas finds in Qt are not ours
            if (!source || !*source || qstrncmp(context, "Q", 1) == 0) {
                return {};
            }
            const QString text = QString::fromUtf8(source);
            const QString more = chinese ? QStringLiteral("笔记本设置颜色") : QStringLiteral("ungen und so weiter");
            return chinese ? more.left(qBound(2, int(text.size()) / 2, 7)) + (text.contains(QLatin1String("%1")) ? QStringLiteral("%1") : QString())
                           : text + more.left(qMax(3, int(text.size()) * 2 / 5));
        }
    };

    /// Texts and signs that are cut off or stick out, things too small for a finger, and ends that are almost round.
    static void lookOver(QQuickItem* item, const QRectF& room, bool touch, QSet<QString>& found, bool scrolls = false)
    {
        if (!item->isVisible() || item->opacity() < 0.05) {
            return;
        }
        const QRectF place = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
        if (item->clip() && !room.intersects(place)) {
            return;
        }
        const QRectF inside = item->clip() ? room.intersected(place) : room;
        const QString text = item->property("text").toString();
        if (item->inherits("QQuickText") && !text.isEmpty() && !scrolls && place.center().y() > room.bottom()) {
            found.insert(QStringLiteral("out of reach: %1").arg(text));
        }
        if (item->inherits("QQuickText") && !text.isEmpty() && inside.intersects(place)) {
            const qreal wanted = item->property("contentWidth").toReal();
            if (item->property("truncated").toBool()) {
                found.insert(QStringLiteral("cut off: %1").arg(text));
            } else if (wanted > item->width() + 1.5 || place.right() > inside.right() + 1.5 || place.left() < inside.left() - 1.5) {
                found.insert(QStringLiteral("sticks out: %1").arg(text));
            }
        }
        if (touch && item->inherits("QQuickItem") && item->property("says").isValid() && item->property("size").isValid()
            && qMax(item->width(), item->property("size").toReal()) < 44) {
            found.insert(QStringLiteral("small (%1): %2").arg(item->width()).arg(item->property("says").toString()));
        }
        if (item->inherits("QQuickRectangle") && item->width() >= item->height() && inside.intersects(place)) {
            const qreal radius = item->property("radius").toReal(), round = item->height() / 2;
            const QString what = QStringLiteral("%1 x %2, corners %3").arg(item->width()).arg(item->height()).arg(radius);
            if (item->height() > 20 && radius < round - 1 && radius > 0.7 * round) {
                found.insert(QStringLiteral("almost round: %1").arg(what));
            }
            if (radius > 0 && item->width() <= 48 && (place.right() > inside.right() + 0.5 || place.left() < inside.left() - 0.5)) {
                found.insert(QStringLiteral("cut at the side: %1").arg(what));
            }
        }
        for (QQuickItem* child : item->childItems()) {
            lookOver(child, inside, touch, found, scrolls || item->clip());
        }
    }

    /// Every page, menu and sheet. SN_TEST_SIZE: one of the sizes only, so that several can run at once.
    static void pictures()
    {
        const QString out = qEnvironmentVariable("SN_TEST_PICTURES");
        if (out.isEmpty() || !QDir().mkpath(out)) {
            return;
        }
        const struct { const char* name; QSize size; bool touch; } sizes[] = {
            {"phone", {360, 800}, true}, {"phone-sideways", {800, 360}, true}, {"8inch", {600, 960}, true},
            {"10inch", {1143, 686}, true}, {"desktop", {1600, 1000}, false}};
        const QString only = qEnvironmentVariable("SN_TEST_SIZE");
        for (const auto& kind : sizes) {
            if (!only.isEmpty() && only != QLatin1String(kind.name)) {
                continue;
            }
            QGuiApplication::styleHints()->setCursorFlashTime(0);  // else two pictures of the same differ
            Settings::set(Option::controlSize, kind.touch ? QStringLiteral("touch") : QStringLiteral("dense"));
            const QString wordsOnly = qEnvironmentVariable("SN_TEST_WORDS");
            for (const char* words : {"plain", "long", "chinese"}) {
                if (!wordsOnly.isEmpty() && wordsOnly != QLatin1String(words)) {
                    continue;
                }
                const bool plain = !qstrcmp(words, "plain");
                Stretched other;
                other.chinese = !qstrcmp(words, "chinese");
                if (!plain) {
                    QCoreApplication::installTranslator(&other);
                }
                scenes(out, QLatin1String(kind.name), kind.size, kind.touch, QLatin1String(words), plain);
                QCoreApplication::removeTranslator(&other);
            }
        }
        Settings::set(Option::controlSize, QStringLiteral("dense"));
    }

    static void scenes(const QString& out, const QString& kind, QSize size, bool touch, const QString& words, bool allLooks)
    {
        QTemporaryDir folder;
        Settings::set(Option::look, QStringLiteral("light"));
        Stage stage(size);
        const QStringList names{QStringLiteral("Analysis II"), QStringLiteral("线性代数 第三章 特征值与特征向量"),
                                QStringLiteral("Minutes of the meeting about the very long names that some people like"),
                                QStringLiteral("مرحبا"), QStringLiteral("Physics")};
        QSet<QString> told;
        // Pages in every look, sheets in the two that differ most
        const auto all = [&](const char* what, bool everyLook = true) {
            for (const char* style : {"material", "winui", "adwaita"}) {
                for (const char* look : {"light", "dark"}) {
                    const bool usual = !qstrcmp(style, "material") && !qstrcmp(look, "light");
                    const bool other = !qstrcmp(style, "adwaita") && !qstrcmp(look, "dark");
                    if (!usual && !(allLooks && (everyLook || other))) {
                        continue;
                    }
                    Settings::set(Option::style, QLatin1String(style));
                    Settings::set(Option::look, QLatin1String(look));
                    Q::pump(120);
                    stage.grab().save(QStringLiteral("%1/%2~%3~%4~%5~%6.png").arg(out, kind, QLatin1String(what), words,
                                                                                QLatin1String(style), QLatin1String(look)));
                    QSet<QString> found;
                    lookOver(stage.app.root(), QRectF(QPointF(), stage.app.root()->size()), touch, found);
                    for (const QString& one : std::as_const(found)) {
                        const bool isName = std::any_of(names.begin(), names.end(), [&](const QString& name) { return one.endsWith(name); });
                        if (!isName && !told.contains(one)) {  // names may be shortened
                            told.insert(one);
                            printf("  look: %s, %s, %s, %s: %s\n", qPrintable(kind), what, qPrintable(words), style, qPrintable(one));
                        }
                    }
                }
            }
        };
        const auto sheet = [&](const char* what, const QString& name, const QVariantMap& values = {}) {
            stage.app.talk().open(name, values);
            Q::pump(400);
            all(what, false);
            stage.app.talk().close();
            Q::pump(320);
        };
        // Notebooks with names of all kinds
        for (const QString& name : names) {
            stage.app.newNotebook(name == QLatin1String("Physics"));
            Q::pump(200);
            stage.notebook()->name = name;
            check(stage.app.documents().saveDocumentAs(stage.notebook(), folder.filePath(name.left(12) + QStringLiteral(".snb"))), "a notebook for the pictures");
        }
        emit stage.app.tabsChanged();
        auto* tools = stage.app.findChild<QuickTools*>();
        stage.app.setTab(0);
        tools->pick(QStringLiteral("pen"));
        const QPointF from(size.width() * 0.4, size.height() * 0.5), to(size.width() * 0.8, size.height() * 0.56);
        stage.write(from, to);
        Q::pump(300);
        all("notebook");
        tools->pick(QStringLiteral("lasso"));
        const QPointF corners[] = {from - QPointF(25, 30), {to.x() + 25, from.y() - 30}, to + QPointF(25, 30), {from.x() - 25, to.y() + 30}, from - QPointF(25, 30)};
        Q::pen(stage, QEvent::TabletPress, corners[0]);
        for (int side = 0; side < 4; ++side) {
            for (int i = 1; i <= 6; ++i) {
                Q::pen(stage, QEvent::TabletMove, corners[side] + (corners[side + 1] - corners[side]) * i / 6.0);
            }
        }
        Q::pen(stage, QEvent::TabletRelease, corners[4]);
        Q::pump(300);
        check(!stage.app.selection().isEmpty(), "something is selected for the pictures");
        all("notebook-selection");
        stage.app.clearSelection();
        const auto panel = [&](const char* what, const char* name) {
            stage.app.setPanel(QLatin1String(name));
            Q::pump(300);
            all(what, false);
            stage.app.setPanel({});
            Q::pump(200);
        };
        const auto options = [&](const char* tool) {
            tools->pick(QLatin1String(tool));
            if (QQuickItem* tray = Q::Stage::find(stage.app.root(), QLatin1String("tray"))) {
                tray->setProperty("more", true);
                Q::pump(300);
                all(qPrintable(QStringLiteral("tray-") + QLatin1String(tool)), false);
                tray->setProperty("more", false);
            }
        };
        const bool small = stage.app.form().isNarrow() || stage.app.form().isLow();
        for (const char* tool : {"pen", "highlighter", "eraser", "image"}) {
            options(tool);
        }
        if (!small) {
            stage.app.setTrayEdge(QStringLiteral("left"));
            Q::pump(300);
            for (const char* tool : {"pen", "eraser", "highlighter"}) {
                tools->pick(QLatin1String(tool));
                Q::Stage::find(stage.app.root(), QLatin1String("tray"))->setProperty("more", true);
                Q::pump(300);
                all(qPrintable(QStringLiteral("tray-left-") + QLatin1String(tool)), false);
            }
            stage.app.setTrayEdge(QStringLiteral("top"));
            stage.app.setSidebarOpen(true);
            Q::pump(400);
            all("sidebar");
            stage.app.setSidebarOpen(false);
            panel("more-tray", "more");
            Settings::set(Option::layout, QStringLiteral("pens"));
            Q::pump(400);
            tools->pickPen(1);
            Q::pump(300);
            all("pens");
            for (const char* name : {"pen", "eraser", "tool", "insert", "tabs", "more"}) {
                tools->pick(QLatin1String(!qstrcmp(name, "eraser") ? "eraser" : !qstrcmp(name, "insert") ? "highlighter" : !qstrcmp(name, "tool") ? "text" : "pen"));
                panel(qPrintable(QStringLiteral("pens-") + QLatin1String(name)), name);
            }
            Settings::set(Option::hand, QStringLiteral("left"));
            Q::pump(300);
            panel("pens-left-handed", "pen");
            Settings::remove(Option::hand);
        } else {
            panel("small-tabs", "tabs");
            panel("small-more", "more");
        }
        tools->pickPen(0);
        sheet("sheet-pen", QStringLiteral("pen"));
        tools->pick(QStringLiteral("eraser"));
        sheet("sheet-eraser", QStringLiteral("eraser"));
        tools->pick(QStringLiteral("highlighter"));
        sheet("sheet-insert", QStringLiteral("insert"));
        tools->pick(QStringLiteral("text"));
        sheet("sheet-tool", QStringLiteral("tool"));
        tools->pick(QStringLiteral("pen"));
        sheet("sheet-pages", QStringLiteral("pages"));
        sheet("sheet-color", QStringLiteral("color"), {{QStringLiteral("index"), 0}});
        sheet("sheet-width", QStringLiteral("width"), {{QStringLiteral("index"), 0}});
        sheet("sheet-tray", QStringLiteral("tray"));
        sheet("sheet-key", QStringLiteral("key"), {{QStringLiteral("id"), QStringLiteral("tool.pan")}});
        sheet("sheet-licences", QStringLiteral("licences"));
        stage.app.talk().say(QStringLiteral("Pen removed"), [] {});
        Q::pump(300);
        all("told");
        stage.app.talk().undo();
        Settings::remove(Option::layout);
        Q::pump(300);
        sheet("sheet-text", QStringLiteral("text"), {{QStringLiteral("title"), QStringLiteral("Name of the notebook")}});
        sheet("sheet-question", QStringLiteral("question"),
              {{QStringLiteral("title"), QStringLiteral("Save changes to \u201cMinutes of the meeting about the very long names\u201d?")},
               {QStringLiteral("text"), QStringLiteral("The notebook has changes that are not saved. If you close it without saving, they are lost.")},
               {QStringLiteral("buttons"), QStringList{QStringLiteral("Save"), QStringLiteral("Close without saving"), QStringLiteral("Cancel")}}});
        stage.app.showLauncher();
        Q::pump(500);
        all("launcher");
        stage.app.setPanel(QStringLiteral("new"));
        Q::pump(250);
        all("launcher-new");
        stage.app.setPanel({});
        Q::pump(250);
        check(stage.click("books", "more"), "a notebook's menu for the pictures");
        Q::pump(250);
        all("launcher-book");
        stage.app.setPanel({});
        for (const char* part : {"", "pen", "look", "language", "paper", "books", "keys", "about"}) {
            stage.app.openSettings(QLatin1String(part));
            Q::pump(450);
            QQuickItem* list = Q::Stage::find(stage.app.root(), QLatin1String("options"));
            all(qPrintable(QStringLiteral("settings-") + QLatin1String(part)), !qstrcmp(part, "look"));
            const qreal end = list ? list->property("contentHeight").toReal() - list->height() + list->property("originY").toReal() : 0;
            if (end > 40 && qstrcmp(part, "keys")) {
                list->setProperty("contentY", end);
                Q::pump(100);
                all(qPrintable(QStringLiteral("settings-") + QLatin1String(part) + QStringLiteral("-end")), false);
            }
        }
        if (QQuickItem* settings = Q::Stage::find(stage.app.root(), QLatin1String("settings"))) {
            settings->setProperty("text", QStringLiteral("p"));
            Q::pump(300);
            all("settings-found", false);
        }
        stage.app.closeCover();
        Q::pump(400);
        stage.app.setCover(QStringLiteral("welcome"));
        Q::pump(300);
        all("welcome");
        stage.app.closeCover();
    }
};
