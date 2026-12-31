#pragma once

// ============================================================================
// PaneTests - two panes, and one notebook in two of them (beta1 Phase 6)
// ============================================================================
//
//   speedynote --test-app-panes         (as --test-app-window)
//
// SN_TEST_PICTURES=<folder>: only pictures.
// SN_TEST_PAGES=<number>: only how long things take with two notebooks of that many pages.
// ============================================================================

#include "AppShellTests.h"
#include "LayersModel.h"
#include "Pane.h"
#include "PagesModel.h"
#include "QuickCards.h"
#include "ScrollModel.h"
#include "../../core/DocumentSession.h"

class PaneTests {
    using Q = QuickHostTests;
    using Stage = AppWindowTests::Stage;
    using Shell = AppShellTests;

public:
    static bool runAllTests()
    {
        printf("\n=== Two panes (beta1) ===\n");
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
            if (qEnvironmentVariableIsSet("SN_TEST_PICTURES")) {
                pictures(folder);
            }
            const int large = qEnvironmentVariableIntValue("SN_TEST_PAGES");
            if (large > 0) {
                speed(folder, large);
            }
            const QStringList only = large > 0 || qEnvironmentVariableIsSet("SN_TEST_PICTURES") ? QStringList(QStringLiteral("none")) : qEnvironmentVariable("SN_TEST_PART").split(QLatin1Char('+'), Qt::SkipEmptyParts);
            const auto part = [&](const char* name, const std::function<void()>& run) {
                if (only.isEmpty() || only.contains(QLatin1String(name))) {
                    printf(" %s\n", name);
                    run();
                }
            };
            part("sides", [&] { sides(folder); });
            part("input", [&] { input(folder); });
            part("border", [&] { border(folder); });
            part("lockedPanes", [&] { lockedPanes(folder); });
            part("dragTabs", [&] { dragTabs(folder); });
            part("mobileTabs", [&] { mobileTabs(folder); });
            part("longRow", [&] { longRow(folder); });
            part("restoreLayout", [&] { restoreLayout(folder); });
            part("twice", [&] { twice(folder); });
            part("layersApart", [&] { layersApart(folder); });
            part("layersOnPages", [&] { layersOnPages(folder); });
            part("closing", [&] { closing(folder); });
            part("again", [&] { again(folder); });
            part("small", [&] { small(folder); });
            part("cards", [&] { cards(folder); });
            part("dragPages", [&] { dragPages(folder); });
            part("rows", [&] { rows(folder); });
            part("menus", [&] { menus(folder); });
            part("trouble", [&] { trouble(folder); });
            for (const NotebookInfo& book : NotebookLibrary::instance()->recentNotebooks()) {
                if (!before.contains(book.bundlePath)) {
                    NotebookLibrary::instance()->removeFromRecent(book.bundlePath);
                }
            }
            NotebookLibrary::instance()->save();
        }
        QStandardPaths::setTestModeEnabled(false);
        printf("%s\n", Q::s_failures ? "=== Two panes: FAILED ===" : "=== Two panes: PASSED ===");
        return Q::s_failures == 0;
    }

private:
    static void check(bool ok, const char* what) { Q::check(ok, what); }
    static void shot(Stage& stage, const char* name)
    {
        if (qEnvironmentVariableIsSet("SN_TEST_SHOT")) {
            stage.grab().save(QStringLiteral("%1/%2.png").arg(qEnvironmentVariable("SN_TEST_SHOT"), QLatin1String(name)));
        }
    }
    static QQuickItem* find(Stage& stage, const char* name) { return Q::Stage::find(stage.app.root(), QLatin1String(name)); }
    static QString nameAt(Stage& stage, int side)
    {
        const int index = stage.app.shownOn(side);
        return index < 0 ? QString() : stage.app.tabs().value(index);
    }
    static QStringList names(Stage& stage, int side)
    {
        QStringList all;
        for (const QVariant& tab : stage.app.tabsOf(side)) {
            all += tab.toMap().value(QStringLiteral("name")).toString();
        }
        return all;
    }
    /// Of a pane, in the window
    static QRectF area(Stage& stage, int side)
    {
        const QQuickItem* room = find(stage, "canvases");
        const QRectF on = stage.app.m_panes[side]->area();
        return QRectF(room->mapToScene(on.topLeft()), on.size());
    }
    static QSizeF whole(Stage& stage) { return find(stage, "canvases")->size(); }  // some tablets make all windows as large as the screen
    /// Where one can write there: a page may be smaller than its pane
    static QPointF onPage(Stage& stage, int side)
    {
        const DocumentViewport* view = viewAt(stage, side);
        const QRectF page = view->pageRect(view->currentPageIndex());
        const QRectF seen = QRectF(view->documentToViewport(page.topLeft()), view->documentToViewport(page.bottomRight()))
                          & QRectF(0, 0, view->width(), view->height());
        return area(stage, side).topLeft() + seen.center();
    }
    static DocumentViewport* viewAt(Stage& stage, int side)
    {
        CanvasItem* canvas = stage.app.m_panes[side]->canvas();
        return canvas ? &canvas->viewport() : nullptr;
    }
    static void books(Stage& stage, const QTemporaryDir& folder, const QStringList& names)
    {
        for (const QString& name : names) {
            Shell::book(stage, folder, name);
        }
        Q::pump(200);
    }
    static void addPages(Stage& stage, int count)
    {
        while (stage.notebook()->pageCount() < count) {
            stage.view()->session()->appendPage();
        }
        Q::pump(100);
    }
    static void drag(Stage& stage, QPointF from, QPointF to, const std::function<void()>& before = {})
    {
        Q::mouse(stage, QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
        Q::mouse(stage, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 10; ++i) {
            Q::mouse(stage, QEvent::MouseMove, from + (to - from) * i / 10.0, Qt::NoButton, Qt::LeftButton);
            Q::pump(20);
        }
        if (before) {
            before();
        }
        Q::mouse(stage, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        Q::pump(300);
    }
    static void swipe(Stage& stage, QPointF from, QPointF to)
    {
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, from}});
        for (int i = 1; i <= 10; ++i) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, from + (to - from) * i / 10.0}});
            Q::pump(10);
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, to}});
        Q::pump(300);
    }
    static QPointF middle(const QRectF& on) { return on.center(); }
    static QPointF middle(const QQuickItem* item) { return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)); }

    static void speed(const QTemporaryDir& folder, int pages)
    {
        Settings::set(Option::sidebarOpen, true);
        Stage stage({1200, 900});
        AppWindow& app = stage.app;
        for (const QString& name : {QStringLiteral("Long"), QStringLiteral("Longer")}) {
            const QString path = folder.filePath(name + QStringLiteral(".snb"));
            const std::unique_ptr<Document> doc = Document::createNew(name);
            while (doc->pageCount() < pages) {
                doc->addPage();
            }
            doc->saveBundle(path);
            app.openNotebook(path);
            Q::pump(1000);
        }
        app.openBeside(1);
        Q::pump(1000);
        printf("%d pages\n", pages);
        // The first touch of the pen on the other side, and what comes right after it
        const auto change = [&](const char* what, int sides = 2) {
            QList<double> down, after;
            for (int i = 0; i < 12; ++i) {
                const QPointF at = onPage(stage, i % sides) + QPointF(i, i);
                QElapsedTimer time;
                time.start();
                Q::pen(stage, QEvent::TabletPress, at);
                down += double(time.nsecsElapsed()) / 1e6;
                double longest = 0;
                for (int k = 1; k <= 20; ++k) {
                    time.restart();
                    Q::pen(stage, QEvent::TabletMove, at + QPointF(k, k));
                    Q::pump(1);
                    longest = qMax(longest, double(time.nsecsElapsed()) / 1e6);
                }
                after += longest;
                Q::pen(stage, QEvent::TabletRelease, at + QPointF(20, 20));
                Q::pump(150);
            }
            std::sort(down.begin(), down.end());
            std::sort(after.begin(), after.end());
            printf("  %8.1f ms  %s: the pen comes down (worst %.1f); the longest step after it %.1f (worst %.1f)\n", down[6], what, down[11], after[6], after[11]);
        };
        change("the same side", 1);
        change("the other side");
        const auto smooth = [&](const char* what, const std::function<void(int)>& step) {
            constexpr int kMs = 2500;
            QQuickWindow* window = stage.content();
            int shown = 0;
            QList<double> gaps;
            QElapsedTimer time;
            time.start();
            const auto moving = std::make_unique<QObject>();
            QObject::connect(window, &QQuickWindow::frameSwapped, moving.get(), [&] {
                gaps += double(time.nsecsElapsed()) / 1e6;
                time.restart();
                step(++shown);
                QuickFrames::of(window)->request();
            }, Qt::QueuedConnection);
            QuickFrames::of(window)->request();
            Q::pump(kMs);
            std::sort(gaps.begin(), gaps.end(), std::greater<>());
            printf("  %8.1f fps  %s; longest %.1f ms, 5 %% longer than %.1f ms\n", shown * 1000.0 / kMs, what, gaps.value(0), gaps.value(gaps.size() / 20));
        };
        smooth("moving the border", [&](int i) { app.setShare(0.5 + 0.2 * std::sin(i / 20.0)); });
        app.setShare(0.5);
        smooth("moving both pages", [&](int i) {
            for (int side = 0; side < 2; ++side) {
                viewAt(stage, side)->setPanOffset(QPointF(viewAt(stage, side)->panOffset().x(), i * 12.0));
            }
        });
        app.mergePanes();
        app.openTwice(0);
        Q::pump(500);
        change("the same notebook");
        setvbuf(stdout, nullptr, _IONBF, 0);
    }

    static void sides(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("One"), QStringLiteral("Two"), QStringLiteral("Three")});
        AppWindow& app = stage.app;
        check(!app.isSplit() && app.canSplit() && area(stage, 0).width() == whole(stage).width(), "one pane has all of the room");
        app.setTab(0);
        app.setTab(1);
        app.run(QStringLiteral("view.split_right"));
        Q::pump(300);
        check(app.isSplit() && names(stage, 0) == QStringList({QStringLiteral("One"), QStringLiteral("Three")}) && names(stage, 1) == QStringList(QStringLiteral("Two")),
              "a tab goes to the other side");
        check(nameAt(stage, 0) == QLatin1String("One") && app.name() == QLatin1String("Two") && app.side() == 1, "it is in use, and beside it is the one before");
        check(!app.isStacked() && area(stage, 0).right() < area(stage, 1).left() && qAbs(area(stage, 0).width() - area(stage, 1).width()) < 2, "each has half");
        check(viewAt(stage, 0) && viewAt(stage, 0)->isVisible() && viewAt(stage, 1) && viewAt(stage, 1)->isVisible(), "both are seen");
        const DocumentViewport* left = viewAt(stage, 0);
        check(left->pageRect(0).width() * left->zoomLevel() <= left->width() + 1, "a page still fits");
        check(left->documentToViewport(left->pageRect(0).topLeft()).y() >= left->coveredAtTop() - 2 && left->coveredAtTop() > 0, "and begins below the tray");
        app.run(QStringLiteral("view.focus_left_pane"));
        Q::pump(100);
        check(app.side() == 0 && app.name() == QLatin1String("One") && app.state().view() == viewAt(stage, 0), "the other one is in use");
        app.run(QStringLiteral("navigation.next_tab"));
        Q::pump(200);
        check(nameAt(stage, 0) == QLatin1String("Three") && nameAt(stage, 1) == QLatin1String("Two"), "Next goes through the tabs of this side");
        app.newNotebook(false);
        Q::pump(300);
        check(names(stage, 0).size() == 3 && app.side() == 0 && app.isSplit(), "a new one opens on this side");
        app.openNotebook(folder.filePath(QStringLiteral("Two.snb")));
        Q::pump(200);
        check(app.side() == 1 && app.tabs().size() == 4, "one that is open there is not opened again");
        app.turnPanes();
        Q::pump(200);
        check(app.isStacked() && area(stage, 0).bottom() < area(stage, 1).top() && area(stage, 1).width() == whole(stage).width(), "on top of each other");
        app.run(QStringLiteral("view.merge_panes"));
        Q::pump(300);
        check(!app.isSplit() && app.tabs().size() == 4 && app.name() == QLatin1String("Two") && names(stage, 0).size() == 4 && area(stage, 0).height() > 700, "all in one again");
        // From the menu of a tab
        stage.click(find(stage, qPrintable(QStringLiteral("tab%1").arg(app.tab()))));
        check(app.panel() == QLatin1String("tab") && stage.click("tabMenu", "entry0"), "a tab has a menu");
        Q::pump(300);
        check(app.isSplit() && names(stage, 1) == QStringList(QStringLiteral("Two")), "which opens it beside");
        app.closeTab(app.tab());
        Q::pump(300);
        check(!app.isSplit() && app.tabs().size() == 3 && app.side() == 0 && area(stage, 0).width() == whole(stage).width(), "with its last tab, a side is gone");
    }

    static void input(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("Left"), QStringLiteral("Right")});
        AppWindow& app = stage.app;
        addPages(stage, 6);
        app.openBeside(1);
        Q::pump(300);
        app.setSide(0);
        Document* const one = app.documents().documentAt(0);
        Document* const two = app.documents().documentAt(1);
        const auto count = [](Document* in) { return Q::strokes(*in); };
        tools(stage)->pick(QStringLiteral("marker"));
        const QPointF there = onPage(stage, 1);
        const qsizetype before = count(two);
        const auto shown = [&] { return stage.app.m_panes[1]->canvas()->shownPan(); };  // also while it glides
        const QPointF pan = shown();
        swipe(stage, there, there - QPointF(0, 200));
        check(shown().y() > pan.y() + 50 && app.side() == 0, "a finger moves the page over there, and this side stays in use");
        stage.write(there, there + QPointF(80, 20));
        check(app.side() == 1 && count(two) == before + 1 && count(one) == 1, "the pen writes there at once");
        check(tools(stage)->tool() == QLatin1String("marker"), "with what is in the tray");
        const VectorStroke& last = two->page(viewAt(stage, 1)->currentPageIndex())->activeLayer()->strokes().last();
        check(last.color.alpha() < 255, "which is a marker");
        const QPointF here = onPage(stage, 0);
        stage.write(here, here + QPointF(80, 20));
        check(app.side() == 0 && count(one) == 2, "and here again");
        Q::touch(stage, there);
        check(app.side() == 1, "a tap takes the other side into use");
        // Writing goes on while a finger moves the other one
        Q::pen(stage, QEvent::TabletPress, here);
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, there}});
        const QPointF from = shown();
        for (int i = 1; i <= 20; ++i) {
            Q::pen(stage, QEvent::TabletMove, here + QPointF(6 * i, 40));
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, there + QPointF(0, 10 * i)}});
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, there + QPointF(0, 200)}});
        Q::pen(stage, QEvent::TabletRelease, here + QPointF(120, 40));
        Q::pump(200);
        check(count(one) == 3 && app.side() == 0, "one side is written on");
        check(shown() != from, "while the other one moves");
        app.run(QStringLiteral("edit.undo"));
        check(count(one) == 2 && count(two) == before + 1, "undo is for the side in use");
    }

    static void border(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("Wide"), QStringLiteral("Narrow")});
        AppWindow& app = stage.app;
        app.openBeside(1);
        Q::pump(300);
        QQuickItem* line = find(stage, "border");
        const qreal was = area(stage, 0).width();
        drag(stage, middle(line), middle(line) + QPointF(150, 30));
        check(qAbs(area(stage, 0).width() - was - 150) < 4, "the border goes where the mouse is");
        check(viewAt(stage, 0)->width() == int(area(stage, 0).width()) && viewAt(stage, 1)->width() == int(area(stage, 1).width()), "and the pages with it");
        QQuickItem* grip = find(stage, "borderGrip");
        check(grip->width() >= 56 && grip->height() >= 136, "a finger can grab beside the visible line");
        swipe(stage, middle(grip) + QPointF(18, 0), middle(grip) + QPointF(-132, 0));
        check(qAbs(area(stage, 0).width() - was) < 8, "which takes it beside the line, too");
        swipe(stage, middle(grip), QPointF(1190, 400));
        check(area(stage, 1).width() >= 279 && app.isSplit(), "no side gets too small");
        app.setShare(0.5);
        Q::pump(100);
        const qsizetype before = Q::strokes(*app.documents().documentAt(0));
        DocumentViewport* const view = viewAt(stage, 0);
        view->setZoomLevel(1.3 * view->width() / view->pageRect(0).width());  // the page reaches it
        view->setPanOffset({0, 0});
        Q::pump(100);
        const QPointF beside(area(stage, 0).right() - 8, onPage(stage, 0).y());
        stage.write(beside - QPointF(60, 0), beside);
        check(Q::strokes(*app.documents().documentAt(0)) == before + 1, "the pen writes up to the border");
        // Its cursor doesn't stay (#376)
        Q::mouse(stage, QEvent::MouseMove, middle(line), Qt::NoButton, Qt::NoButton);
        Q::pump(50);
        const auto cursor = [&] { return stage.content()->cursor().shape(); };
        check(cursor() == Qt::SplitHCursor, "a cursor of its own");
        Q::mouse(stage, QEvent::MouseMove, middle(area(stage, 1)), Qt::NoButton, Qt::NoButton);
        Q::pump(50);
        check(cursor() != Qt::SplitHCursor, "that is gone beside it");
        drag(stage, middle(line), middle(line) + QPointF(60, 0));
        Q::mouse(stage, QEvent::MouseMove, middle(area(stage, 0)), Qt::NoButton, Qt::NoButton);
        Q::pump(50);
        check(cursor() != Qt::SplitHCursor, "also after it was moved");
        app.turnPanes();
        app.setShare(0.5);
        Q::pump(300);
        line = find(stage, "border");
        const qreal high = area(stage, 0).height();
        drag(stage, middle(line), middle(line) + QPointF(0, -80), [&] {
            check(find(stage, "splitRatio") != nullptr, "the split ratio is shown while dragging");
        });
        check(qAbs(area(stage, 0).height() - high + 80) < 4, "up and down as well");
        check(!find(stage, "splitRatio"), "the ratio doesn't cover the page afterwards");
        Q::click(stage, middle(line));
        Q::click(stage, middle(line));
        Q::pump(200);
        check(qAbs(app.share() - 0.5) < 0.01 || !stage.ok, "a double click halves it");
    }

    static void lockedPanes(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("Locked")});
        AppWindow& app = stage.app;
        auto* first = viewAt(stage, 0);
        first->zoomToWidth();
        first->setZoomLocked(true);
        first->setCenterLocked(true);
        const qreal scale = first->zoomLevel();
        app.openTwice(0);
        Q::pump(400);
        auto* second = viewAt(stage, 1);
        check(second && second->zoomLocked() && second->centerLocked(), "a second view inherits the locks");
        if (!second) return;
        app.setShare(0.4);
        Q::pump(250);
        for (auto* view : {first, second}) {
            const qreal x = view->documentToViewport(view->pageRect(0).center()).x();
            check(qAbs(x - view->width() / 2.0) < 1 && qFuzzyCompare(view->zoomLevel(), scale),
                  "centred in its own pane at the original scale");
        }
        second->setZoomLocked(false);
        second->setCenterLocked(false);
        second->zoomOut();
        check(first->zoomLocked() && first->centerLocked() && qFuzzyCompare(first->zoomLevel(), scale)
                  && second->zoomLevel() < scale, "unlocking the other pane is independent");
    }

    static void dragTabs(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")});
        AppWindow& app = stage.app;
        const auto tab = [&](int number) { return middle(find(stage, qPrintable(QStringLiteral("tab%1").arg(number)))) - QPointF(20, 0); };
        const QRectF all = area(stage, 0);
        const auto seen = [&] { const QQuickItem* mark = find(stage, "dropMark"); return mark && mark->isVisible() ? mark->mapRectToScene(QRectF(0, 0, mark->width(), mark->height())) : QRectF(); };
        QRectF mark;
        drag(stage, tab(1), QPointF(all.right() - 100, all.center().y()), [&] { mark = seen(); });
        check(qAbs(mark.left() - all.center().x()) < 3 && qAbs(mark.right() - all.right()) < 3, "it shows where a tab would go");
        check(app.isSplit() && !app.isStacked() && names(stage, 1) == QStringList(QStringLiteral("B")) && nameAt(stage, 0) == QLatin1String("C"), "to the right edge");
        drag(stage, tab(1), middle(area(stage, 1)));
        check(names(stage, 1) == QStringList({QStringLiteral("B"), QStringLiteral("C")}) && app.name() == QLatin1String("C"), "over the other side");
        app.mergePanes();
        Q::pump(300);
        const int b = int(app.tabs().indexOf(QStringLiteral("B")));
        drag(stage, tab(b), QPointF(all.left() + 60, all.center().y()));
        check(names(stage, 0) == QStringList(QStringLiteral("B")) && names(stage, 1).size() == 2 && app.name() == QLatin1String("B"), "to the left edge");
        app.mergePanes();
        Q::pump(300);
        drag(stage, tab(0), QPointF(all.center().x(), all.bottom() - 40));
        check(app.isSplit() && app.isStacked() && names(stage, 1).size() == 1, "to the lower edge");
        app.mergePanes();
        app.turnPanes();
        Q::pump(300);
        const QStringList before = app.tabs();
        drag(stage, tab(0), tab(2) + QPointF(60, 0));
        check(app.tabs() == QStringList({before[1], before[2], before[0]}) && !app.isSplit(), "within the row: another order");
        drag(stage, tab(0), middle(all));
        check(!app.isSplit() && app.tabs().size() == 3, "in the middle nothing happens");
        // Held by a finger: a menu. Held and moved sideways: another order
        const int used = app.tab();
        Q::touch(stage, tab(1), 1000);
        Q::pump(200);
        check(app.panel() == QLatin1String("tab") && app.tab() == used, "a tab that is held has a menu");
        app.setPanel(QString());
        Q::pump(200);
        const QStringList order = app.tabs();
        const QPointF held = tab(0);
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, held}});
        Q::pump(1000);
        for (int i = 1; i <= 10; ++i) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, held + (tab(2) + QPointF(60, 0) - held) * i / 10.0}});
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, tab(2) + QPointF(60, 0)}});
        Q::pump(300);
        check(app.tabs() == QStringList({order[1], order[2], order[0]}) && app.panel().isEmpty(), "held and moved, it goes elsewhere");
        // A finger pulls it down
        const QPointF from = tab(1);
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, from}});
        const QPointF to(all.right() - 80, all.center().y());
        for (const QPointF& on : {from + QPointF(0, 30), from + QPointF(0, 60)}) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, on}});
        }
        for (int i = 1; i <= 10; ++i) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, from + QPointF(0, 60) + (to - from - QPointF(0, 60)) * i / 10.0}});
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, to}});
        Q::pump(300);
        check(app.isSplit() && names(stage, 1).size() == 1, "with a finger, too");
        for (int i = 0; i < 3 && app.tabs().size() > 1; ++i) {
            app.closeTab(0);
            Q::pump(200);
        }
        drag(stage, tab(0), QPointF(all.right() - 60, all.center().y()));
        check(app.tabs().size() == 2 && app.isSplit() && app.documents().documentCount() == 1, "the only one is opened a second time");
    }

    static void mobileTabs(const QTemporaryDir& folder)
    {
        Stage stage({400, 800});
        books(stage, folder, {QStringLiteral("Ink"), QStringLiteral("Paper"), QStringLiteral("Pencil")});
        AppWindow& app = stage.app;
        const auto firstGrip = [&]() -> QQuickItem* {
            stage.click("name");
            Q::pump(300);
            return stage.in("tabs", "tabGrip0");
        };
        QQuickItem* handle = firstGrip();
        QQuickItem* last = stage.in("tabs", "entry2");
        check(handle && last, "the phone menu has tab grips");
        if (!handle || !last) return;
        swipe(stage, middle(handle), middle(last) + QPointF(0, 10));
        check(app.tabs() == QStringList({QStringLiteral("Paper"), QStringLiteral("Pencil"), QStringLiteral("Ink")})
                  && app.name() == QLatin1String("Pencil") && app.panel().isEmpty(), "a grip reorders without switching notebooks");
        handle = firstGrip();
        check(handle != nullptr, "a grip is available again");
        if (!handle) return;
        swipe(stage, middle(handle), QPointF(340, 650));
        check(app.isSplit() && app.isStacked() && nameAt(stage, 1) == QLatin1String("Paper"), "dragging out of the menu opens a second pane");
        if (!app.isSplit()) return;
        QQuickItem* grip = find(stage, "borderGrip");
        check(grip && grip->width() >= 136 && grip->height() >= 56, "the horizontal handle has a wide hit area");
        if (!grip) return;
        const QPointF start = middle(grip) + QPointF(55, 22);
        swipe(stage, start, start + QPointF(0, -75));
        check(app.share() < 0.45, "a touch near the edge of the handle moves the divider");
        app.mergePanes();
        Q::pump(200);
        app.dropAt(0, QStringLiteral("left"));
        check(!app.isSplit(), "an edge no longer available after rotation is ignored");
    }

    static void longRow(const QTemporaryDir& folder)
    {
        Stage stage({1000, 800});
        QStringList order;
        for (int i = 0; i < 20; ++i) {
            order.append(QStringLiteral("A long notebook name for the narrow menu %1").arg(i));
        }
        books(stage, folder, order);
        AppWindow& app = stage.app;
        app.setTab(0);
        Q::pump(500);
        const QQuickItem* row = find(stage, "tabs");
        const QQuickItem* second = find(stage, "tab1");
        check(row && second, "a strip with more tabs than fit");
        if (!row || !second) return;
        const QPointF end = row->mapToScene(QPointF(row->width() - 3, row->height() / 2));
        drag(stage, middle(second), end, [&] { Q::pump(3500); });
        order.move(1, order.size() - 1);
        check(app.tabs() == order && app.tab() == 0, "dragging past the visible tabs keeps the grabbed tab alive");
        Shell::size(stage, {400, 800});
        stage.click("name");
        Q::pump(300);
        QQuickItem* handle = stage.in("tabs", "tabGrip0");
        check(handle != nullptr, "the long menu can be dragged");
        if (!handle) return;
        swipe(stage, middle(handle), QPointF(200, 749));
        check(app.isSplit() && app.isStacked(), "the bottom edge stays reachable below a full menu");
    }

    static void restoreLayout(const QTemporaryDir& folder)
    {
        Settings::set(Option::restoreTabs, true);
        Settings::remove(Option::restoreLayout);
        Settings::remove(Option::openingTabs);
        Settings::remove(Option::lastOpenTabs);
        {
            Stage stage({1200, 800});
            books(stage, folder, {QStringLiteral("Journal"), QStringLiteral("Notes"), QStringLiteral("Ideas")});
            AppWindow& app = stage.app;
            app.moveTab(0, 0);
            app.dropAt(1, QStringLiteral("bottom"));
            app.setShare(0.41);
            app.setTabsHidden(true);
            check(!Settings::has(Option::lastTabsHidden), "remembering visibility is opt-in");
            Settings::setValue(QStringLiteral("ui/restoreLayout"), true);
            if (app.canFillScreen()) app.run(QStringLiteral("view.fullscreen"));
            Q::pump(300);
            app.saveNow();
            check(Settings::get(Option::lastTabsHidden) && app.between() == 0, "both rows are hidden and this is saved");
            check(!app.canFillScreen() || Settings::get(Option::lastFullScreen), "full screen is saved too");
        }
        {
            Stage stage({1200, 800});
            AppWindow& app = stage.app;
            QElapsedTimer time;
            time.start();
            app.restoreTabs();
            printf("  restore layout, synchronous part: %.1f ms\n", time.nsecsElapsed() / 1e6);
            Q::pump(600);
            check(app.tabsHidden() && (!app.canFillScreen() || app.fillsScreen()), "full screen and the hidden tab bars are back");
            check(app.isSplit() && app.isStacked() && qAbs(app.share() - 0.41) < 0.01 && app.side() == 1
                      && names(stage, 0) == QStringList({QStringLiteral("Notes"), QStringLiteral("Journal")})
                      && nameAt(stage, 1) == QLatin1String("Ideas"), "the order, active side, split and share are back");
            check(stage.click("showTabs") && !app.tabsHidden() && app.between() > 0, "a visible button brings both rows back");
            app.setTabsHidden(true);
            Settings::set(Option::restoreLayout, false);
            app.saveNow();
            check(!Settings::has(Option::lastTabsHidden) && !Settings::has(Option::lastFullScreen), "turning it off forgets both preferences");
        }
        {
            Stage stage({1200, 800});
            stage.app.restoreTabs();
            Q::pump(300);
            check(!stage.app.tabsHidden() && (!stage.app.canFillScreen() || !stage.app.fillsScreen()) && stage.app.isSplit(),
                  "the original tab restore option still works independently");
        }
        Settings::remove(Option::lastOpenTabs);
        Settings::remove(Option::lastPanes);
        Settings::remove(Option::openingTabs);
        Settings::set(Option::restoreTabs, false);
    }

    /// Dark dots on that side
    static int darkIn(Stage& stage, int side)
    {
        const QImage all = stage.grab();
        const qreal dpr = all.devicePixelRatio();
        const QRectF on = area(stage, side);
        const QImage part = all.copy(QRectF(on.topLeft() * dpr, on.size() * dpr).toRect());
        int dark = 0;
        const int across = qRound(40 * dpr), down = qRound(60 * dpr);  // the bars at the edges
        for (int y = down; y < part.height() - down; ++y) {
            for (int x = across; x < part.width() - across; ++x) {
                // The phone layout can select a red favourite. Count dark ink of any hue.
                dark += qGray(part.pixel(x, y)) < 150 ? 1 : 0;
            }
        }
        return dark;
    }

    /// A sheet with its answers on one side, and without them on the other
    static void layersApart(const QTemporaryDir& folder)
    {
        Settings::set(Option::restoreTabs, true);
        for (const bool canvas : {false, true}) {
            Settings::remove(Option::lastOpenTabs);
            const QString path = folder.filePath(canvas ? QStringLiteral("Board.snb") : QStringLiteral("Sheet.snb"));
            {
                const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("Sheet"), canvas ? Document::Mode::Edgeless : Document::Mode::Paged);
                check(doc->saveBundle(path), "a notebook");
            }
            const auto answers = [&](Stage& stage) {
                const Document* const book = stage.notebook();
                return canvas ? book->edgelessLayers()[1].visible : book->page(0)->layer(1)->visible;
            };
            {
                Stage stage({1200, 800});
                AppWindow& app = stage.app;
                app.openNotebook(path);
                Q::pump(400);
                LayersModel& layers = *app.findChild<LayersModel*>();
                app.run(QStringLiteral("layer.new"));
                app.run(QStringLiteral("layer.select_top"));
                check(!layers.isOwnShown() && layers.count() == 2 && layers.now() == 0, "a second layer for the answers");
                viewAt(stage, 0)->setZoomLevel(0.8);
                viewAt(stage, 0)->setPanOffset(viewAt(stage, 0)->panOffset() + QPointF(7, 30));
                app.openTwice(0);
                Q::pump(400);
                tools(stage)->pick(QStringLiteral("pen"));
                app.setSide(0);
                layers.choose(0);
                const auto at = [&](int side) {
                    return canvas ? middle(area(stage, side)) : onPage(stage, side);
                };
                const int none = darkIn(stage, 0);
                stage.write(at(0) - QPointF(60, 0), at(0) + QPointF(60, 40));
                Q::pump(300);
                const int with = darkIn(stage, 0);
                check((viewAt(stage, 0)->panOffset() - viewAt(stage, 1)->panOffset()).manhattanLength() < 2.0
                          && qAbs(viewAt(stage, 0)->zoomLevel() - viewAt(stage, 1)->zoomLevel()) < 0.001, "both begin at the same place, as large");
                check(canvas || qAbs(viewAt(stage, 1)->documentToViewport(viewAt(stage, 1)->pageRect(0).center()).x() - area(stage, 1).width() / 2) < 2.0, "with the page in the middle");
                shot(stage, canvas ? "answers-canvas" : "answers");
                check(with > none + 40 && darkIn(stage, 1) > none + 40, "an answer is seen on both sides");
                printf("       (%d dark dots, then %d and %d)\n", none, with, darkIn(stage, 1));
                app.saveNow();
                const bool before = app.documents().hasUnsavedChanges(stage.notebook());
                app.setSide(1);
                layers.choose(0);
                check(layers.isOwnShown(), "the list says that it is for this side");
                layers.toggleShown(0);
                Q::pump(300);
                check(darkIn(stage, 1) < none + 20 && qAbs(darkIn(stage, 0) - with) < 10, "hidden on one side, it is still seen on the other");
                check(!layers.data(layers.index(0), LayersModel::ShownRole).toBool() && layers.now() == 1, "that side doesn't write on it any more");
                check(answers(stage) && app.documents().hasUnsavedChanges(stage.notebook()) == before, "the notebook itself is not changed");
                app.setSide(0);
                check(layers.data(layers.index(0), LayersModel::ShownRole).toBool() && layers.now() == 0, "the first side writes on it as before");
                stage.write(at(0) + QPointF(-60, 60), at(0) + QPointF(60, 90));
                Q::pump(300);
                check(darkIn(stage, 0) > with + 30 && darkIn(stage, 1) < none + 20, "another answer isn't seen there either");
                app.setSide(1);
                stage.write(at(1) + QPointF(-60, -60), at(1) + QPointF(60, -40));
                Q::pump(300);
                check(darkIn(stage, 1) > none + 30, "but what is written there on the other layer");
                app.saveNow();
            }
            {
                Stage stage({1200, 800});
                AppWindow& app = stage.app;
                app.restoreTabs();
                Q::pump(900);
                check(app.isSplit() && viewAt(stage, 0) && viewAt(stage, 1) && viewAt(stage, 0)->layersShown().isEmpty() && viewAt(stage, 1)->layersShown().size() == 1,
                      "after a restart it is hidden there again");
                check(answers(stage), "and still not in the notebook");
                LayersModel& layers = *app.findChild<LayersModel*>();
                check(layers.isOwnShown(), "and the list says that it is for one side");
                app.closeTab(0);
                Q::pump(400);
                viewAt(stage, 0)->setZoomLevel(0.7);  // or what was written may be out of sight
                viewAt(stage, 0)->setPanOffset(canvas ? viewAt(stage, 0)->panOffset() : QPointF(-100, -120));
                Q::pump(300);
                check(!layers.isOwnShown(), "the list doesn't say so any more");
                const int all = darkIn(stage, 0);
                app.findChild<LayersModel*>()->toggleShown(0);
                Q::pump(300);
                check(!app.isSplit() && viewAt(stage, 0)->layersShown().isEmpty() && all > darkIn(stage, 0) + 30, "alone, a view shows what the notebook says");
                check(!answers(stage), "and hiding is for the notebook again");
            }
        }
        Settings::set(Option::restoreTabs, false);
        Settings::remove(Option::lastOpenTabs);
        Settings::remove(Option::lastPanes);
    }

    /// Ten pages of problems: hidden once, the answers are hidden on all of them
    static void layersOnPages(const QTemporaryDir& folder)
    {
        Settings::set(Option::restoreTabs, true);
        Settings::remove(Option::lastOpenTabs);
        const QString answers = QStringLiteral("The answers = 100 %");
        const QString path = folder.filePath(QStringLiteral("Problems.snb"));
        {
            const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("Problems"));
            while (doc->pageCount() < 10) {
                doc->addPage();
            }
            for (int i = 0; i < 10; ++i) {
                Page* const on = doc->page(i);
                if (i != 7) {
                    on->addLayer(answers);  // and it is the one in use
                }
                if (i == 8) {
                    on->layer(1)->visible = false;
                }
            }
            check(doc->saveBundle(path), "a notebook with answers on nearly all pages");
        }
        const auto active = [](Stage& stage, int page) { return stage.notebook()->page(page)->activeLayerIndex; };
        const auto shows = [](Stage& stage, int side, int page) {
            const DocumentViewport& view = *viewAt(stage, side);
            return view.showsLayer(*view.document()->page(page)->layer(view.document()->page(page)->layerCount() - 1));
        };
        const auto turn = [](Stage& stage, int side, int page) {
            viewAt(stage, side)->scrollToPage(page);
            Q::pump(300);
        };
        {
            Stage stage({1200, 800});
            AppWindow& app = stage.app;
            app.openNotebook(path);
            Q::pump(400);
            app.openTwice(0);
            Q::pump(400);
            LayersModel& layers = *app.findChild<LayersModel*>();
            tools(stage)->pick(QStringLiteral("pen"));
            app.setSide(1);
            turn(stage, 1, 0);
            check(layers.count() == 2 && layers.now() == 0, "the answers are written on");
            layers.toggleShown(0);
            Q::pump(300);
            check(!shows(stage, 1, 0) && !shows(stage, 1, 3) && !shows(stage, 1, 9), "hidden on one page, they are hidden on all of that side");
            check(shows(stage, 0, 0) && shows(stage, 0, 3) && !shows(stage, 0, 8), "the other side shows what the notebook says");
            check(shows(stage, 1, 7), "a page without answers is seen as before");
            turn(stage, 1, 4);
            check(viewAt(stage, 1)->currentPageIndex() == 4, "another page");
            check(!layers.data(layers.index(0), LayersModel::ShownRole).toBool() && layers.now() == 1, "there one doesn't write on the hidden ones either");
            const QPointF at = onPage(stage, 1);
            const int page = viewAt(stage, 1)->currentPageIndex();
            stage.write(at - QPointF(40, 0), at + QPointF(40, 30));
            Q::pump(300);
            check(stage.notebook()->page(page)->layer(0)->strokes().size() == 1 && stage.notebook()->page(page)->layer(1)->isEmpty(), "what is written is on the one that is seen");
            layers.choose(0);
            check(layers.now() == 0, "a hidden one can be chosen, to give it another name");
            stage.write(at + QPointF(-40, 40), at + QPointF(40, 60));
            Q::pump(300);
            check(stage.notebook()->page(page)->layer(0)->strokes().size() == 2 && layers.now() == 1, "but the pen doesn't write on it");
            const int before = layers.count();
            app.setSide(0);
            turn(stage, 0, 4);
            check(active(stage, 4) == 1 && layers.now() == 0, "the other side still writes on the answers");
            // A layer that is made on the side with answers, and one on the side without
            turn(stage, 0, 7);
            layers.add();
            stage.notebook()->page(7)->layer(1)->name = answers;
            check(shows(stage, 0, 7) && !shows(stage, 1, 7), "answers that come later are hidden there, too");
            app.setSide(1);
            turn(stage, 1, 2);
            QHash<QString, bool> shown = viewAt(stage, 1)->layersShown();
            shown.insert(QStringLiteral("Layer 3"), false);
            viewAt(stage, 1)->setLayersShown(shown);
            layers.add();
            check(layers.count() == before + 1 && layers.now() == 0 && layers.data(layers.index(0), LayersModel::ShownRole).toBool()
                      && layers.names().first() == QLatin1String("Layer 4"), "a new layer is seen where it is made");
            // Another name on one page
            stage.notebook()->page(2)->layer(1)->name = QStringLiteral("Solution");
            emit layers.renamed(answers, QStringLiteral("Solution"));
            check(!viewAt(stage, 1)->showsLayer(*stage.notebook()->page(2)->layer(1)) && viewAt(stage, 0)->showsLayer(*stage.notebook()->page(2)->layer(1))
                      && !shows(stage, 1, 0), "with another name they stay hidden");
            app.saveNow();
        }
        {
            Stage stage({1200, 800});
            AppWindow& app = stage.app;
            app.restoreTabs();
            Q::pump(900);
            check(app.isSplit() && !shows(stage, 1, 0) && !shows(stage, 1, 9) && shows(stage, 0, 0) && viewAt(stage, 1)->layersShown().contains(answers),
                  "after a restart they are hidden there again");
            check(stage.notebook()->page(0)->layer(1)->visible && !stage.notebook()->page(8)->layer(1)->visible, "the notebook says what it did");
            app.setSide(1);
            turn(stage, 1, 0);
            LayersModel& layers = *app.findChild<LayersModel*>();
            layers.toggleShown(0);
            check(shows(stage, 1, 0) && shows(stage, 1, 3) && shows(stage, 1, 8), "and shown again on all pages with one tap");
        }
        Settings::set(Option::restoreTabs, false);
        Settings::remove(Option::lastOpenTabs);
        Settings::remove(Option::lastPanes);
    }

    static void twice(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("Same")});
        AppWindow& app = stage.app;
        addPages(stage, 8);
        Document* const book = stage.notebook();
        app.run(QStringLiteral("view.split_right"));
        Q::pump(400);
        DocumentViewport* const left = viewAt(stage, 0);
        DocumentViewport* const right = viewAt(stage, 1);
        check(app.isSplit() && left && right && left != right && left->document() == book && right->document() == book, "a notebook in both panes");
        check(app.tabs() == QStringList({QStringLiteral("Same"), QStringLiteral("Same")}) && app.documents().documentCount() == 1, "loaded once");
        right->scrollToPage(5);
        Q::pump(300);
        check(left->visiblePages().contains(0) && right->visiblePages().contains(5) && !left->visiblePages().contains(5), "each at its own place");
        left->setZoomLevel(0.5);
        check(qAbs(right->zoomLevel() - 0.5) > 0.01, "and with its own zoom");
        left->setZoomLevel(1.2);  // or the line is too thin to be counted on some screens
        left->scrollToPage(5);
        Q::pump(200);
        // What is written here is seen there
        const auto ink = [&](int side) { return darkIn(stage, side); };
        tools(stage)->pick(QStringLiteral("pen"));
        app.setSide(1);
        const int before = ink(0);
        const QRectF page = right->pageRect(5);
        const QPointF at = area(stage, 1).topLeft() + right->documentToViewport(page.topLeft() + QPointF(200, 150));
        stage.write(at, at + QPointF(120, 60));
        Q::pump(200);
        check(app.side() == 1 && ink(0) > before + 20, "what is written on one side is seen on the other");
        // Pages that come above don't move what one reads
        const auto top = [](DocumentViewport* view) { return view->documentToViewport(view->pageRect(view->currentPageIndex()).topLeft()); };
        const QString reads = book->pageUuidAt(left->currentPageIndex());
        const QPointF stood = top(left);
        left->session();
        right->scrollToPage(1);
        Q::pump(200);
        right->session()->insertPage(1);
        right->session()->insertPage(1);
        Q::pump(300);
        check(book->pageUuidAt(left->currentPageIndex()) == reads && (top(left) - stood).manhattanLength() < 1.5, "pages added above on one side don't move the other");
        // Undo goes to the change on the side in use, the other one stays
        const QPointF leftAt = left->panOffset();
        app.run(QStringLiteral("edit.undo"));
        app.run(QStringLiteral("edit.undo"));
        app.run(QStringLiteral("edit.undo"));
        Q::pump(300);
        check(Q::strokes(*book) == 1 && book->pageCount() == 8, "undone in the order it was done");
        check(right->currentPageIndex() >= 4 && right->currentPageIndex() <= 6, "the side in use goes there");
        check((left->panOffset() - leftAt).manhattanLength() < left->pageRect(0).height() * 3 && book->pageUuidAt(left->currentPageIndex()) == reads, "the other one stays");
        app.setSide(0);
        check(app.canRedo(), "the steps belong to the notebook");
        app.run(QStringLiteral("edit.redo"));
        Q::pump(100);
        check(Q::strokes(*book) == 2, "and can be done again on the other side");
        // So is the layer that is written on
        const auto layer = [&](int side) { app.setSide(side); return book->page(right->currentPageIndex())->activeLayerIndex; };
        app.setSide(1);
        right->scrollToPage(5);
        left->scrollToPage(5);
        Q::pump(200);
        app.run(QStringLiteral("layer.new"));
        app.run(QStringLiteral("layer.select_top"));
        check(layer(1) == 1, "a second layer is in use");
        app.setSide(0);
        app.run(QStringLiteral("layer.select_bottom"));
        check(layer(0) == 0 && layer(1) == 1 && layer(0) == 0, "on one side only");
        // Selections are each side's own
        tools(stage)->pick(QStringLiteral("lasso"));
        check(!right->hasLassoSelection() && !left->hasLassoSelection(), "nothing is selected");
        // One goes, the other doesn't notice
        const QPointF stays = left->panOffset();
        app.closeTab(1);
        Q::pump(300);
        check(!app.isSplit() && app.documents().documentCount() == 1 && stage.notebook() == book && viewAt(stage, 0) == left, "one is closed, and the notebook stays");
        check(left->visiblePages().contains(5) || (left->panOffset() - stays).manhattanLength() < 400, "at its place");
        check(app.canUndo() && !app.talk().isOpen(), "with its steps, and without a question");
        app.openTwice(0);
        Q::pump(300);
        app.closeTab(0);
        Q::pump(300);
        check(!app.isSplit() && stage.notebook() == book && app.documents().documentCount() == 1, "also if it is the first one that goes");
        tools(stage)->pick(QStringLiteral("pen"));
        const int soFar = Q::strokes(*book);
        stage.write(onPage(stage, 0), onPage(stage, 0) + QPointF(40, 40));
        check(soFar == 2 && Q::strokes(*book) == 3, "it can still be written on");
        app.closeTab(0);
        Q::pump(300);
        check(app.documents().documentCount() == 0 && app.page() == QLatin1String("launcher"), "with the last one it is closed");
        app.openNotebook(folder.filePath(QStringLiteral("Same.snb")));
        Q::pump(300);
        check(stage.notebook() && Q::strokes(*stage.notebook()) == 3, "and saved");
        app.openTwice(0);
        Q::pump(300);
        app.mergePanes();
        Q::pump(200);
        check(!app.isSplit() && app.tabs().size() == 1 && stage.notebook() && Q::strokes(*stage.notebook()) == 3 && stage.view()->isVisible(), "on one side only it has one tab again");
        // A canvas without edges
        app.newNotebook(true);
        Q::pump(300);
        tools(stage)->pick(QStringLiteral("pen"));
        stage.write({500, 400}, {600, 450});
        app.openTwice(app.tab());
        Q::pump(400);
        check(viewAt(stage, 0) && viewAt(stage, 1) && viewAt(stage, 0)->document() != nullptr, "two");
        DocumentViewport* const other = viewAt(stage, 1);
        other->setPanOffset(other->panOffset() + QPointF(5000, 0));
        Q::pump(400);
        stage.write(onPage(stage, 1), onPage(stage, 1) + QPointF(60, 20));
        qsizetype strokes = 0;
        for (const auto& tile : stage.notebook()->allLoadedTileCoords()) {
            strokes += stage.notebook()->getTile(tile.first, tile.second)->activeLayer()->strokes().size();
        }
        check(strokes >= 2, "far apart on one canvas");
    }

    static void closing(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("Stay"), QStringLiteral("Go")});
        AppWindow& app = stage.app;
        app.openBeside(1);
        app.openTwice(0);
        Q::pump(300);
        check(names(stage, 1).size() == 2 && names(stage, 0).size() == 1 && app.documents().documentCount() == 2, "one notebook on both sides, another behind it");
        // From the launcher: moved, and deleted
        app.showLauncher();
        Q::pump(400);
        bool closed = false;
        app.closeTabs({folder.filePath(QStringLiteral("Stay.snb"))}, [&] { closed = true; });
        Q::pump(300);
        check(closed && app.tabs() == QStringList(QStringLiteral("Go")) && app.documents().documentCount() == 1 && !app.isSplit(), "closed on both sides");
        app.showNotebook();
        Q::pump(300);
        check(stage.notebook() && stage.notebook()->displayName() == QLatin1String("Go"), "the other one is there");
        app.openTwice(0);
        Q::pump(300);
        const QString path = folder.filePath(QStringLiteral("Go.snb"));
        bool parked = false;
        app.parkTabs({path}, [&] { parked = true; }, [] {});
        Q::pump(400);
        check(parked && app.documents().documentCount() == 0 && app.tabs().size() == 2, "both can be only names");
        app.showNotebook();
        Q::pump(500);
        check(app.isSplit() && app.documents().documentCount() == 1 && viewAt(stage, 0) && viewAt(stage, 1), "and come back");
        stage.write(onPage(stage, 0), onPage(stage, 0) + QPointF(50, 50));
        bool all = false;
        app.closeAll([&] { all = true; });
        Q::pump(300);
        check(all && app.documents().documentCount() == 0 && app.tabs().isEmpty(), "all are closed");
        app.openNotebook(path);
        Q::pump(300);
        check(stage.notebook() && Q::strokes(*stage.notebook()) == 2, "with what was written");
    }

    static void again(const QTemporaryDir& folder)
    {
        Settings::set(Option::restoreTabs, true);
        Settings::remove(Option::lastOpenTabs);
        {
            Stage stage({1200, 800});
            books(stage, folder, {QStringLiteral("First"), QStringLiteral("Second"), QStringLiteral("Third")});
            addPages(stage, 7);
            stage.app.openBeside(1);
            Q::pump(200);
            stage.app.setShare(0.4);
            Q::pump(200);
            stage.app.setSide(0);
            stage.app.saveNow();
        }
        {
            Stage stage({1200, 800});
            stage.app.restoreTabs();
            Q::pump(600);
            check(stage.app.isSplit() && names(stage, 0) == QStringList({QStringLiteral("First"), QStringLiteral("Third")}) && nameAt(stage, 1) == QLatin1String("Second"), "both sides are back");
            check(stage.app.side() == 0 && qAbs(stage.app.share() - 0.4) < 0.01 && stage.app.documents().documentCount() == 2, "as large as before, and only what is seen is loaded");
            stage.app.mergePanes();
            stage.app.setTab(int(stage.app.tabs().indexOf(QStringLiteral("Third"))));
            Q::pump(200);
            stage.app.openTwice(stage.app.tab());
            stage.app.turnPanes();
            Q::pump(300);
            viewAt(stage, 1)->scrollToPage(5);
            Q::pump(100);
            stage.app.setSide(0);
            viewAt(stage, 0)->scrollToPage(2);
            Q::pump(100);
            stage.app.saveNow();
        }
        {
            Stage stage({1200, 800});
            stage.app.restoreTabs();
            Q::pump(700);
            check(stage.app.isStacked() && viewAt(stage, 0) && viewAt(stage, 1) && viewAt(stage, 0)->document() == viewAt(stage, 1)->document(), "the same notebook twice");
            check(viewAt(stage, 0) && viewAt(stage, 0)->currentPageIndex() == 2 && viewAt(stage, 1) && viewAt(stage, 1)->currentPageIndex() == 5, "each where it was");
            check(stage.app.findChild<LayersModel*>()->isOwnShown(), "layers are shown and hidden for one side");
            stage.app.run(QStringLiteral("view.layers"));
            Q::pump(300);
            shot(stage, "layers-one-side-open");
            stage.app.run(QStringLiteral("view.layers"));
            stage.app.mergePanes();
            stage.app.saveNow();
        }
        QDir(folder.filePath(QStringLiteral("Second.snb"))).rename(folder.filePath(QStringLiteral("Second.snb")), folder.filePath(QStringLiteral("Second.gone")));
        Settings::set(Option::lastOpenTabs, {folder.filePath(QStringLiteral("First.snb")), folder.filePath(QStringLiteral("Second.snb"))});
        Settings::set(Option::lastActiveTab, 0);
        Settings::set(Option::lastPanes, {QStringLiteral("1"), QStringLiteral("1"), QStringLiteral("beside"), QStringLiteral("0.5")});
        {
            Stage stage({1200, 800});
            stage.app.restoreTabs();
            Q::pump(500);
            check(!stage.app.isSplit() && stage.app.tabs().size() == 1 && stage.view(), "a side whose notebook is gone isn't there");
        }
        Settings::remove(Option::lastOpenTabs);
        Settings::remove(Option::lastPanes);
        Settings::set(Option::restoreTabs, false);
    }

    static void small(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("Up"), QStringLiteral("Down")});
        AppWindow& app = stage.app;
        app.openBeside(1);
        Q::pump(300);
        Shell::size(stage, {400, 800});
        check(app.isSplit() && app.isStacked() && area(stage, 0).width() == 400, "upright on a phone they are on top of each other");
        check(find(stage, "paneSign") && find(stage, "paneSign")->isVisible(), "and the lower one has its name on it");
        Shell::size(stage, {850, 400});
        Q::pump(300);
        shot(stage, "phone-sideways");
        for (const char* what : {"name", "paneSign", "corner"}) {
            const QQuickItem* item = find(stage, what);
            const QRectF at = item ? QRectF(item->mapToScene(QPointF()), item->size()) : QRectF();
            check(at.width() >= 60 && at.left() >= 0 && at.right() <= 850, qPrintable(QStringLiteral("sideways %1 is whole: %2 to %3").arg(QLatin1String(what)).arg(at.left()).arg(at.right())));
        }
        Shell::size(stage, {590, 850});
        Q::pump(300);
        shot(stage, "phone-beside");
        const QQuickItem* one = find(stage, "name");
        const QQuickItem* other = find(stage, "paneSign");
        check(!app.isStacked() && one && other && one->mapToScene(QPointF(one->width(), 0)).x() < other->mapToScene(QPointF()).x() && other->width() >= 60,
              "beside each other in a narrow window, each has its name on it");
        Shell::size(stage, {400, 800});
        Shell::size(stage, {400, 380});
        check(!app.isSplit() && app.name() == QLatin1String("Down") && area(stage, 1).height() == 380, "without room for two, the one in use has all of it");
        check(stage.click("name") && app.panel() == QLatin1String("tabs"), "the tabs are in a menu");
        stage.click("tabs", "entry0");
        Q::pump(300);
        check(app.name() == QLatin1String("Up") && area(stage, 0).height() == 380, "with those of both");
        Shell::size(stage, {1200, 800});
        Q::pump(300);
        check(app.isSplit() && !app.isStacked(), "and both come back");
        app.setSidebarOpen(true);
        Q::pump(500);
        check(area(stage, 0).left() >= 300 && area(stage, 1).right() <= 1201 && app.isSplit(), "also beside the sidebar");
        app.setSidebarOpen(false);
    }

    static void cards(const QTemporaryDir& folder)
    {
        Stage stage({1400, 900});
        books(stage, folder, {QStringLiteral("Notes"), QStringLiteral("Other")});
        AppWindow& app = stage.app;
        app.setTab(0);
        Q::pump(200);
        const auto pinned = [&](int side) { return app.m_panes[side]->cards().pinned()->rowCount(); };
        DocumentViewport* view = stage.view();
        const QPointF on = area(stage, 0).topLeft() + view->documentToViewport(view->pageRect(0).topLeft() + QPointF(200, 200));
        app.run(QStringLiteral("annotation.note"));
        Q::click(stage, on);
        Q::pump(300);
        QKeyEvent key(QEvent::KeyPress, Qt::Key_H, Qt::NoModifier, QStringLiteral("Hello"));
        QCoreApplication::sendEvent(stage.content(), &key);
        Q::pump(100);
        QuickCards& mine = app.m_panes[0]->cards();
        check(mine.isOpen(), "a card is open");
        view->commitInlineTextEdit();
        mine.pin(true);
        Q::pump(500);
        check(pinned(0) == 1, "and pinned");
        app.openBeside(1);
        Q::pump(500);
        check(pinned(0) == 1 && pinned(1) == 0 && app.side() == 1, "it stays while the other side is in use");
        check(find(stage, "desk")->parentItem()->clip(), "and never lies over the other side");
        app.setSide(0);
        mine.newNote();
        check(!mine.wanted().isEmpty(), "a place is wanted");
        app.setSide(1);
        check(mine.wanted().isEmpty() && app.m_panes[1]->cards().wanted().isEmpty(), "not any more on the other side");
        app.moveTab(0, 1);
        Q::pump(400);
        check(!app.isSplit() && app.name() == QLatin1String("Notes") && pinned(0) == 1, "it goes with its tab");
    }

    static void dragPages(const QTemporaryDir& folder)
    {
        Stage stage({1400, 900});
        books(stage, folder, {QStringLiteral("From"), QStringLiteral("To")});
        AppWindow& app = stage.app;
        addPages(stage, 3);
        app.openBeside(1);
        app.setSide(0);
        addPages(stage, 5);
        app.setSidebarOpen(true);
        Q::pump(700);
        Document* const from = stage.notebook();
        Document* const to = app.documents().documentAt(from == app.documents().documentAt(0) ? 1 : 0);
        DocumentViewport* const there = viewAt(stage, 1);
        there->scrollToPage(1);
        Q::pump(200);
        const auto tile = [&](int number) { return middle(find(stage, qPrintable(QStringLiteral("page%1").arg(number)))); };
        const QRectF second = there->pageRect(1);
        const QPointF upper = area(stage, 1).topLeft() + there->documentToViewport(QPointF(second.center().x(), second.top() + second.height() * 0.2));
        bool marked = false;
        drag(stage, tile(2), upper, [&] { marked = find(stage, "dropPages") != nullptr; });
        check(marked && app.drop().isEmpty(), "it shows where a page would go");
        Q::pump(300);
        check(to->pageCount() == 4 && from->pageCount() == 5, "a page is copied to the other notebook");
        check(app.side() == 0, "which stays the other one");
        PagesModel& model = app.findChild<Pane*>() ? *app.findChild<PagesModel*>() : *app.findChild<PagesModel*>();
        model.pick(1);
        model.pick(3);
        Q::pump(100);
        drag(stage, tile(3), upper);
        check(to->pageCount() == 6, "or several");
        drag(stage, tile(1), middle(area(stage, 0)));
        check(from->pageCount() == 5 && to->pageCount() == 6, "over its own page nothing happens");
    }

    static void rows(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("Red"), QStringLiteral("Green"), QStringLiteral("Blue")});
        AppWindow& app = stage.app;
        app.openBeside(2);
        Q::pump(300);
        for (const bool stacked : {false, true}) {
            if (app.isStacked() != stacked) {
                app.turnPanes();
            }
            Q::pump(300);
            bool inside = true;
            for (int i = 0; i < 3; ++i) {
                const QQuickItem* tab = find(stage, qPrintable(QStringLiteral("tab%1").arg(i)));
                inside &= tab && tab->isVisible() && tab->width() >= 100;
            }
            check(inside, "all tabs are there");
            check(!find(stage, "tabs") && find(stage, "tabs of 0") && find(stage, "tabs of 1"), "a row for each side");
            stage.click("tab0");
            check(app.side() == 0 && app.name() == QLatin1String("Red"), "a tab takes its side into use");
            stage.click("tab2");
            check(app.side() == 1 && nameAt(stage, 0) == QLatin1String("Red"), "and the other one");
        }
    }

    /// Where there is no row of tabs, the name of each side opens the menu of that side
    static void menus(const QTemporaryDir& folder)
    {
        Settings::set(Option::layout, QStringLiteral("pens"));
        for (const QSize& size : {QSize(1200, 800), QSize(400, 800)}) {
            Stage stage(size);
            books(stage, folder, {QStringLiteral("Red"), QStringLiteral("Green"), QStringLiteral("Blue"), QStringLiteral("Grey")});
            AppWindow& app = stage.app;
            app.openBeside(2);
            app.moveTab(int(app.tabs().indexOf(QLatin1String("Grey"))), 1);
            Q::pump(300);
            for (const bool stacked : {false, true}) {
                if (!app.fits(stacked)) {
                    continue;
                }
                if (app.isStacked() != stacked) {
                    app.turnPanes();
                }
                app.setSide(0);
                Q::pump(400);
                const auto texts = [&] {
                    QStringList list;
                    const QVariantList entries = find(stage, "tabs")->property("entries").value<QJSValue>().toVariant().toList();
                    for (const QVariant& entry : entries) {
                        if (entry.toMap().value(QStringLiteral("key")) == QLatin1String("tab")) list += entry.toMap().value(QStringLiteral("text")).toString();
                    }
                    return list;
                };
                const auto at = [&](const char* name) { const QQuickItem* i = find(stage, name); return i ? QRectF(i->mapToScene(QPointF()), i->size()) : QRectF(); };
                const QString first = nameAt(stage, 0);
                check(stage.click("paneSign") && app.panel() == QLatin1String("tabs"), "the name of the second side opens a menu");
                Q::pump(500);
                shot(stage, qPrintable(QStringLiteral("menu-second-%1-%2").arg(size.width()).arg(int(stacked))));
                if (find(stage, "rail") && find(stage, "pageSign")) {  // on phones the pens are below
                    const QRectF box = at("rail").adjusted(0, 0, 30, 0);  // a pen stands out
                    check(!box.intersects(at("paneSign")) && !box.intersects(at("pageSign")), "no name and no page number lies on the pens");
                }
                check(texts() == QStringList({QStringLiteral("Blue"), QStringLiteral("Grey")}), "with the notebooks of that side");
                check(at("tabs").top() >= at("paneSign").bottom() && at("tabs").top() < at("paneSign").bottom() + 30 && qAbs(at("tabs").left() - at("paneSign").left()) < 12, "right below that name");
                const QString shown = nameAt(stage, 1);
                stage.click("tabs", shown == QLatin1String("Blue") ? "entry1" : "entry0");
                Q::pump(400);
                check(app.side() == 1 && nameAt(stage, 1) != shown && nameAt(stage, 0) == first, "one chosen there changes that side, and not the other");
                stage.click("paneSign");
                Q::pump(300);
                stage.click("name");
                Q::pump(400);
                check(app.panel() == QLatin1String("tabs") && app.side() == 0 && texts() == QStringList({QStringLiteral("Red"), QStringLiteral("Green")}) && at("tabs").left() < 20, "the other name opens the one of the first side");
                app.setPanel(QString());
            }
            app.setSide(1);
            const int there = app.tabsOf(1).size();
            stage.click("paneSign");
            Q::pump(400);
            stage.click("tabs", "entry3");
            Q::pump(300);
            check(app.tabsOf(1).size() == there - 1 && app.tabsOf(0).size() == 3, "and one can go to the other side");
        }
        Settings::remove(Option::layout);
    }

    /// What the review of beta1 found
    static void trouble(const QTemporaryDir& folder)
    {
        Stage stage({1200, 800});
        books(stage, folder, {QStringLiteral("North"), QStringLiteral("South"), QStringLiteral("West")});
        AppWindow& app = stage.app;
        app.setTab(0);
        app.openBeside(1);
        Q::pump(300);
        check(app.isSplit() && app.side() == 1, "two sides");
        app.setSide(0);
        Q::pump(100);
        Document* const north = stage.notebook();
        Document* const south = viewAt(stage, 1)->document();
        const auto count = [](Document* in) { return Q::strokes(*in); };

        // Moved with the lasso, and then the pen goes to the other side
        tools(stage)->pick(QStringLiteral("pen"));
        const QPointF here = onPage(stage, 0), there = onPage(stage, 1);
        stage.write(here, here + QPointF(60, 10));
        const auto northHad = count(north);
        const QPointF was = north->page(0)->activeLayer()->strokes().last().points.first().pos;
        app.run(QStringLiteral("edit.select_all"));
        Q::pump(200);
        const QRectF frame = app.selection();
        check(!frame.isEmpty(), "selected");
        Q::mouse(stage, QEvent::MouseButtonPress, frame.center(), Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 5; ++i) {
            Q::mouse(stage, QEvent::MouseMove, frame.center() + QPointF(0, 16 * i), Qt::NoButton, Qt::LeftButton);
        }
        Q::mouse(stage, QEvent::MouseButtonRelease, frame.center() + QPointF(0, 80), Qt::LeftButton, Qt::NoButton);
        Q::pump(200);
        check(viewAt(stage, 0)->hasLassoSelection() && app.selection().center().y() > frame.center().y() + 40, "it follows the mouse");
        app.setSide(1);
        Q::pump(200);
        check(count(north) == northHad && north->page(0)->activeLayer()->strokes().last().points.first().pos.y() > was.y() + 20, "what was moved is moved");

        // A finger that writes over there
        Settings::set(Option::fingerDraws, true);
        app.setSide(0);
        tools(stage)->pick(QStringLiteral("marker"));
        const auto before = count(south);
        swipe(stage, there, there + QPointF(90, 30));
        check(app.side() == 1 && count(south) == before + 1 && count(north) == northHad, "a finger writes on the side it is on");
        if (count(south) == before + 1) {
            check(south->page(viewAt(stage, 1)->currentPageIndex())->activeLayer()->strokes().last().color.alpha() < 255, "with what is in the tray");
        }
        Settings::remove(Option::fingerDraws);

        // A tab that isn't in use goes elsewhere while somebody types
        app.setSide(0);
        Q::pump(100);
        tools(stage)->pick(QStringLiteral("text"));
        Q::click(stage, onPage(stage, 0) + QPointF(0, 150));
        Q::pump(200);
        const QString typing = app.name();
        const int west = int(app.tabs().indexOf(QStringLiteral("West")));
        check(west >= 0 && typing != QLatin1String("West"), "another tab");
        app.moveTab(west, app.tabsOf(0).size() > 1 && names(stage, 0).contains(QStringLiteral("West")) ? 1 : 0);
        Q::pump(300);
        const int now = app.tab();
        check(now >= 0 && now < app.tabs().size() && stage.view() && stage.view()->document() == app.documents().documentAt(now), "what is in use is what is shown");

        // Beside a tab that is only a name so far
        const QString path = folder.filePath(QStringLiteral("West.snb"));
        bool parked = false;
        app.mergePanes();
        Q::pump(200);
        app.showLauncher();
        app.parkTabs({folder.filePath(QStringLiteral("North.snb")), folder.filePath(QStringLiteral("South.snb")), path}, [&] { parked = true; }, [] {});
        Q::pump(400);
        check(parked && app.documents().documentCount() == 0, "all are only names");
        app.openNotebookBeside(path);
        Q::pump(600);
        check(app.isSplit() && viewAt(stage, 0) && viewAt(stage, 1) && viewAt(stage, 0)->document() && viewAt(stage, 1)->document(), "both sides have a notebook");
        app.openNotebookBeside(folder.filePath(QStringLiteral("no such.snb")));
        Q::pump(400);
        if (app.talk().isOpen()) {
            app.talk().answer(0);
        }
        Q::pump(200);
        check(stage.view() && stage.view()->document() && viewAt(stage, 0) && viewAt(stage, 1), "one that isn't there changes nothing");
    }

    /// In all sizes that have two
    static void pictures(const QTemporaryDir& folder)
    {
        const QString out = qEnvironmentVariable("SN_TEST_PICTURES"), only = qEnvironmentVariable("SN_TEST_SIZE");
        const struct { const char* name; QSize size; } sizes[] = {
            {"phone", {390, 780}}, {"phone-sideways", {780, 360}}, {"8inch", {960, 600}}, {"8inch-upright", {600, 960}},
            {"10inch", {1280, 800}}, {"10inch-upright", {800, 1280}}, {"desktop", {1600, 1000}}};
        const QString words = qEnvironmentVariable("SN_TEST_WORDS");
        for (const auto& size : sizes) {
            if (!only.isEmpty() && only != QLatin1String(size.name)) {
                continue;
            }
            Stage stage(size.size);
            books(stage, folder, words == QLatin1String("long") ? QStringList{QStringLiteral("Vorlesungsmitschriften Wintersemester"), QStringLiteral("Donaudampfschifffahrt"), QStringLiteral("Übungen")}
                               : words == QLatin1String("chinese") ? QStringList{QStringLiteral("线性代数笔记"), QStringLiteral("概率论"), QStringLiteral("习题")}
                                                                    : QStringList{QStringLiteral("Lecture 4"), QStringLiteral("Exercises"), QStringLiteral("Ideas")});
            addPages(stage, 5);
            stage.app.openBeside(1);
            Q::pump(400);
            int number = 0;
            const auto take = [&](const char* style, const char* what) {
                stage.grab().save(QStringLiteral("%1/%2-%3-%4-%5-%6.png").arg(out, QLatin1String(size.name), words.isEmpty() ? QStringLiteral("plain") : words)
                                      .arg(++number, 2, 10, QLatin1Char('0')).arg(QLatin1String(what), QLatin1String(style)));
            };
            for (const char* style : {"material", "winui", "adwaita"}) {
                Settings::set(Option::style, QLatin1String(style));
                Settings::set(Option::look, QLatin1String(style) == QLatin1String("winui") ? QStringLiteral("dark") : QStringLiteral("light"));
                for (const bool stacked : {false, true}) {
                    if (!stage.app.fits(stacked)) {
                        continue;
                    }
                    if (stage.app.isStacked() != stacked) {
                        stage.app.turnPanes();
                    }
                    Q::pump(400);
                    take(style, stacked ? "stacked" : "beside");
                }
                if (QQuickItem* tab = find(stage, qPrintable(QStringLiteral("tab%1").arg(stage.app.tab())))) {
                    stage.app.askAboutTab(stage.app.tab(), tab->mapToScene(QPointF()), tab->width());
                } else {
                    stage.app.setPanel(QStringLiteral("tabs"));
                }
                Q::pump(400);
                take(style, "menu");
                stage.app.setPanel(QStringLiteral("more"));
                Q::pump(400);
                take(style, "more");
                stage.app.setPanel(QString());
            }
        }
    }

    static QuickTools* tools(Stage& stage) { return stage.app.findChild<QuickTools*>(); }
};
