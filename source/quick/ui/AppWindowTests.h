#pragma once

// ============================================================================
// AppWindowTests - the new UI, by clicking, writing and typing in it (alpha3 7.5)
// ============================================================================
//
//   speedynote --test-app-window        (as --test-quick-host)
//
// SN_TEST_PICTURES=<folder>: pictures of the launcher, the notebook and a sheet in
// every style, light and dark, wide and narrow.
// SN_TEST_ROUNDS=<number>: instead, opens, uses and closes notebooks that often, and
// says how much memory that takes. It shouldn't grow (Linux).
// ============================================================================

#include "AppWindow.h"
#include "LibraryModel.h"
#include "QuickTheme.h"
#include "QuickTools.h"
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
#include <QTextLayout>

class AppWindowTests {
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
            Settings::set(Option::look, QStringLiteral("light"));
            Settings::set(Option::style, QStringLiteral("adwaita"));
            Settings::set(Option::controlSize, QStringLiteral("dense"));
            if (const int rounds = qEnvironmentVariableIntValue("SN_TEST_ROUNDS"); rounds > 0) {
                longUse(rounds);
            } else {
                writing();
                keys();
                looks();
                fonts();
                questions();
                pictures();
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
            Q::click(*this, item->mapToScene(QPointF(item->width() / 2, item->height() / 2)));
            Q::pump(200);
            return true;
        }
        bool click(const char* name) { return click(Q::Stage::find(app.root(), QLatin1String(name))); }
        bool click(const char* where, const char* name) { return click(in(where, name)); }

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
        check(stage.app.sheet().value(QStringLiteral("name")) == QLatin1String("color"), "the one in use can be changed");
        const QColor before = tools->colors().value(other).value<QColor>();
        stage.click("sheet", "color10");
        check(tools->colors().value(other).value<QColor>() != before, "at once");
        stage.app.back();
        check(stage.app.sheet().isEmpty(), "Back closes the sheet");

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
        stage.click("more", qPrintable(entry("page")));
        check(stage.app.pageCount() == pages + 1 && stage.app.panel().isEmpty(), "a page more, from the menu");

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

        stage.app.openSheet(QStringLiteral("text"), {{QStringLiteral("title"), QStringLiteral("Name")}});
        Q::pump(400);
        press("tool.pen");
        press("edit.undo");
        check(tool(stage) == QLatin1String("eraser") && stage.app.pageCount() == pages + 1, "nothing while a sheet is open");
        Q::type(stage, QStringLiteral("abc"));
        check(stage.in("sheet", "answer")->property("text").toString().endsWith(QLatin1String("abc")), "it can be typed into");
        Q::key(stage, Qt::Key_Escape);
        check(stage.app.sheet().isEmpty(), "Escape closes it");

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
        check(stage.app.sheet().value(QStringLiteral("name")) == QLatin1String("question") && stage.app.tabs().size() == 1,
              "without auto save it asks first");
        stage.app.closeSheet();
        Q::pump(300);
        check(stage.app.tabs().size() == 1, "no answer: it stays open");
        stage.app.closeTab(0);
        stage.app.closeTab(0);
        stage.app.closeAll([] {});
        Q::pump(400);
        stage.click("sheet", "button0");
        Q::pump(500);
        check(stage.app.sheet().isEmpty(), "asked once, however often it is closed");
        check(stage.app.tabs().isEmpty() && stage.app.page() == QLatin1String("launcher"), "saved and closed, back in the launcher");
        Settings::remove(Option::autoSave);
        stage.app.openNotebook(path);
        Q::pump(500);
        check(stage.app.tabs() == QStringList(QStringLiteral("Mine")) && Q::strokes(*stage.notebook()) == 2, "all of it is there again");
        stage.app.openNotebook(path);
        check(stage.app.tabs().size() == 1, "it isn't opened twice");
        stage.app.openNotebook(folder.filePath(QStringLiteral("none.snb")));
        Q::pump(300);
        check(stage.app.sheet().value(QStringLiteral("name")) == QLatin1String("question"), "one that is gone: it says so");
        stage.app.closeSheet();
        bool closed = false;
        stage.app.closeAll([&] { closed = true; });
        Q::pump(100);
        check(closed && stage.app.tabs().isEmpty(), "all closed");
    }

    static void pictures()
    {
        const QString out = qEnvironmentVariable("SN_TEST_PICTURES");
        if (out.isEmpty() || !QDir().mkpath(out)) {
            return;
        }
        for (const QSize size : {QSize(1200, 800), QSize(400, 780)}) {
            Stage stage(size);
            const auto picture = [&](const char* what) {
                stage.grab().save(QStringLiteral("%1/%2-%3-%4-%5.png").arg(out, size.width() > 600 ? QStringLiteral("wide") : QStringLiteral("narrow"),
                    QLatin1String(what), Settings::get(Option::style), Settings::get(Option::look)));
            };
            const auto all = [&](const char* what) {
                for (const char* style : {"adwaita", "material", "winui"}) {
                    for (const char* look : {"light", "dark"}) {
                        Settings::set(Option::style, QLatin1String(style));
                        Settings::set(Option::look, QLatin1String(look));
                        Q::pump(200);
                        picture(what);
                    }
                }
            };
            all("launcher");
            stage.app.newNotebook(false);
            Q::pump(500);
            stage.app.findChild<QuickTools*>()->pick(QStringLiteral("pen"));
            stage.write({size.width() * 0.4, 400.0}, {size.width() * 0.8, 450.0});
            stage.click("tray", "pen");
            Q::pump(400);
            all("notebook");
            stage.app.openSheet(QStringLiteral("look"));
            Q::pump(400);
            all("sheet");
            stage.app.closeSheet();
        }
    }
};
