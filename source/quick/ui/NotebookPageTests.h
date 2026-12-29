#pragma once

// ============================================================================
// NotebookPageTests - pages, search, layers and what is selected, by clicking (beta1 Phase 3)
// ============================================================================
//
//   speedynote --test-app-notebook      (as --test-app-window; SN_TEST_PART as in AppShellTests)
//
// What the steps do to the notebook, and to its undo history, is in DocumentSessionTests.
// SN_TEST_PAGES=<number>: only how long things take in a notebook with that many pages.
// ============================================================================

#include "AppShellTests.h"
#include "FindModel.h"
#include "HeadingsModel.h"
#include "HistoryModel.h"
#include "LayersModel.h"
#include "PagePictures.h"
#include "NotebookOptions.h"
#include "PagesModel.h"
#include "PdfsModel.h"
#include "QuickOptions.h"
#include "ScrollModel.h"
#include "Shelf.h"
#include "../QuickFrames.h"
#include "../QuickInput.h"
#include "../../app/Ocr.h"
#include "../../core/DocumentSession.h"
#include "../../library/NotesFolders.h"
#include "../../objects/ImageObject.h"
#include "../../objects/OcrTextObject.h"
#include "../../objects/TextBoxObject.h"

#include <QClipboard>
#include <QElapsedTimer>
#include <QScopedValueRollback>
#include <QTimer>

#include <cmath>
#include <functional>

class NotebookPageTests {
    using Q = QuickHostTests;
    using Stage = AppWindowTests::Stage;
    using Shell = AppShellTests;

public:
    static bool runAllTests()
    {
        printf("\n=== The notebook in the new UI (beta1) ===\n");
        Q::s_failures = 0;
        qputenv("SPEEDYNOTE_RENDERER", "gpu");
        QStandardPaths::setTestModeEnabled(true);
        AppWindow::registerTypes();
        const struct { const char* name; void (*run)(); } tests[] = {
            {"pages", pages}, {"between", between}, {"dragging", dragging}, {"copying", copying}, {"fromPdf", fromPdf}, {"headings", headings},
            {"search", search}, {"layers", layers}, {"selection", selection}, {"pasting", pasting},
            {"phone", phone}, {"settings", bookSettings}, {"layout", layout}, {"handwriting", handwriting}, {"pdfs", pdfs},
            {"history", history}, {"exporting", exporting}, {"scrolling", scrolling}, {"notices", notices}, {"debug", debug},
        };
        if (const int pages = qEnvironmentVariableIntValue("SN_TEST_PAGES"); pages > 0) {
            large(pages);
            QStandardPaths::setTestModeEnabled(false);
            return Q::s_failures == 0;
        }
        if (qEnvironmentVariableIsSet("SN_TEST_PICTURES")) {
            pictures();
            printf("%s\n", Q::s_failures ? "=== The notebook: FAILED ===" : "=== The notebook: PASSED ===");
            QStandardPaths::setTestModeEnabled(false);
            return Q::s_failures == 0;
        }
        const QStringList only = qEnvironmentVariable("SN_TEST_PART").split(QLatin1Char('+'), Qt::SkipEmptyParts);
        for (const auto& test : tests) {
            if (!only.isEmpty() && !only.contains(QLatin1String(test.name))) {
                continue;
            }
            printf(" %s\n", test.name);
            SettingsFile settings;
            const QTemporaryDir folder;
            s_folder = folder.path();
            Settings::set(Option::welcomed, true);
            Settings::set(Option::look, QStringLiteral("light"));
            Settings::set(Option::style, QStringLiteral("adwaita"));
            Settings::set(Option::controlSize, QStringLiteral("dense"));
            Settings::set(Option::restoreTabs, false);
            Settings::set(Option::sidebarOpen, true);
            Settings::set(Option::notesFolders, QStringList{s_folder});
            test.run();
            NotesFolders::instance().finish();
        }
        QStandardPaths::setTestModeEnabled(false);
        printf("%s\n", Q::s_failures ? "=== The notebook: FAILED ===" : "=== The notebook: PASSED ===");
        return Q::s_failures == 0;
    }

private:
    static inline QString s_folder;

    static void check(bool ok, const char* what) { Q::check(ok, what); }
    template <typename T>
    static T& part(Stage& stage) { return *stage.app.findChild<T*>(); }
    static PagesModel& pagesOf(Stage& stage) { return part<PagesModel>(stage); }
    static QString sheet(Stage& stage) { return stage.app.talk().sheet().value(QStringLiteral("name")).toString(); }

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

    static VectorStroke line(QPointF from, QPointF to)
    {
        VectorStroke stroke;
        stroke.color = Qt::darkBlue;
        stroke.baseThickness = 8.0;
        for (int i = 0; i <= 10; ++i) {
            stroke.points.append({from + (to - from) * i / 10.0, 1.0});
        }
        stroke.updateBoundingBox();
        return stroke;
    }

    /// Page n has n strokes, so that each can be told from the others.
    static QString make(const QString& name, int pages, bool canvas = false)
    {
        const QString path = s_folder + QLatin1Char('/') + name + QStringLiteral(".snb");
        const std::unique_ptr<Document> doc = Document::createNew(name, canvas ? Document::Mode::Edgeless : Document::Mode::Paged);
        for (int i = 0; !canvas && i < pages; ++i) {
            if (i > 0) {
                doc->addPage();
            }
            for (int n = 0; n <= i % 12; ++n) {
                doc->page(i)->activeLayer()->addStroke(line({100, 100.0 + 40 * n}, {500, 100.0 + 40 * n}));
            }
        }
        check(doc->saveBundle(path), "a notebook for the test");
        return path;
    }

    /// A PDF with a word on each page, and three headings
    static QString makePdf(const QString& name, int pages, const QByteArray& word = "Kernel")
    {
        QByteArray pdf = "%PDF-1.4\n";
        QList<qsizetype> at;
        const auto object = [&](const QByteArray& body) {
            at.append(pdf.size());
            pdf += QByteArray::number(at.size()) + " 0 obj\n" + body + "\nendobj\n";
        };
        // 1 catalog, 2 pages, 3 font, 4 outline, 5-7 headings, then page and content in turn
        QByteArray kids;
        for (int i = 0; i < pages; ++i) {
            kids += QByteArray::number(8 + 2 * i) + " 0 R ";
        }
        const auto page = [&](int number) { return QByteArray::number(8 + 2 * (qMin(number, pages) - 1)) + " 0 R"; };
        object("<< /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >>");
        object("<< /Type /Pages /Count " + QByteArray::number(pages) + " /Kids [ " + kids + "] >>");
        object("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
        object("<< /Type /Outlines /First 5 0 R /Last 6 0 R /Count 2 >>");
        object("<< /Title (Vector spaces) /Parent 4 0 R /Next 6 0 R /First 7 0 R /Last 7 0 R /Count -1 /Dest [" + page(1) + " /XYZ 0 800 null] >>");
        object("<< /Title (Linear maps) /Parent 4 0 R /Prev 5 0 R /Dest [" + page(3) + " /XYZ 0 400 null] >>");
        object("<< /Title (Subspaces) /Parent 5 0 R /Dest [" + page(2) + " /XYZ 0 800 null] >>");
        for (int i = 0; i < pages; ++i) {
            const QByteArray text = "BT /F1 24 Tf 80 700 Td (" + word + " of page " + QByteArray::number(i + 1) + ") Tj ET";
            object("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Resources << /Font << /F1 3 0 R >> >> /Contents "
                   + QByteArray::number(9 + 2 * i) + " 0 R >>");
            object("<< /Length " + QByteArray::number(text.size()) + " >>\nstream\n" + text + "\nendstream");
        }
        const qsizetype xref = pdf.size();
        pdf += "xref\n0 " + QByteArray::number(at.size() + 1) + "\n0000000000 65535 f \n";
        for (const qsizetype offset : at) {
            pdf += QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n";
        }
        pdf += "trailer\n<< /Size " + QByteArray::number(at.size() + 1) + " /Root 1 0 R >>\nstartxref\n" + QByteArray::number(xref) + "\n%%EOF\n";
        const QString path = s_folder + QLatin1Char('/') + name + QStringLiteral(".pdf");
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(pdf) == pdf.size(), "a PDF for the test");
        return path;
    }

    static void open(Stage& stage, const QString& path)
    {
        stage.app.openNotebook(path);
        check(wait([&] { return stage.view() != nullptr; }), "it opens");
        Q::pump(500);
    }
    /// How many strokes each page has, which says which page it is
    static QList<int> order(Stage& stage)
    {
        QList<int> all;
        for (int i = 0; i < stage.notebook()->pageCount(); ++i) {
            all += int(stage.notebook()->page(i)->vectorLayers.front()->strokes().size());
        }
        return all;
    }
    static QQuickItem* tile(Stage& stage, int number) { return stage.in("sidebar", qPrintable(QStringLiteral("page%1").arg(number))); }
    static void press(Stage& stage, QQuickItem* item, int ms)
    {
        Q::touch(stage, item->mapToScene(QPointF(item->width() / 2, item->height() / 2)), ms);
        Q::pump(150);
    }

    // ===== Pages =====

    static void pages()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Six"), 6));
        PagesModel& model = pagesOf(stage);
        check(tile(stage, 1) && tile(stage, 4) && model.count() == 6, "the sidebar has the pages");
        check(wait([&] { return model.pictures().drawn() >= 4; }), "with pictures");
        check(stage.click(tile(stage, 3)) && stage.app.pageNumber() == 3, "a click goes there");

        const int drawn = model.pictures().drawn();
        stage.write({700, 400}, {900, 430});
        check(order(stage).value(2) == 4 && wait([&] { return model.pictures().drawn() == drawn + 1; }, 3000), "a page that was written on gets a new picture, and only that one");

        press(stage, tile(stage, 2), 700);
        check(model.isPicking() && model.pickedCount() == 1 && stage.app.pageNumber() == 3, "a long press chooses, and goes nowhere");
        stage.click(tile(stage, 4));
        check(model.pickedCount() == 2, "then a tap chooses, too");
        check(stage.click("pickBar", "delete") && order(stage) == QList<int>({1, 4, 5, 6}) && !model.isPicking(), "both are deleted");
        check(stage.app.talk().canUndo() && stage.click("undoTold") && order(stage) == QList<int>({1, 2, 4, 4, 5, 6}), "and come back in one step");

        stage.click("choose");
        check(model.isPicking() && model.pickedCount() == 0, "without a long press");
        stage.click("pickAll");
        stage.click("pickBar", "delete");
        check(stage.notebook()->pageCount() == 6, "not all of them can go");
        stage.click("stopPicking");
        check(!model.isPicking(), "enough of that");

        stage.click("choose");
        stage.click("pickRange");
        Q::pump(300);
        Q::type(stage, QStringLiteral("2-3, 6"));
        stage.click("sheet", "ok");
        Q::pump(400);
        check(model.pickedCount() == 3, "typed as a range");
        stage.click("pickBar", "duplicate");
        check(order(stage) == QList<int>({1, 2, 4, 4, 5, 6, 2, 4, 6}), "copies come behind the last of them");
        stage.app.run(QStringLiteral("edit.undo"));
        check(stage.notebook()->pageCount() == 6, "undone with the shortcut as well");

        stage.app.goToPage(2);
        stage.app.run(QStringLiteral("document.move_pages"));
        Q::pump(300);
        check(sheet(stage) == QLatin1String("movePages") && stage.click("sheet", "entry last") && order(stage) == QList<int>({1, 4, 4, 5, 6, 2}), "moved to the end");
        stage.app.run(QStringLiteral("edit.undo"));
        Q::pump(400);
        check(order(stage) == QList<int>({1, 2, 4, 4, 5, 6}), "undo");

        stage.app.run(QStringLiteral("document.delete_page"));
        check(stage.notebook()->pageCount() == 5, "the page in use, with the shortcut");
        stage.app.run(QStringLiteral("edit.undo"));

        model.toggleBookmark();
        check(!model.data(model.index(stage.app.pageNumber() - 1), PagesModel::BookmarkRole).toString().isEmpty(), "a bookmark");
        model.toggleBookmark();
        check(model.bookmarks().isEmpty(), "and none");

        stage.app.run(QStringLiteral("navigation.go_to_page"));
        Q::pump(300);
        Q::type(stage, QStringLiteral("9"));
        check(!Q::Stage::find(stage.app.root(), QLatin1String("ok"))->property("available").toBool(), "there is no page 9");
        Q::key(stage, Qt::Key_Backspace);
        Q::type(stage, QStringLiteral("5"));
        stage.click("sheet", "ok");
        Q::pump(300);
        check(stage.app.pageNumber() == 5, "but a page 5");
    }

    static void between()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Three"), 3));
        stage.app.goToPage(1);
        Q::pump(300);
        QQuickItem* sign = stage.in("sidebar", "between");
        check(sign && stage.click(sign) && stage.click("sidebar", "entry0"), "the sign between two pages");
        Q::pump(300);
        check(order(stage) == QList<int>({1, 0, 2, 3}) && stage.app.pageNumber() == 2, "makes an empty page there");
        stage.app.run(QStringLiteral("edit.undo"));
        Q::pump(300);
        check(order(stage) == QList<int>({1, 2, 3}), "undo");
        stage.app.goToPage(3);
        Q::pump(400);
        check(stage.click("addPage") && stage.notebook()->pageCount() == 4 && stage.app.pageNumber() == 4, "one at the end");

        // Without adding one: a tap anywhere else, or Back
        stage.app.goToPage(2);
        Q::pump(400);
        const auto ask = [&](const char* where, const char* sign) {
            const bool clicked = stage.click(where, sign);
            Q::pump(300);
            return clicked && stage.app.panel() == QLatin1String("between");
        };
        const auto left = [&] { return stage.app.panel().isEmpty() && stage.notebook()->pageCount() == 4 && stage.app.pageNumber() == 2; };
        check(ask("sidebar", "between") && stage.click(tile(stage, 3)) && left(), "a tap on a page only closes the menu");
        check(ask("sidebar", "between") && stage.click("sidebar", "choose") && left() && !pagesOf(stage).isPicking(), "on a button, too");
        check(ask("sidebar", "between"), "it opens again");
        Q::click(stage, {900, 600});
        Q::pump(300);
        check(left(), "a tap on the canvas closes it");
        check(ask("sidebar", "between") && stage.app.back() && left() && stage.app.page() == QLatin1String("notebook"), "Back closes it, and nothing else");
        stage.app.run(QStringLiteral("view.overview"));
        Q::pump(700);
        check(sheet(stage) == QLatin1String("pages") && ask("sheet", "between") && stage.app.back() && left() && sheet(stage) == QLatin1String("pages"), "in the overview as well, which stays");
        check(ask("sheet", "between") && stage.click("sheet", "closeOverview") && left(), "a tap beside it there");
        stage.app.back();
        Q::pump(400);
        check(sheet(stage).isEmpty() && stage.app.panel().isEmpty(), "then the overview closes");
    }

    static void dragging()
    {
        Stage stage({1200, 1000});
        open(stage, make(QStringLiteral("Six"), 6));
        const auto middle = [&](int number) {
            QQuickItem* item = tile(stage, number);
            return item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        };
        const auto drag = [&](QPointF from, QPointF to) {
            Q::mouse(stage, QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            Q::mouse(stage, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 10; ++i) {
                Q::mouse(stage, QEvent::MouseMove, from + (to - from) * i / 10.0, Qt::NoButton, Qt::LeftButton);
                Q::pump(20);
            }
            Q::mouse(stage, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
            Q::pump(300);
        };
        drag(middle(1), middle(4) + QPointF(50, 0));
        check(order(stage) == QList<int>({2, 3, 4, 1, 5, 6}), "a page is dragged behind another one");
        stage.app.run(QStringLiteral("edit.undo"));
        Q::pump(300);
        PagesModel& model = pagesOf(stage);
        model.pick(1);
        model.pick(2);
        Q::pump(100);
        drag(middle(2), middle(6) + QPointF(50, 0));
        check(order(stage) == QList<int>({3, 4, 5, 6, 1, 2}), "two chosen ones go together");
        drag(middle(1), middle(1) + QPointF(600, 0));
        check(order(stage) == QList<int>({3, 4, 5, 6, 1, 2}), "dropped elsewhere, nothing happens");
        // With a finger, after holding it
        const QPointF from = middle(1), to = middle(3) + QPointF(50, 0);
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, from}});
        Q::pump(700);
        for (int i = 1; i <= 10; ++i) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, from + (to - from) * i / 10.0}});
            Q::pump(20);
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, to}});
        Q::pump(300);
        check(order(stage) == QList<int>({4, 5, 3, 6, 1, 2}), "with a finger, too");
    }

    static void copying()
    {
        Stage stage;
        const QString to = make(QStringLiteral("Target"), 2);
        make(QStringLiteral("Canvas"), 0, true);
        open(stage, to);
        open(stage, make(QStringLiteral("Source"), 4));
        const auto copy = [&](const char* button) {
            pagesOf(stage).pick(3);
            pagesOf(stage).pick(4);
            stage.app.run(QStringLiteral("document.copy_pages"));
            Q::pump(300);
            check(sheet(stage) == QLatin1String("copyPages") && stage.click("sheet", "target0"), "which notebook");
            Q::pump(100);
            stage.click("sheet", button);
            Q::pump(500);
        };
        copy("ok");
        check(stage.notebook()->displayName() == QLatin1String("Source") && stage.notebook()->pageCount() == 4, "the user stays where they are");
        check(stage.click("undoTold"), "the way there");
        Q::pump(400);
        check(stage.notebook()->displayName() == QLatin1String("Target") && order(stage) == QList<int>({1, 2, 3, 4}), "copied to the end");
        stage.app.run(QStringLiteral("edit.undo"));
        check(stage.notebook()->pageCount() == 2, "undone there");
        // One that isn't open
        stage.app.closeTab(0);
        Q::pump(500);
        check(stage.app.tabs().size() == 1 && stage.notebook()->displayName() == QLatin1String("Source"), "closed");
        const QVariantList targets = pagesOf(stage).targets();
        check(targets.size() == 1 && !targets.first().toMap().value(QStringLiteral("open")).toBool(), "it is still offered, and the canvas isn't");
        copy("first");
        check(stage.app.tabs().size() == 2 && stage.notebook()->displayName() == QLatin1String("Source"), "it is open now, but not in front");
        stage.app.setTab(1);
        Q::pump(300);
        check(order(stage) == QList<int>({3, 4, 1, 2}), "copied to the beginning");
    }

    static void fromPdf()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Two"), 2));
        const std::shared_ptr<Document> pdf = Document::createForPdf(QStringLiteral("Script"), makePdf(QStringLiteral("Script"), 5));
        check(pdf && pdf->pdfPageCount() == 5, "the PDF");
        PagesModel& model = pagesOf(stage);
        model.importFrom(*pdf, {pdf->pageUuidAt(1), pdf->pageUuidAt(2)}, 1, QStringLiteral("added"));
        Q::pump(500);
        check(stage.notebook()->pageCount() == 4 && stage.app.pageNumber() == 2 && stage.notebook()->hasAnyPdfSource(), "two of its pages after the first one");
        const int drawn = model.pictures().drawn();
        check(drawn >= 4 || wait([&] { return model.pictures().drawn() >= 4; }), "and pictures of them");
        FindModel& find = part<FindModel>(stage);
        find.setOpen(true);
        find.setText(QStringLiteral("kernel"));
        check(wait([&] { return find.count() == 2; }), "the search finds what is in them");
        find.setOpen(false);
        stage.app.run(QStringLiteral("edit.undo"));
        Q::pump(300);
        check(stage.notebook()->pageCount() == 2, "undo");
    }

    static void headings()
    {
        Stage stage;
        open(stage, makePdf(QStringLiteral("Script"), 6));
        HeadingsModel& model = part<HeadingsModel>(stage);
        check(!model.any(), "they aren't read before somebody looks");
        check(stage.click("sidebar", "choice1") && model.any() && stage.in("sidebar", "heading2"), "three headings, one of them inside another one");
        model.toggle(0);
        Q::pump(200);
        check(!stage.in("sidebar", "heading2"), "it folds");
        model.toggle(0);
        Q::pump(200);
        check(stage.click("sidebar", "heading2") && stage.app.pageNumber() == 3 && model.now() == 2, "a click goes there, and it is marked");
        stage.app.goToPage(2);
        Q::pump(200);
        check(model.now() == 1, "the mark follows the page");
        pagesOf(stage).toggleBookmark();
        Q::pump(200);
        check(model.lines()->rowCount() == 4, "bookmarks are there, too");
        stage.app.newNotebook(false);
        Q::pump(400);
        check(!model.isChosen(), "another notebook shows its pages");
        stage.app.setTab(0);
        Q::pump(400);
        check(model.isChosen() && model.lines()->rowCount() == 4, "and this one its headings, open as before");
    }

    // ===== Search =====

    static void search()
    {
        Stage stage;
        open(stage, makePdf(QStringLiteral("Script"), 30));
        FindModel& find = part<FindModel>(stage);
        Q::key(stage, Qt::Key_F, {}, Qt::ControlModifier);
        Q::pump(300);
        check(find.isOpen(), "Ctrl+F");
        Q::type(stage, QStringLiteral("of page 2"));
        check(wait([&] { return find.count() == 11 && !find.isBusy(); }), "all are counted while typing");
        check(stage.app.pageNumber() == 1 && find.at() == 0, "and nothing moves");
        check(stage.in("sidebar", "result10") || find.rowCount() == 11, "by page");
        Q::key(stage, Qt::Key_Return);
        Q::pump(300);
        check(stage.app.pageNumber() == 2 && find.at() == 1, "Enter goes to the first one");
        stage.click("sidebar", "findNext");
        Q::pump(300);
        check(stage.app.pageNumber() == 20 && find.at() == 2, "and on");
        stage.click("sidebar", "findPrevious");
        Q::pump(300);
        check(find.at() == 1, "and back");
        check(stage.click("sidebar", "result3") && stage.app.pageNumber() == 22 && find.at() == 4, "a result is tapped");
        stage.click("sidebar", "exact");
        find.setText(QStringLiteral("KERNEL"));
        check(wait([&] { return find.count() == 0 && !find.isBusy(); }), "large and small letters");
        find.setExact(false);
        find.setText(QStringLiteral("kern"));
        check(wait([&] { return find.count() == 30 && !find.isBusy(); }), "a part of a word");
        find.setWords(true);
        check(wait([&] { return find.count() == 0 && !find.isBusy(); }), "only whole ones");
        find.setWords(false);
        // Pages come and go meanwhile
        check(wait([&] { return find.count() == 30 && !find.isBusy(); }), "again");
        stage.app.run(QStringLiteral("document.delete_page"));
        check(wait([&] { return find.count() == 29 && !find.isBusy(); }), "one page less");
        stage.app.run(QStringLiteral("navigation.escape"));
        stage.app.run(QStringLiteral("navigation.escape"));
        check(!find.isOpen() && stage.app.page() == QLatin1String("notebook"), "Escape ends it");
        // Without a sidebar it is on the page
        stage.app.setSidebarOpen(false);
        Settings::set(Option::layout, QStringLiteral("pens"));
        Q::pump(500);
        Q::key(stage, Qt::Key_F, {}, Qt::ControlModifier);
        Q::pump(300);
        check(Q::Stage::find(stage.app.root(), QLatin1String("findBar")) != nullptr && !stage.app.isSidebarOpen(), "on the page in the other layout");
        Q::type(stage, QStringLiteral("page 1"));
        check(wait([&] { return find.count() >= 10 && !find.isBusy(); }), "it finds, too");
        stage.click("findBar", "results");
        Q::pump(400);
        check(sheet(stage) == QLatin1String("pages") && stage.click("sheet", "result0"), "all pages with it");
        Q::pump(400);
        check(sheet(stage).isEmpty() && find.isOpen() && find.at() == 1, "one of them");
        stage.click("findBar", "stopFinding");
        check(!find.isOpen(), "closed");
    }

    // ===== Layers =====

    static void layers()
    {
        for (const bool canvas : {false, true}) {
            Stage stage;
            open(stage, make(canvas ? QStringLiteral("Canvas") : QStringLiteral("Pages"), 2, canvas));
            LayersModel& model = part<LayersModel>(stage);
            const auto strokesOn = [&](int row) {
                const int layer = model.count() - 1 - row;
                qsizetype all = 0;
                if (canvas) {
                    for (const auto& at : stage.notebook()->allLoadedTileCoords()) {
                        all += stage.notebook()->getTile(at.first, at.second)->layer(layer)->strokes().size();
                    }
                } else {
                    all = stage.notebook()->page(0)->layer(layer)->strokes().size();
                }
                return int(all);
            };
            const auto now = [&] { return canvas ? stage.view()->edgelessActiveLayerIndex() : stage.notebook()->page(0)->activeLayerIndex; };
            stage.app.run(QStringLiteral("view.layers"));
            Q::pump(300);
            check(Q::Stage::find(stage.app.root(), QLatin1String("layer0")) && model.count() == 1, "the panel");
            stage.click("layerNew");
            check(model.count() == 2 && model.now() == 0 && now() == 1, "a new one on top, and in use");
            stage.write({700, 500}, {800, 520});
            check(strokesOn(0) >= 1, "it is written on");
            const int below = strokesOn(1);
            stage.click("layer1", "eye");
            check(!model.data(model.index(1), LayersModel::ShownRole).toBool() && !(canvas ? stage.notebook()->edgelessLayers()[0].visible : stage.notebook()->page(0)->layer(0)->visible), "hidden");
            stage.click("layer1", "eye");
            stage.click("layer1");
            check(model.now() == 1 && now() == 0, "the other one is in use");
            stage.click("layerUp");
            check(model.now() == 0 && now() == 1 && strokesOn(0) == below, "moved up");
            stage.click("layerDown");
            stage.click("layerCopy");
            check(model.count() == 3 && model.now() == 1 && strokesOn(1) == below, "a copy above it");
            stage.click("layerDelete");
            Q::pump(300);
            if (below > 0 || canvas) {
                check(model.count() == 3 && sheet(stage) == QLatin1String("question"), "it asks before it deletes what is written");
                stage.click("sheet", "button0");
                Q::pump(400);
            }
            check(model.count() == 2, "deleted");
            stage.click("layerRename");
            Q::pump(300);
            Q::type(stage, QStringLiteral("Below"));
            stage.click("sheet", "ok");
            Q::pump(300);
            check(model.names().contains(QStringLiteral("Below")), "a name");

            // What is selected goes to another layer, and back with undo
            model.choose(0);
            const int above = strokesOn(0);
            Shell::tools(stage)->pick(QStringLiteral("lasso"));
            stage.app.run(QStringLiteral("edit.select_all"));
            Q::pump(200);
            check(stage.click("selection", "others") && stage.click("selectionMore", "entry0"), "to the other layer");
            check(strokesOn(0) == 0 && strokesOn(1) == below + above, "it is there now");
            stage.app.run(QStringLiteral("edit.undo"));
            check(strokesOn(0) == above && strokesOn(1) == below, "undo");
            stage.app.run(QStringLiteral("edit.redo"));
            check(strokesOn(0) == 0 && strokesOn(1) == below + above, "redo");
            stage.app.run(QStringLiteral("edit.undo"));

            stage.app.run(QStringLiteral("layer.select_all"));
            Q::pump(100);
            stage.click("layerMerge");
            Q::pump(200);
            check(model.count() == 1 && strokesOn(0) == below + above && now() == 0, "merged into one");
            stage.app.run(QStringLiteral("edit.undo"));
            check(strokesOn(0) == below, "and what was drawn before that is still undone");
        }
    }

    // ===== What is selected =====

    static QString makePicture()
    {
        QImage picture(80, 60, QImage::Format_RGB32);
        picture.fill(Qt::red);
        const QString path = s_folder + QStringLiteral("/picture.png");
        picture.save(path);
        return path;
    }
    static int objects(Stage& stage) { return int(stage.notebook()->page(0)->objects.size()); }

    static void selection()
    {
        Stage stage;
        open(stage, make(QStringLiteral("One"), 1));
        const QString picture = makePicture();
        stage.app.showNotebook();
        QuickTools* tools = Shell::tools(stage);
        tools->pick(QStringLiteral("pen"));
        CanvasItem::nextImage = picture;
        tools->pick(QStringLiteral("image"));
        Q::pump(400);
        check(objects(stage) == 1 && stage.app.selected().value(QStringLiteral("type")) == QLatin1String("image"), "a picture is put in and selected");
        check(tools->tool() == QLatin1String("pen"), "the pen stays the tool");
        check(stage.click("selection", "others") && stage.click("selectionMore", "entry0") && !stage.app.selected().value(QStringLiteral("keepsShape")).toBool(), "its shape needn't be kept");
        const QRectF place = stage.app.selection();
        const QPointF beside = place.bottomRight() + QPointF(10, 160);
        Q::click(stage, beside);
        Q::pump(300);
        check(stage.app.selection().isEmpty() && stage.view()->currentTool() == ToolType::Pen, "a tap beside it ends that, and the pen is in the hand");
        tools->pick(QStringLiteral("lasso"));
        Q::click(stage, place.center());
        Q::pump(300);
        check(stage.app.selected().value(QStringLiteral("type")) == QLatin1String("image") && tools->tool() == QLatin1String("lasso"), "the lasso takes it with a tap");
        stage.click("selection", "copy");
        stage.app.clearSelection();
        Q::pump(200);
        check(stage.view()->currentTool() == ToolType::Lasso, "back to the lasso");
        stage.app.run(QStringLiteral("edit.paste"));
        Q::pump(300);
        check(objects(stage) == 2 && stage.app.selected().value(QStringLiteral("kind")) == QLatin1String("objects"), "copied and pasted");
        if (stage.view()->selectedObjects().isEmpty()) {
            return;
        }
        const InsertedObject* second = stage.view()->selectedObjects().first();
        const auto other = [&] {
            for (const auto& object : stage.notebook()->page(0)->objects) {
                if (object.get() != second) {
                    return object.get();
                }
            }
            return static_cast<InsertedObject*>(nullptr);
        };
        stage.app.run(QStringLiteral("object.send_back"));
        check(second->zOrder < other()->zOrder, "to the back");
        stage.click("selection", "delete");
        check(objects(stage) == 1, "deleted");
        stage.app.run(QStringLiteral("edit.undo"));
        check(objects(stage) == 2, "undo");
        // A drawn loop takes those inside, if there are no strokes
        const QRectF all = place.adjusted(-20, -20, 60, 60);
        Q::pen(stage, QEvent::TabletPress, all.topLeft());
        for (const QPointF& at : {all.topRight(), all.bottomRight(), all.bottomLeft(), all.topLeft()}) {
            Q::pen(stage, QEvent::TabletMove, at);
        }
        Q::pen(stage, QEvent::TabletRelease, all.topLeft());
        Q::pump(300);
        if (QFileInfo::exists(QStringLiteral("/shots"))) stage.grab().save(QStringLiteral("/shots/loop.png"));
        check(stage.view()->selectedObjects().size() == 2, "a loop takes both");
        CanvasItem::nextImage = s_folder + QStringLiteral("/nothing.png");
        tools->pick(QStringLiteral("image"));
        Q::pump(300);
        check(objects(stage) == 2 && !stage.app.talk().told().isEmpty(), "a picture that can't be read is told");
    }

    static void pasting()
    {
        Stage stage;
        open(stage, make(QStringLiteral("One"), 1));
        QuickTools* tools = Shell::tools(stage);
        tools->pick(QStringLiteral("lasso"));
        stage.app.run(QStringLiteral("edit.select_all"));
        stage.app.run(QStringLiteral("edit.copy"));
        stage.app.clearSelection();
        tools->pick(QStringLiteral("marker"));
        stage.app.run(QStringLiteral("edit.paste"));
        Q::pump(200);
        check(order(stage) == QList<int>({2}) && stage.app.selected().value(QStringLiteral("kind")) == QLatin1String("strokes"), "strokes are pasted with any tool, and selected");
        stage.click("selection", "delete");
        Q::pump(200);
        check(order(stage) == QList<int>({1}) && stage.view()->currentTool() == ToolType::Marker, "deleted, and the marker is in the hand again");
        QImage picture(50, 50, QImage::Format_RGB32);
        picture.fill(Qt::green);
        QGuiApplication::clipboard()->setImage(picture);
        Q::pump(100);
        stage.app.run(QStringLiteral("edit.paste"));
        Q::pump(300);
        check(objects(stage) == 1, "a picture that another app has copied comes before that");
        QGuiApplication::clipboard()->clear();
    }

    // ===== On a phone =====

    static void phone()
    {
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Stage stage({360, 760});
        open(stage, make(QStringLiteral("Six"), 6));
        PagesModel& model = pagesOf(stage);
        stage.click("overview");
        Q::pump(500);
        check(sheet(stage) == QLatin1String("pages") && stage.in("sheet", "page5"), "the overview");
        check(stage.click("sheet", "page5") && stage.app.pageNumber() == 5, "goes to a page");
        Q::pump(400);
        check(sheet(stage).isEmpty(), "and closes");
        stage.app.run(QStringLiteral("view.overview"));
        Q::pump(500);
        QQuickItem* second = stage.in("sheet", "page2");
        press(stage, second, 700);
        check(model.pickedCount() == 1 && stage.in("sheet", "pickBar")->isVisible(), "a long press chooses");
        check(stage.click("pickBar", "move"), "move");
        Q::pump(400);
        check(sheet(stage) == QLatin1String("movePages") && stage.click("entry first") && order(stage) == QList<int>({2, 1, 3, 4, 5, 6}), "to the beginning");
        Q::pump(400);
        stage.app.back();
        Q::pump(400);
        stage.app.run(QStringLiteral("view.layers"));
        Q::pump(400);
        check(sheet(stage) == QLatin1String("layers") && stage.click("sheet", "layerNew") && part<LayersModel>(stage).count() == 2, "layers are a sheet");
        stage.app.back();
        Q::pump(400);
        stage.app.run(QStringLiteral("app.find"));
        Q::pump(300);
        QQuickItem* bar = Q::Stage::find(stage.app.root(), QLatin1String("findBar"));
        check(bar && bar->width() <= 360, "the search is above the page");
        // On every page the word is near the top, where the search is
        open(stage, makePdf(QStringLiteral("Script"), 5));
        FindModel& find = part<FindModel>(stage);
        find.setOpen(true);
        find.setText(QStringLiteral("kernel"));
        check(wait([&] { return !find.isBusy() && find.count() == 5; }), "found in a PDF");
        bar = Q::Stage::find(stage.app.root(), QLatin1String("findBar"));
        for (int i = 0; i < 3; ++i) {
            find.next();
            Q::pump(200);
            const DocumentViewport& view = *stage.view();
            const qreal word = view.documentToViewport(view.pagePosition(stage.app.pageNumber() - 1) + QPointF(0, 180)).y();
            check(word > bar->y() + bar->height() && word < view.height(), "a match is not under the search");
        }
        const int at = find.at();
        check(stage.click("findBar", "results") && wait([&] { return sheet(stage) == QLatin1String("pages"); }), "all pages with it");
        Q::pump(500);
        check(stage.click("sheet", "findNext") && find.at() == at + 1, "the next one, from there");
        Q::pump(400);
        check(sheet(stage).isEmpty() && find.isOpen(), "it doesn't lie under the overview");
        stage.app.back();
        stage.app.back();
        check(!part<FindModel>(stage).isOpen(), "Back ends it");
    }

    // ===== Sheets =====

    static void shot(Stage& stage, const char* name)
    {
        if (QFileInfo::exists(QStringLiteral("/shots"))) {
            stage.grab().save(QStringLiteral("/shots/nb-%1.png").arg(QLatin1String(name)));
        }
    }

    static void bookSettings()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Six"), 6));
        stage.click("moreButton");
        shot(stage, "more");
        stage.app.back();
        stage.app.run(QStringLiteral("document.settings"));
        Q::pump(400);
        shot(stage, "settings");
        QuickOptions& options = part<QuickOptions>(stage);
        QQuickItem* type = stage.in("sheet", "option book/type");
        check(sheet(stage) == QLatin1String("notebook") && type, "the settings of the notebook");
        const int sizeBefore = Settings::get(Option::paperType);
        check(stage.click(Q::Stage::find(type, QLatin1String("choice1"))) && stage.notebook()->defaultBackgroundType == Page::BackgroundType::Lines, "lines on new pages");
        check(Settings::get(Option::paperType) == sizeBefore && stage.notebook()->page(0)->backgroundType != Page::BackgroundType::Lines, "not on others, and not in other notebooks");
        options.set(QStringLiteral("book/size"), QStringLiteral("559x794"));
        check(stage.notebook()->defaultPageSize == QSizeF(559, 794) && options.value(QStringLiteral("book/size")) == QLatin1String("559x794"), "their size");
        stage.app.usePaperForAll();
        check(wait([&] { return stage.app.talk().work().isEmpty(); }), "for all pages");
        int lined = 0;
        for (int i = 0; i < 6; ++i) {
            lined += stage.notebook()->page(i)->backgroundType == Page::BackgroundType::Lines;
        }
        check(lined == 6 && sheet(stage) == QLatin1String("notebook"), "which all have them now");
        stage.app.back();
        stage.app.newNotebook(true);
        Q::pump(500);
        stage.write({500, 400}, {700, 430});
        options.set(QStringLiteral("book/type"), 3);
        check(wait([&] { return stage.notebook()->tileCount() > 0 && stage.notebook()->getTile(0, 0)->backgroundType == Page::BackgroundType::Grid; }), "a canvas changes as a whole");
        stage.app.run(QStringLiteral("document.settings"));
        Q::pump(400);
        check(!stage.in("sheet", "option book/size") && stage.in("sheet", "option book/type"), "and has no pages to talk about");
    }

    static void layout()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Six"), 6));
        stage.app.run(QStringLiteral("view.page_layout"));
        Q::pump(400);
        shot(stage, "layout");
        const auto choose = [&](const char* row, const char* choice) { return stage.click(Q::Stage::find(stage.in("sheet", row), QLatin1String(choice))); };
        check(!stage.in("sheet", "option book/cover")->isVisible(), "a cover only where there are two");
        check(choose("option book/across", "choice1") && stage.view()->pageLayout().across == PageLayout::Across::Two, "two next to each other");
        Q::pump(100);
        check(stage.in("sheet", "option book/cover")->isVisible(), "now it could");
        check(choose("option book/flow", "choice1") && stage.view()->pageLayout().flow == PageLayout::Flow::Sideways, "sideways");
        stage.app.run(QStringLiteral("view.layout_sideways"));
        Q::pump(100);
        check(part<QuickOptions>(stage).value(QStringLiteral("book/flow")) == 0, "the shortcut changes what it shows");
        check(choose("option book/fit", "choice2") && stage.view()->pageFit() == PageFit::Page, "as large as the window");
    }

    static void handwriting()
    {
        Stage stage;
        open(stage, make(QStringLiteral("One"), 1));
        stage.app.run(QStringLiteral("ocr.show_sheet"));
        Q::pump(400);
        shot(stage, "handwriting");
        check(sheet(stage) == QLatin1String("handwriting"), "a sheet for the handwriting");
        QQuickItem* row = stage.in("sheet", "option book/textShown");
        const bool before = stage.notebook()->ocrTextVisible();
        check(stage.click(row) && stage.notebook()->ocrTextVisible() != before, "the text can be shown");
        check(!stage.in("sheet", "option book/cells")->isVisible(), "squares only");
        stage.click("sheet", "option book/snapped");
        Q::pump(100);
        check(stage.notebook()->ocrSnapToBackground && stage.in("sheet", "option book/cells")->isVisible(), "if the text snaps to them");
        const auto languages = part<NotebookOptions>(stage).languages(true);
        check(languages.size() >= 2 && languages.first().toList().first().toString().isEmpty(), "as in the app, or another one");
    }

    static void pdfs()
    {
        const QString pdf = makePdf(QStringLiteral("Script"), 4);
        QString path;
        {
            Settings::set(Option::copyPdfs, false);
            Stage stage;
            open(stage, pdf);
            stage.write({700, 400}, {900, 430});
            stage.app.run(QStringLiteral("file.save"));
            Q::pump(500);
            path = stage.app.path();
            check(!path.isEmpty() && part<PdfsModel>(stage).hasAny() && part<PdfsModel>(stage).missing() == 0, "a notebook on a PDF that is there");
        }
        const QString other = s_folder + QStringLiteral("/elsewhere");
        QDir().mkpath(other);
        check(QFile::rename(pdf, other + QStringLiteral("/Renamed.pdf")), "it is moved away");
        Stage stage;
        open(stage, path);
        PdfsModel& model = part<PdfsModel>(stage);
        check(model.missing() == 1 && !stage.app.notice().isEmpty() && !stage.app.noticeAction().isEmpty(), "it is missed");
        shot(stage, "missing");
        check(stage.click("notice", "act"), "the button of the message");
        Q::pump(400);
        shot(stage, "pdfs");
        check(sheet(stage) == QLatin1String("pdfs") && stage.click("sheet", "retry") && model.missing() == 1, "trying again doesn't help");
        const QString id = model.list().first().toMap().value(QStringLiteral("id")).toString();
        const QString session = stage.notebook()->sessionId();
        makePdf(QStringLiteral("Another"), 2);
        model.use(session, id, s_folder + QStringLiteral("/Another.pdf"));
        Q::pump(300);
        check(sheet(stage) == QLatin1String("question") && model.missing() == 1, "another one isn't taken without a question");
        stage.app.back();
        model.use(session, id, other + QStringLiteral("/Renamed.pdf"));
        Q::pump(300);
        check(model.missing() == 0 && stage.app.notice().isEmpty(), "the same one is");
    }

    static void history()
    {
        const QScopedValueRollback<qint64> often(NotebookHistory::everyMs, 0);
        Stage stage;
        open(stage, make(QStringLiteral("Three"), 3));
        const auto save = [&] {
            stage.app.run(QStringLiteral("file.save"));
            stage.notebook()->finishSaving();
            Q::pump(60);
        };
        stage.write({700, 400}, {900, 430});
        save();
        stage.write({700, 500}, {900, 530});
        save();
        check(order(stage) == QList<int>({3, 2, 3}), "written twice");
        stage.app.run(QStringLiteral("file.history"));
        HistoryModel& model = part<HistoryModel>(stage);
        check(wait([&] { return !model.isLoading() && !model.picture().isEmpty(); }), "a picture of an earlier version");
        Q::pump(300);
        shot(stage, "history");
        check(model.isOfPage() && model.points().size() >= 2, "versions of this page");
        stage.click("sheet", qPrintable(QStringLiteral("version%1").arg(model.points().size() - 1)));
        check(wait([&] { return !model.isLoading(); }), "the first one");
        check(stage.click("sheet", "restorePage") && wait([&] { return stage.notebook() && !stage.app.talk().isOpen(); }), "restored");
        Q::pump(300);
        check(order(stage) == QList<int>({1, 2, 3}) && stage.app.page() == QLatin1String("notebook"), "as it was, and still open");
        stage.app.goToPage(2);
        stage.app.run(QStringLiteral("file.history"));
        Q::pump(300);
        model.setOfPage(false);
        check(wait([&] { return !model.isLoading() && model.pageCount() == 3 && model.page() == 2; }), "of the notebook, at the same page");
        model.turn(1);
        check(wait([&] { return !model.isLoading() && model.page() == 3; }), "and the next one");
        check(stage.click("sheet", "restoreNotebook") && sheet(stage) == QLatin1String("question"), "it asks before all of it goes back");
        Q::pump(300);
        stage.app.talk().answer(0);
        check(wait([&] { return stage.notebook() && !stage.app.talk().isOpen(); }), "restored");
        Q::pump(300);
        check(order(stage) == QList<int>({3, 2, 3}), "to the last one, which had both lines");
        check(stage.app.pageNumber() == 2, "at the page that was in use");
    }

    static void exporting()
    {
        Stage stage;
        const QString path = make(QStringLiteral("Six"), 6);
        open(stage, path);
        stage.app.run(QStringLiteral("file.export_pdf"));
        Q::pump(400);
        shot(stage, "give");
        check(sheet(stage) == QLatin1String("give") && stage.in("sheet", "range"), "export");
        const auto good = [&] { return stage.in("sheet", "go")->property("available").toBool(); };
        stage.click("sheet", "range");
        Q::type(stage, QStringLiteral("7"));
        Q::pump(100);
        check(!good(), "there is no page 7");
        Q::key(stage, Qt::Key_Backspace);
        Q::type(stage, QStringLiteral("2-3, 6"));
        Q::pump(100);
        check(good(), "but these are there");
        stage.click(Q::Stage::find(stage.in("sheet", "dpi"), QLatin1String("choice2")));
        check(Settings::get(Option::exportDpi) == 300, "the choice is kept");
        stage.click("sheet", "moreChoices");
        shot(stage, "give-more");
        stage.app.back();
        Shelf& shelf = part<Shelf>(stage);
        const auto write = [&](const QVariantMap& how, const QString& name) {
            const QString file = s_folder + QLatin1Char('/') + name;
            shelf.write({path}, how, file);
            return wait([&] { return QFileInfo::exists(file) && stage.app.talk().work().isEmpty(); }) ? file : QString();
        };
        const QString pdf = write({{QStringLiteral("kind"), QStringLiteral("pdf")}, {QStringLiteral("range"), QStringLiteral("2-3, 6")}}, QStringLiteral("Some.pdf"));
        const auto three = Document::createForPdf(QStringLiteral("Some"), pdf);
        check(three && three->pdfPageCount() == 3, "three pages");
        check(!write({{QStringLiteral("kind"), QStringLiteral("snbx")}}, QStringLiteral("All.snbx")).isEmpty(), "everything in one file");
        // Chosen pages are only for a PDF
        pagesOf(stage).pick(2);
        pagesOf(stage).pick(4);
        pagesOf(stage).give();
        Q::pump(300);
        check(!stage.in("sheet", "kind")->isVisible() && stage.in("sheet", "range")->property("text").toString() == QLatin1String("2, 4"), "only those that are chosen");
    }

    static void scrolling()
    {
        Settings::set(Option::scrollBarPinned, false);
        Stage stage;
        open(stage, makePdf(QStringLiteral("Script"), 40));
        ScrollModel& scroll = part<ScrollModel>(stage);
        QQuickItem* bar = Q::Stage::find(stage.app.root(), QLatin1String("scrollAlong"));
        const bool gone = wait([&] { return bar->opacity() == 0.0; }, 4000) && !bar->isEnabled();
        const bool pointed = bar->property("busy").toBool();  // on a real screen the mouse may happen to lie there
        printf("       opacity %.2f, stays %d%s\n", bar->opacity(), scroll.stays(), pointed ? ", the mouse is over it" : "");
        check(gone || pointed, "nothing moves, and no bar is there");
        stage.app.goToPage(20);
        Q::pump(400);
        check(bar->opacity() > 0.9 && scroll.along() > 0.4 && scroll.along() < 0.6, "it is while the pages move");
        QQuickItem* grip = Q::Stage::find(bar, QLatin1String("grip"));
        const QPointF at = grip->mapToScene(QPointF(grip->width() / 2, grip->height() / 2));
        Q::mouse(stage, QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
        Q::mouse(stage, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 10; ++i) {
            Q::mouse(stage, QEvent::MouseMove, at + QPointF(0, 60 * i), Qt::NoButton, Qt::LeftButton);
            Q::pump(20);
        }
        shot(stage, "bar");
        Q::mouse(stage, QEvent::MouseButtonRelease, at + QPointF(0, 600), Qt::LeftButton, Qt::NoButton);
        Q::pump(200);
        check(stage.app.pageNumber() == 40, "dragged to the end");
        check(stage.in("sidebar", "page40") != nullptr, "the sidebar has followed");
        Settings::set(Option::scrollBarPinned, true);
        Q::pump(2200);
        check(bar->opacity() == 1.0, "it can stay");
        // Written through, but not clicked through
        const QPointF below = bar->mapToScene(QPointF(bar->width() / 2, 30));
        check(QuickInput::of(stage.content())->canvasAt(below, true) && !QuickInput::of(stage.content())->canvasAt(below), "the pen doesn't see it");

        FindModel& find = part<FindModel>(stage);
        find.setOpen(true);
        find.setText(QStringLiteral("of page 3"));
        check(wait([&] { return !find.isBusy() && find.count() == 11; }), "11 matches");
        check(wait([&] { return scroll.marks().size() == 11; }), "and as many marks");
        const qreal place = scroll.marks().first().toMap().value(QStringLiteral("at")).toReal();
        scroll.tapped(place, 0.001);
        Q::pump(400);
        check(stage.app.pageNumber() == 3 && find.at() == 1, "a mark leads to its match");
        find.setOpen(false);
        pagesOf(stage).toggleBookmark();
        check(wait([&] { return scroll.marks().size() == 1 && scroll.marks().first().toMap().value(QStringLiteral("kind")) == QLatin1String("bookmark"); }), "a bookmark has one, too");

        // The number of the page
        QQuickItem* sign = Q::Stage::find(stage.app.root(), QLatin1String("pageSign"));
        const QPointF from = sign->mapToScene(QPointF(sign->width() / 2, sign->height() / 2));
        const auto drag = [&](qreal by) {
            Q::mouse(stage, QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            Q::mouse(stage, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 10; ++i) {
                Q::mouse(stage, QEvent::MouseMove, from + QPointF(by * i / 10, 0), Qt::NoButton, Qt::LeftButton);
                Q::pump(20);
            }
            Q::mouse(stage, QEvent::MouseButtonRelease, from + QPointF(by, 0), Qt::LeftButton, Qt::NoButton);
            Q::pump(300);
        };
        drag(70);
        const int reached = stage.app.pageNumber();
        check(reached >= 6 && reached <= 10, "dragged a little: some pages on");
        drag(stage.content()->width() - from.x() - 5);
        check(stage.app.pageNumber() == 40, "to the edge of the window: the last one");
        check(stage.click(sign) && sheet(stage) == QLatin1String("pages"), "tapped: all of them");
    }

    static void notices()
    {
        const QString path = make(QStringLiteral("One"), 1);
        Stage stage;
        open(stage, path);
        check(stage.app.notice().isEmpty(), "nothing to say");
        QFile::setPermissions(path, QFile::ReadOwner | QFile::ExeOwner);
        stage.app.closeTab(0);
        Q::pump(300);
        open(stage, path);
        if (stage.app.isReadOnly()) {
            check(!stage.app.notice().isEmpty() && !stage.app.noticeAction().isEmpty(), "it can only be read, and what to do");
            shot(stage, "readonly");
            check(stage.click("closeNotice") && stage.app.notice().isEmpty(), "closed");
            stage.app.run(QStringLiteral("document.settings"));
            Q::pump(300);
            check(!stage.in("sheet", "option book/type"), "nothing can be set");
        }
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    static void debug()
    {
        Stage stage;
        open(stage, make(QStringLiteral("One"), 1));
        Q::key(stage, Qt::Key_F10);
        Q::pump(300);
        check(stage.app.isMeasuring() && stage.app.isDebugging() && stage.view()->isBenchmarking(), "F10 measures, and shows it");
        shot(stage, "debug");
        check(stage.app.debugText().contains(QLatin1String("Zoom")), "what the canvas does");
        stage.app.newNotebook(false);
        Q::pump(300);
        check(stage.view()->isBenchmarking(), "in another tab as well");
        Q::key(stage, Qt::Key_F10);
        Q::key(stage, Qt::Key_F12);
        Q::pump(200);
        check(!stage.view()->isBenchmarking() && !stage.app.isDebugging(), "off");
    }

    // ===== How long things take =====

    // ===== Pictures =====

    /// As in LauncherTests::pictures(), of what is new here
    static void pictures()
    {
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
                scenes(QLatin1String(kind.name), kind.size, kind.touch, words);
            }
        }
        QCoreApplication::removeTranslator(&other);
    }

    static void scenes(const QString& kind, QSize size, bool touch, const QString& words)
    {
        const QScopedValueRollback<qint64> often(NotebookHistory::everyMs, 0);
        const QString out = qEnvironmentVariable("SN_TEST_PICTURES");
        const QTemporaryDir folder;
        s_folder = folder.path();
        QGuiApplication::styleHints()->setCursorFlashTime(0);
        Settings::set(Option::welcomed, true);
        Settings::set(Option::restoreTabs, false);
        Settings::set(Option::controlSize, touch ? QStringLiteral("touch") : QStringLiteral("dense"));
        Settings::set(Option::sidebarOpen, true);
        Settings::set(Option::notesFolders, QStringList{s_folder});
        const QString pdf = makePdf(QStringLiteral("Script about linear algebra"), 40);
        makePdf(QStringLiteral("Another"), 3);
        const QString book = make(QStringLiteral("Exercises"), 14), canvas = make(QStringLiteral("Plan"), 0, true);
        {
            // Its PDF is gone afterwards
            Settings::set(Option::copyPdfs, false);
            Stage first(size);
            open(first, s_folder + QStringLiteral("/Another.pdf"));
            first.write({150, 200}, {300, 230});
            first.app.run(QStringLiteral("file.save"));
            Q::pump(300);
            Settings::remove(Option::copyPdfs);
        }
        QFile::rename(s_folder + QStringLiteral("/Another.pdf"), s_folder + QStringLiteral("/elsewhere.pdf"));

        Stage stage(size);
        QSet<QString> told;
        const auto all = [&](const char* what) {
            for (const auto& [style, look] : {std::pair{"material", "light"}, std::pair{"winui", "light"}, std::pair{"adwaita", "dark"}}) {
                if (words != QLatin1String("plain") && qstrcmp(style, "material")) {
                    continue;
                }
                Settings::set(Option::style, QLatin1String(style));
                Settings::set(Option::look, QLatin1String(look));
                Q::pump(200);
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
        const auto run = [&](const char* what, const char* action, int ms = 500) {
            stage.app.run(QLatin1String(action));
            Q::pump(ms);
            check(stage.app.talk().isOpen(), what);
            all(what);
            stage.app.talk().close();
            Q::pump(350);
        };
        const auto sheet = [&](const char* what, const QString& name, const QVariantMap& values = {}) {
            stage.app.talk().open(name, values);
            Q::pump(500);
            all(what);
            stage.app.talk().close();
            Q::pump(350);
        };

        open(stage, book);
        Q::pump(600);
        PagesModel& pages = pagesOf(stage);
        stage.app.goToPage(3);
        pages.toggleBookmark();
        Q::pump(300);
        all("nb-pages");
        stage.app.showOverview();
        Q::pump(900);
        all("nb-overview");
        pages.pick(2);
        pages.pick(5);
        Q::pump(300);
        all("nb-overview-picking");
        pages.stopPicking();
        stage.app.back();
        Q::pump(400);
        pages.pick(2);
        pages.pick(3);
        sheet("nb-move", QStringLiteral("movePages"));
        sheet("nb-copy", QStringLiteral("copyPages"));
        pages.stopPicking();
        run("nb-settings", "document.settings");
        run("nb-layout", "view.page_layout");
        run("nb-handwriting", "ocr.show_sheet");
        stage.app.showLayers();
        Q::pump(400);
        all("nb-layers");
        stage.app.setLayersOpen(false);
        stage.app.talk().close();
        Q::pump(300);
        for (int i = 0; i < 2; ++i) {
            stage.write({150, 200.0 + 40 * i}, {300, 230.0 + 40 * i});
            stage.app.run(QStringLiteral("file.save"));
            stage.notebook()->finishSaving();
            Q::pump(60);
        }
        run("nb-history", "file.history", 1200);
        sheet("nb-give", QStringLiteral("give"), {{QStringLiteral("paths"), QStringList(stage.app.path())}, {QStringLiteral("range"), QStringLiteral("2-3")}});
        stage.app.setPanel(QStringLiteral("more"));
        Q::pump(300);
        all("nb-more");
        stage.app.setPanel({});

        // An object, with its menu
        QImage picture(160, 120, QImage::Format_RGB32);
        picture.fill(QColor(90, 140, 200));
        QGuiApplication::clipboard()->setImage(picture);
        stage.app.run(QStringLiteral("edit.paste"));
        Q::pump(400);
        all("nb-object");
        stage.app.clearSelection();

        open(stage, pdf);
        stage.app.goToPage(2);
        if (QQuickItem* headings = stage.in("sidebar", "choice1")) {
            stage.click(headings);
            Q::pump(300);
            all("nb-headings");
        }
        FindModel& find = part<FindModel>(stage);
        find.setOpen(true);
        find.setText(QStringLiteral("kernel"));
        wait([&] { return find.count() == 40 && !find.isBusy(); });
        find.next();
        Q::pump(300);
        all("nb-find");
        find.setText(QStringLiteral("nowhere"));
        wait([&] { return find.count() == 0 && !find.isBusy(); });
        Q::pump(200);
        all("nb-find-nothing");
        find.setOpen(false);
        Q::pump(300);

        open(stage, s_folder + QStringLiteral("/Another.snb"));
        if (stage.app.notice().isEmpty()) {  // it may have another name
            for (const NotebookInfo& one : NotebookLibrary::instance()->all()) {
                if (one.bundlePath.contains(QLatin1String("Another"))) {
                    open(stage, one.bundlePath);
                }
            }
        }
        check(!stage.app.notice().isEmpty(), "the message about a PDF that is missing");
        all("nb-missing");
        run("nb-pdfs", "document.pdfs");
        stage.app.closeNotice();

        open(stage, canvas);
        all("nb-canvas");
        run("nb-canvas-settings", "document.settings");
        Settings::set(Option::layout, QStringLiteral("pens"));
        open(stage, book);
        Q::pump(400);
        all("nb-pens");
        Settings::remove(Option::layout);
    }

    static void large(int pages)
    {
        SettingsFile settings;
        const QTemporaryDir folder;
        s_folder = folder.path();
        Settings::set(Option::welcomed, true);
        Settings::set(Option::controlSize, QStringLiteral("dense"));
        Settings::set(Option::restoreTabs, false);
        Settings::set(Option::sidebarOpen, true);
        Settings::set(Option::scrollBarPinned, true);
        Settings::set(Option::notesFolders, QStringList{s_folder});
        const QString pdf = makePdf(QStringLiteral("Script"), pages);
        const QString other = make(QStringLiteral("Other"), 3);
        Stage stage({1200, 900});
        const auto ms = [](const char* what, auto run, double most) {
            QElapsedTimer time;
            time.start();
            run();
            const double took = double(time.nsecsElapsed()) / 1e6;
            printf("  %8.1f ms  %s%s\n", took, what, took > most ? "  (more than it should)" : "");
        };
        // How long nothing else could happen while something goes on: input waits that long
        const auto frames = [&](const char* what, auto step, int steps) {
            QElapsedTimer time;
            time.start();
            QList<double> gaps;
            double before = 0.0;
            QTimer ticking;
            QObject::connect(&ticking, &QTimer::timeout, &ticking, [&] {
                const double now = double(time.nsecsElapsed()) / 1e6;
                gaps.append(now - before);
                before = now;
            });
            ticking.start(1);
            double longest = 0.0;
            for (int i = 0; i < steps; ++i) {
                QElapsedTimer one;
                one.start();
                step(i);
                longest = qMax(longest, double(one.nsecsElapsed()) / 1e6);
                Q::pump(16);
            }
            std::sort(gaps.begin(), gaps.end(), std::greater<>());
            printf("  %8.1f ms  a step of %s at most; standing still: longest %.1f, tenth longest %.1f ms\n", longest, what,
                   gaps.value(0), gaps.value(9));
        };
        // On a real screen: how many pictures a second while something moves in each of them
        const auto smooth = [&](const char* what, auto step) {
            constexpr int kMs = 2500;
            QQuickWindow* window = stage.content();
            int shown = 0;
            QList<double> gaps;
            QElapsedTimer time;
            time.start();
            double before = 0.0;
            const auto moving = std::make_unique<QObject>();  // what is still queued goes with it
            QObject::connect(window, &QQuickWindow::frameSwapped, moving.get(), [&] {
                const double now = double(time.nsecsElapsed()) / 1e6;
                gaps.append(now - before);
                before = now;
                step(++shown);
                QuickFrames::of(window)->request();
            }, Qt::QueuedConnection);
            QuickFrames::of(window)->request();
            Q::pump(kMs);
            std::sort(gaps.begin(), gaps.end(), std::greater<>());
            printf("  %8.1f fps  %s; longest %.1f ms, 5 %% longer than %.1f ms\n", shown * 1000.0 / kMs, what, gaps.value(0), gaps.value(gaps.size() / 20));
        };
        setvbuf(stdout, nullptr, _IONBF, 0);
        printf("%d pages\n", pages);
        ms("open", [&] { stage.app.openNotebook(pdf); wait([&] { return stage.view() != nullptr; }); }, 3000);
        Q::pump(1500);
        PagesModel& model = pagesOf(stage);
        DocumentSession* session = stage.view()->session();
        frames("scrolling the pages", [&](int i) { part<ScrollModel>(stage).goAlong(i / 100.0); }, 100);
        frames("going to a page", [&](int i) { stage.app.goToPage(1 + (i * 7919) % pages); }, 60);
        QQuickItem* grid = stage.in("sidebar", "pages");
        frames("scrolling the sidebar", [&](int i) { grid->setProperty("contentY", grid->property("contentHeight").toReal() * i / 110.0); }, 100);
        stage.app.showOverview();
        Q::pump(1000);
        grid = stage.in("sheet", "pages");
        frames("scrolling the overview", [&](int i) { grid->setProperty("contentY", grid->property("contentHeight").toReal() * i / 110.0); }, 100);
        const auto flick = [&](int i) { grid->setProperty("contentY", std::fmod(i * 30.0, qMax(1.0, grid->property("contentHeight").toReal() - grid->height()))); };
        smooth("the overview moves", flick);
        grid->setProperty("contentY", 0);
        Q::pump(500);
        frames("flicking through the overview", [&](int i) { grid->setProperty("contentY", qMin(i * 100.0, grid->property("contentHeight").toReal() / 2)); }, 100);
        stage.app.back();
        Q::pump(500);
        grid = stage.in("sidebar", "pages");
        smooth("the sidebar moves", flick);
        smooth("the pages move", [&](int i) { part<ScrollModel>(stage).goAlong(std::fmod(i * 30.0 / 900.0 / pages, 1.0)); });
        smooth("nothing moves", [](int) {});
        for (const char* sheet : {"pages", "notebook", "layout", "pages"}) {
            ms(qPrintable(QStringLiteral("made: ") + QLatin1String(sheet)), [&] { stage.app.talk().open(QLatin1String(sheet)); }, 30);
            ms("first picture", [&] { Q::pump(1); }, 30);
            stage.app.talk().close();
            Q::pump(400);
        }
        for (const char* sheet : {"notebook", "layout", "pages"}) {
            smooth(sheet, [&](int i) { if (i % 60 == 1) stage.app.talk().open(QLatin1String(sheet)); else if (i % 60 == 31) stage.app.talk().close(); });
            stage.app.talk().close();
            Q::pump(400);
        }
        FindModel& find = part<FindModel>(stage);
        find.setOpen(true);
        QElapsedTimer time;
        time.start();
        frames("searching", [&](int i) { if (i == 0) find.setText(QStringLiteral("kernel")); }, 40);
        wait([&] { return !find.isBusy(); }, 60000);
        printf("  %8lld ms  until all %d matches were found\n", time.elapsed(), find.count());
        ms("to the next match", [&] { find.next(); }, 30);
        frames("going through matches", [&](int) { find.next(); }, 30);
        ms("collecting the marks", [&] { part<ScrollModel>(stage).collect(); }, 30);
        printf("  %d marks\n", int(part<ScrollModel>(stage).marks().size()));
        find.setOpen(false);
        Q::pump(300);
        stage.app.goToPage(pages / 2);
        Q::pump(300);
        ms("a page added", [&] { model.add(pages / 2); }, 30);
        ms("and shown", [&] { Q::pump(1); }, 60);
        ms("undone", [&] { stage.app.run(QStringLiteral("edit.undo")); }, 30);
        ms("moved to the end", [&] { session->movePages({pages / 2}, pages); }, 30);
        ms("undone", [&] { session->undo(); }, 30);
        ms("all pages chosen", [&] { model.pickAll(); }, 30);
        model.stopPicking();
        ms("half of them deleted", [&] {
            QList<int> half;
            for (int i = 0; i < pages / 2; ++i) half.append(i * 2);
            session->deletePages(half);
        }, 1000);
        ms("undone", [&] { session->undo(); }, 1000);
        Q::pump(500);
        ms("a line on a page", [&] { stage.write({700, 400}, {900, 430}); }, 200);
        Q::pump(1000);
        ms("the sheet about the PDFs", [&] { part<PdfsModel>(stage).look(); }, 30);
        ms("saved", [&] { stage.app.run(QStringLiteral("file.save")); stage.notebook()->finishSaving(); }, 1500);
        ms("another notebook", [&] { stage.app.openNotebook(other); Q::pump(1); }, 500);
        ms("back", [&] { stage.app.setTab(0); Q::pump(1); }, 200);
        stage.app.setTab(1);
        Q::pump(300);
        // All pages of a PDF into another notebook
        const std::shared_ptr<Document> source = Document::createForPdf(QStringLiteral("Script"), pdf);
        QStringList all;
        for (int i = 0; i < source->pageCount(); ++i) all.append(source->pageUuidAt(i));
        ms("all of its pages added to it", [&] { stage.view()->session()->importPages(source.get(), all, 1); }, 1500);
        ms("and shown", [&] { Q::pump(1); }, 200);
        ms("undone", [&] { stage.view()->session()->undo(); }, 1000);
    }
};
