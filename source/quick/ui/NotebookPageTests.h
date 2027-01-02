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
#include "QuickCards.h"
#include "QuickInk.h"
#include "QuickTools.h"
#include "QuickWords.h"
#include "QuickOptions.h"
#include "ScrollModel.h"
#include "Shelf.h"
#include "../QuickFrames.h"
#include "../QuickInput.h"
#include "../WordEditor.h"
#include "../../app/Ocr.h"
#include "../../core/BundleSave.h"
#include "../../core/DocumentSession.h"
#include "../../core/NewId.h"
#include "../../library/NotesFolders.h"
#include "../../objects/ImageObject.h"
#include "../../objects/LinkObject.h"
#include "../../objects/TextBoxObject.h"
#include "../../app/AlsoRead.h"
#include "../../app/Remake.h"
#include "../../app/Thorough.h"
#include "../../app/DownloadTests.h"
#include "../../ocr/OcrBench.h"
#include "../../ocr/ReaderFiles.h"
#include "../../strokes/Says.h"
#include "../../text/HandFonts.h"
#include "../../viewport/tools/StrokeTiles.h"

#include <QInputMethod>
#include <QClipboard>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QMimeData>
#include <QScopedValueRollback>
#include <QTemporaryDir>
#include <QTimer>

#include <cmath>
#include <functional>

class NotebookPageTests {
    using Self = NotebookPageTests;
    using Q = QuickHostTests;
    using Stage = AppWindowTests::Stage;
    using Shell = AppShellTests;
    friend class AppDutiesTests;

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
            {"search", search}, {"layers", layers}, {"selection", selection}, {"pasting", pasting}, {"dropping", dropping}, {"map", map}, {"darkness", darkness}, {"oneFinger", oneFinger}, {"shapes", shapes}, {"shapesOnCanvas", shapesOnCanvas},
            {"phone", phone}, {"settings", bookSettings}, {"layout", layout}, {"viewLocks", viewLocks},
            {"handwriting", handwriting}, {"readLanguages", readLanguages}, {"readAlone", readAlone}, {"readOffer", readOffer}, {"fetchThoroughly", fetchThoroughly}, {"fetchThoroughlySmall", fetchThoroughlySmall}, {"chipThoroughly", chipThoroughly}, {"readThoroughly", readThoroughly}, {"aloneThoroughly", aloneThoroughly}, {"inkWords", inkWords}, {"inkWordsPhone", inkWordsPhone}, {"remake", remake}, {"remakeWhole", remakeWhole}, {"remakePhone", remakePhone}, {"pdfs", pdfs},
            {"history", history}, {"exporting", exporting}, {"scrolling", scrolling}, {"notices", notices}, {"debug", debug},
            {"typing", typing}, {"textLooks", textLooks}, {"textFormulas", textFormulas}, {"ownFormulas", ownFormulas}, {"textSteps", textSteps}, {"textLanguages", textLanguages}, {"textFingers", textFingers}, {"textLower", textLower}, {"grabbing", grabbing}, {"textLines", textLines}, {"textLinesPdf", textLinesPdf}, {"textPhone", textPhone}, {"textLinks", textLinks}, {"textElsewhere", textElsewhere},
            {"notes", notes}, {"notesOnWords", notesOnWords}, {"noteLinks", noteLinks}, {"pinned", pinned}, {"pinnedOnCanvas", pinnedOnCanvas}, {"notesPhone", notesPhone},
            {"styles", styles},
        };
        if (const int pages = qEnvironmentVariableIntValue("SN_TEST_PAGES"); pages > 0) {
            large(pages);
            QStandardPaths::setTestModeEnabled(false);
            return Q::s_failures == 0;
        }
        if (qEnvironmentVariableIsSet("SN_TEST_NOTES")) {
            manyNotes(qEnvironmentVariableIntValue("SN_TEST_NOTES"));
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
            ToolState::instance().load();  // a dark system has light pens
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

    // ===== Text =====

    static QList<const TextBoxObject*> boxes(Stage& stage, int page = 0)
    {
        QList<const TextBoxObject*> all;
        const auto from = [&](const Page* on) {
            for (const auto& object : on->objects) {
                if (object->type() == QLatin1String("textbox")) {
                    all += static_cast<const TextBoxObject*>(object.get());
                }
            }
        };
        if (!stage.notebook()->isEdgeless()) {
            from(stage.notebook()->page(page));
        } else {
            for (const auto& at : stage.notebook()->allLoadedTileCoords()) {
                from(stage.notebook()->getTile(at.first, at.second));
            }
        }
        return all;
    }
    static QString words(Stage& stage, int which = 0) { return boxes(stage).value(which) ? boxes(stage).value(which)->plainText() : QStringLiteral("(none)"); }
    static WordEditor& editorOf(Stage& stage) { return static_cast<WordEditor&>(*stage.view()->host().wordEditor()); }
    static QuickWords& wordsOf(Stage& stage) { return part<QuickWords>(stage); }
    static void type(Stage& stage, const QString& text)
    {
        for (const QChar c : text) {
            const bool enter = c == QLatin1Char('\n');
            Q::key(stage, enter ? int(Qt::Key_Return) : int(c.toUpper().unicode()), enter ? QStringLiteral("\r") : QString(c));
        }
    }
    static void combine(Stage& stage, int key, Qt::KeyboardModifiers with = Qt::ControlModifier) { Q::key(stage, key, {}, with); }
    static QPointF middleOf(Stage& stage, const TextBoxObject* box, int page = 0)
    {
        const DocumentViewport& view = *stage.view();
        const QPointF in = stage.notebook()->isEdgeless() ? QPointF() : view.pagePosition(page);
        return view.documentToViewport(in + box->position + QPointF(box->size.width(), box->size.height()) / 2) + Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
    }

    static void typing()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Words"), 2));
        Document& doc = *stage.notebook();
        QuickTools& tools = part<QuickTools>(stage);
        tools.pick(QStringLiteral("text"));
        const QPointF pan = stage.view()->panOffset();
        Q::click(stage, {700, 300});
        Q::pump(150);
        check(wordsOf(stage).isOn() && editorOf(stage).hasFocus(), "a click with the text tool, and one can write");
        {
            // The letters of all tools, and keys that do something to the page otherwise
            const int pagesBefore = doc.pageCount(), layersBefore = doc.page(0)->layerCount();
            const ToolType toolBefore = stage.view()->currentTool();
            type(stage, QStringLiteral("help, move box 123"));
            combine(stage, Qt::Key_E);
            combine(stage, Qt::Key_D, Qt::ControlModifier | Qt::ShiftModifier);
            Q::key(stage, Qt::Key_Home);
            Q::key(stage, Qt::Key_Delete);
            check(wordsOf(stage).isOn() && stage.view()->currentTool() == toolBefore && doc.pageCount() == pagesBefore
                      && doc.page(0)->layerCount() == layersBefore && editorOf(stage).document()->toPlainText() == QLatin1String("elp, move box 123"),
                  "letters are text and no shortcuts, and the page stays as it is");
            combine(stage, Qt::Key_A);
            Q::key(stage, Qt::Key_Delete);
        }
        if (const QInputMethod* keyboard = QGuiApplication::inputMethod(); keyboard->isVisible()) {
            Q::pump(qEnvironmentVariableIntValue("SN_TEST_WAIT"));  // for a picture of the screen
            const QRectF at = keyboard->keyboardRectangle();
            printf("       (a keyboard on the screen: %.0f, %.0f, %.0f x %.0f, the window %d x %d)\n", at.x(), at.y(), at.width(), at.height(),
                   stage.content()->width(), stage.content()->height());
        }
        check(stage.in("textBar", "textBold") && Q::Stage::find(stage.app.root(), QLatin1String("textBar"))->isVisible(), "with a bar");
        type(stage, QStringLiteral("hello world"));
        check(editorOf(stage).content().toPlain() == QLatin1String("hello world"), "letters");
        combine(stage, Qt::Key_Z);
        check(editorOf(stage).content().toPlain().startsWith(QLatin1String("hello")) && wordsOf(stage).isOn(), "undo goes back within the text");
        combine(stage, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        check(editorOf(stage).content().toPlain() == QLatin1String("hello world"), "and redo");
        stage.app.run(QStringLiteral("edit.undo"));
        check(wordsOf(stage).isOn() && editorOf(stage).content().toPlain() != QLatin1String("hello world"), "the button, too");
        stage.app.run(QStringLiteral("edit.redo"));

        stage.app.run(QStringLiteral("file.save"));
        Q::pump(300);
        check(wordsOf(stage).isOn(), "saving doesn't end it");
        type(stage, QStringLiteral("!"));
        Q::key(stage, Qt::Key_Escape);
        Q::pump(QGuiApplication::inputMethod()->isVisible() ? 800 : 100);
        check(stage.view()->panOffset() == pan, "the page has not moved");
        printf("       (%.1f, %.1f before, %.1f, %.1f now)\n", pan.x(), pan.y(), stage.view()->panOffset().x(), stage.view()->panOffset().y());
        check(!wordsOf(stage).isOn() && words(stage) == QLatin1String("hello world!"), "Escape is done, and keeps it");
        check(tools.tool() == QLatin1String("text"), "the text tool is still in hand");
        check(!Q::Stage::find(stage.app.root(), QLatin1String("textBar"))->isVisible(), "the bar is gone");
        stage.app.run(QStringLiteral("edit.undo"));
        check(boxes(stage).isEmpty(), "in the notebook it is one step");
        stage.app.run(QStringLiteral("edit.redo"));
        check(words(stage) == QLatin1String("hello world!"), "there and back");

        Q::click(stage, {700, 600});
        Q::pump(100);
        check(wordsOf(stage).isOn(), "another one");
        Q::click(stage, {700, 700});
        Q::pump(100);
        check(!wordsOf(stage).isOn() && boxes(stage).size() == 1, "nothing written: a click beside it leaves nothing");

        // The app ends while one is about to write
        Q::click(stage, {700, 600});
        Q::pump(100);
        check(wordsOf(stage).isOn() && boxes(stage).size() == 2, "about to write");
        const auto saved = [&](const QString& to) {
            // What an automatic save writes, opened by the next start
            doc.markPageDirty(0);
            check(doc.saveBundle(s_folder + to), "saved meanwhile");
            return Document::loadBundle(s_folder + to);
        };
        if (const std::unique_ptr<Document> next = saved(QStringLiteral("/Ended.snb"))) {
            check(next->page(0) && next->page(0)->objects.size() == 1, "an empty text isn't there at the next start");
        }
        Q::key(stage, Qt::Key_Escape);
        Q::pump(100);

        // Again, with another tool
        tools.pick(QStringLiteral("lasso"));
        Q::pump(50);
        tools.pick(QStringLiteral("pen"));
        const QPointF at = middleOf(stage, boxes(stage).first());
        const qsizetype strokes = Q::strokes(doc);
        Q::touch(stage, at);
        check(stage.view()->hasSelectedObjects() && !wordsOf(stage).isOn(), "a tap with a finger chooses it, whatever is in hand");
        Q::touch(stage, at);
        Q::pump(100);
        check(wordsOf(stage).isOn() && Q::strokes(doc) == strokes, "another one, and one can write");
        combine(stage, Qt::Key_End);
        type(stage, QStringLiteral(" more"));
        Q::pump(50);
        check(stage.app.back() && !wordsOf(stage).isOn() && words(stage) == QLatin1String("hello world! more"), "Back is done as well");
        stage.app.run(QStringLiteral("edit.undo"));
        check(words(stage) == QLatin1String("hello world!"), "undone is what was written this time");

        // An input method: what it composes isn't text yet, but isn't lost either
        stage.view()->putDownSelection();
        tools.pick(QStringLiteral("text"));
        Q::click(stage, {700, 600});
        Q::pump(100);
        QInputMethodEvent composing(QStringLiteral("ni hao"), {});
        QCoreApplication::sendEvent(stage.content()->activeFocusItem(), &composing);
        Q::pump(50);
        QInputMethodEvent chosen;
        chosen.setCommitString(QString::fromUtf8("\u4f60\u597d"));
        QCoreApplication::sendEvent(stage.content()->activeFocusItem(), &chosen);
        check(editorOf(stage).content().toPlain() == QString::fromUtf8("\u4f60\u597d"), "composed");
        {
            // It looks as it will: large in a heading, also in one that is still empty
            WordEditor& editor = editorOf(stage);
            editor.act(QStringLiteral("text.heading_1"));
            type(stage, QStringLiteral("\n"));
            editor.act(QStringLiteral("text.heading_1"));
            const auto wide = [&](bool composed) {
                QInputMethodEvent word(composed ? QStringLiteral("wide") : QString(), {});
                word.setCommitString(composed ? QString() : QStringLiteral("wide"));
                QCoreApplication::sendEvent(stage.content()->activeFocusItem(), &word);
                Q::pump(50);
                return editor.document()->lastBlock().layout()->lineAt(0).naturalTextWidth();
            };
            const qreal before = wide(true), after = wide(false);
            check(before > 20 && qAbs(before - after) < 1.0, "a heading is as large while it is composed");
            if (qAbs(before - after) >= 1.0) printf("       %.1f and %.1f wide\n", before, after);
            editor.setItalic(true);
            editor.setBold(true);
            wide(true);
            const auto formats = editor.document()->lastBlock().layout()->formats();
            check(!formats.isEmpty() && formats.first().format.fontItalic(), "with what was chosen for it");
            combine(stage, Qt::Key_A);
            QInputMethodEvent again;
            again.setCommitString(QString::fromUtf8("\u4f60\u597d"));
            QCoreApplication::sendEvent(stage.content()->activeFocusItem(), &again);
            editor.act(QStringLiteral("text.no_heading"));
            check(editor.content().toPlain() == QString::fromUtf8("\u4f60\u597d"), "written over");
        }
        QInputMethodEvent open(QStringLiteral("ma"), {});
        QCoreApplication::sendEvent(stage.content()->activeFocusItem(), &open);
        Q::pump(50);
        Q::click(stage, {700, 750});
        Q::pump(100);
        check(boxes(stage).size() == 2 && !wordsOf(stage).isOn() && words(stage, 1).startsWith(QString::fromUtf8("\u4f60\u597d")), "left while composing: what was chosen stays");
        printf("       %s\n", qPrintable(words(stage, 1)));

        // Kept while one is still writing
        Q::click(stage, middleOf(stage, boxes(stage).first()));
        Q::pump(100);
        if (!wordsOf(stage).isOn()) {
            Q::click(stage, middleOf(stage, boxes(stage).first()));
            Q::pump(100);
        }
        combine(stage, Qt::Key_End);
        type(stage, QStringLiteral("?"));
        doc.clearModified();
        check(wait([&] { return words(stage) == QLatin1String("hello world!?"); }, 3500) && wordsOf(stage).isOn(), "after a moment it is on the page, and will be saved");
        type(stage, QStringLiteral("!"));
        stage.app.goToPage(2);
        Q::pump(400);
        type(stage, QStringLiteral("x"));
        Q::pump(500);
        check(wordsOf(stage).isOn() && editorOf(stage).content().toPlain() == QLatin1String("hello world!?!x"), "gone away from, it still has the keyboard");
        const QRectF caret = editorOf(stage).caret();
        check(stage.app.pageNumber() == 1, "the first page again");
        check(caret.top() > 50 && caret.bottom() < 800, "and writing brings it back into view");
        Q::key(stage, Qt::Key_Escape);
        combine(stage, Qt::Key_Z);
        check(words(stage) == QLatin1String("hello world!"), "all of that is one step");
        const std::unique_ptr<Document> loaded = [&] {
            stage.app.run(QStringLiteral("file.save"));
            Q::pump(500);
            return Document::loadBundle(s_folder + QStringLiteral("/Words.snb"));
        }();
        check(loaded && loaded->page(0) && loaded->page(0)->objects.size() == 2, "saved");
    }

    static void textLooks()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Words"), 1));
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        Q::click(stage, {600, 200});
        Q::pump(150);
        const auto at = [&](int i) { const auto all = editorOf(stage).content().paragraphs(); return i < all.size() ? all[i] : TextParagraph(); };
        const auto count = [&] { return editorOf(stage).content().paragraphs().size(); };
        const auto look = [&](const char* name) { return wordsOf(stage).lookOf(QStringLiteral("typing")).value(QLatin1String(name)); };
        type(stage, QStringLiteral("a "));
        stage.click("textBar", "textBold");
        check(editorOf(stage).hasFocus() && look("bold").toBool(), "bold for what comes, and the keyboard stays");
        type(stage, QStringLiteral("b"));
        combine(stage, Qt::Key_B);
        type(stage, QStringLiteral(" c"));
        check(at(0).pieces.size() == 3 && at(0).pieces[1].bold && !at(0).pieces[2].bold, "one word is bold");
        type(stage, QStringLiteral("\n# Title\ntext"));
        check(at(1).heading == 1 && at(1).pieces.first().text == QLatin1String("Title") && at(2).heading == 0, "# and a space is a heading, for one line");
        type(stage, QStringLiteral("\n- one\ntwo"));
        check(at(3).list == TextParagraph::List::Points && at(4).list == TextParagraph::List::Points, "- and a space is a list, that goes on");
        Q::key(stage, Qt::Key_Tab);
        check(at(4).indent == 1, "Tab makes it deeper");
        type(stage, QStringLiteral("\n\n\nafter"));
        check(at(count() - 1).list == TextParagraph::List::No && at(count() - 1).indent == 0, "Enter twice leaves it, step by step");
        const auto before = count();
        type(stage, QStringLiteral("\n1. x\ny"));
        check(at(before).list == TextParagraph::List::Numbers && at(before + 1).list == TextParagraph::List::Numbers, "numbers");
        stage.click("textBar", "textList");
        Q::pump(200);
        check(stage.app.panel() == QLatin1String("textList") && stage.click("textListMenu", "entry2"), "a menu of lists");
        check(at(before + 1).list == TextParagraph::List::Boxes && editorOf(stage).hasFocus() && stage.app.panel().isEmpty(), "with boxes to tick");
        Q::key(stage, Qt::Key_Home);
        Q::key(stage, Qt::Key_Backspace);
        check(at(before + 1).list == TextParagraph::List::No && count() == before + 2, "Backspace at the start takes the box away first");
        combine(stage, Qt::Key_End);
        stage.click("textBar", "textStyle");
        Q::pump(200);
        check(stage.click("textStyleMenu", "entry2") && at(before + 1).heading == 2, "a heading from the menu");
        stage.click("textBar", "textAlign");
        Q::pump(200);
        check(stage.click("textAlignMenu", "entry1") && at(before + 1).align == TextAlignment::Center, "in the middle");
        combine(stage, Qt::Key_Left, Qt::ControlModifier | Qt::ShiftModifier);
        check(look("marked").toBool(), "a word is marked");
        stage.click("textBar", "textColor");
        Q::pump(200);
        check(stage.click("textColorMenu", "color #da4453") && at(before + 1).pieces.first().color == QColor(QStringLiteral("#da4453")), "red");
        stage.click("textBar", "textColor");
        Q::pump(200);
        check(stage.click("textColorMenu", "background #fff59d") && at(before + 1).pieces.first().background == QColor(QStringLiteral("#fff59d")), "on yellow");
        stage.click("textBar", "textColor");
        Q::pump(200);
        check(stage.click("textColorMenu", "color other") && sheet(stage) == QLatin1String("color"), "any other colour");
        Q::pump(300);
        stage.click("sheet", "color20");
        stage.app.back();
        Q::pump(400);
        check(at(before + 1).pieces.first().color == QColor(QStringLiteral("#4527a0")) && wordsOf(stage).isOn() && editorOf(stage).hasFocus(), "and then one goes on writing");
        stage.click("textBar", "textStyle");
        Q::pump(200);
        stage.click("textStyleMenu", "entry6");
        Q::pump(400);
        check(sheet(stage) == QLatin1String("letters") && look("marked").toBool(), "fonts and sizes");
        wordsOf(stage).change(QStringLiteral("typing"), QStringLiteral("size"), 32);
        check(at(before + 1).pieces.first().size == 32, "larger");
        stage.click("sheet", "font");
        Q::pump(500);
        check(sheet(stage) == QLatin1String("font") && stage.in("sheets", "fonts"), "the fonts");
        stage.app.back();
        Q::pump(300);
        stage.app.back();
        Q::pump(400);

        // Copied and pasted, as it is and as words
        combine(stage, Qt::Key_A);
        combine(stage, Qt::Key_C);
        const QMimeData* data = QGuiApplication::clipboard()->mimeData();
        check(data && data->hasHtml() && data->text().contains(QLatin1String("Title")) && data->hasFormat(QLatin1String(WordEditor::kMime)), "copied for others, too");
        const StyledText whole = editorOf(stage).content();
        combine(stage, Qt::Key_V);
        check(editorOf(stage).content() == whole, "pasted over itself it is the same");
        combine(stage, Qt::Key_A);
        combine(stage, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        check(at(1).heading == 0 && at(1).pieces.first().text.contains(QLatin1String("Title")), "or only the words");
        combine(stage, Qt::Key_Z);
        check(editorOf(stage).content() == whole, "undo");
        auto* html = new QMimeData;
        html->setHtml(QStringLiteral("<h2>Far</h2><p>from <b>there</b></p><script>x()</script>"));
        QGuiApplication::clipboard()->setMimeData(html);
        combine(stage, Qt::Key_End);
        type(stage, QStringLiteral("\n"));
        combine(stage, Qt::Key_V);
        const auto pasted = editorOf(stage).content().toPlain();
        check(pasted.contains(QLatin1String("Far")) && pasted.contains(QLatin1String("from there")) && !pasted.contains(QLatin1String("x()")), "from a browser");
        const StyledText last = editorOf(stage).content();
        Q::key(stage, Qt::Key_Escape);
        Q::pump(100);
        check(boxes(stage).size() == 1 && boxes(stage).first()->asStyled() == last, "it is on the page like that");

        // The whole box, not opened
        Q::pump(200);
        stage.view()->putDownSelection();
        Q::pump(50);
        part<QuickTools>(stage).pick(QStringLiteral("pen"));
        Q::touch(stage, middleOf(stage, boxes(stage).first()));
        Q::pump(200);
        check(stage.click("selection", "others") && stage.click("selectionMore", "entry0") && sheet(stage) == QLatin1String("letters"), "how a box looks, from its menu");
        Q::pump(400);
        stage.click("sheet", "border");
        check(boxes(stage).first()->showBorder, "with a frame");
        stage.click("sheet", "background #bbdefb");
        check(boxes(stage).first()->backgroundColor.rgb() == QColor(QStringLiteral("#bbdefb")).rgb() && boxes(stage).first()->backgroundColor.alpha() > 0, "on blue");
        wordsOf(stage).change(QStringLiteral("box"), QStringLiteral("size"), 24);
        check(boxes(stage).first()->textBase().size == 24 && !boxes(stage).first()->asStyled().isNull(), "all of it larger");
        stage.app.back();
        Q::pump(400);
        stage.app.run(QStringLiteral("edit.undo"));
        stage.app.run(QStringLiteral("edit.undo"));
        stage.app.run(QStringLiteral("edit.undo"));
        check(!boxes(stage).first()->showBorder && boxes(stage).first()->asStyled() == last, "each a step");
    }

    static void textFormulas()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Words"), 1));
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        Q::click(stage, {600, 200});
        Q::pump(150);
        WordEditor& editor = editorOf(stage);
        const auto text = [&] { return editor.content().toPlain(); };
        const auto now = [&] { return editor.document()->toPlainText(); };       // letter by letter
        const auto kinds = [&] {
            QString all;
            const StyledText content = editor.content();
            for (const TextParagraph& p : content.paragraphs()) {
                for (const TextPiece& piece : p.pieces) {
                    all += piece.formula == TextPiece::Formula::No ? QLatin1Char('-') : piece.formula == TextPiece::Formula::Line ? QLatin1Char('l') : QLatin1Char('o');
                }
                all += QLatin1Char('/');
            }
            return all;
        };
        const auto shows = [&](const char* what, bool ok) {
            check(ok, what);
            if (!ok) printf("       now \"%s\", means \"%s\", %s, at %d\n", qPrintable(now()), qPrintable(text()), qPrintable(kinds()), editor.input()->property("cursorPosition").toInt());
        };
        const QString sign(QChar::ObjectReplacementCharacter);

        // Typed as in Markdown
        type(stage, QStringLiteral("so $x^2$"));
        shows("$x^2$ is a formula at its last sign", now() == QStringLiteral("so ") + sign && kinds() == QLatin1String("-l/"));
        type(stage, QStringLiteral(" is"));
        shows("words go on behind it", now() == QStringLiteral("so ") + sign + QStringLiteral(" is") && kinds() == QLatin1String("-l-/"));
        for (int i = 0; i < 3; ++i) {
            combine(stage, Qt::Key_Z);
        }
        shows("undone it is what was typed", now().startsWith(QLatin1String("so $x^2")) && kinds() == QLatin1String("-/"));
        for (int i = 0; i < 3; ++i) {
            combine(stage, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        }
        shows("and again", kinds() == QLatin1String("-l-/") && text() == QLatin1String("so $x^2$ is"));
        type(stage, QStringLiteral("\n5$ and 6$ or $5$"));
        shows("money is none", kinds() == QLatin1String("-l-/-/"));
        type(stage, QStringLiteral("\n$$\\frac{a}{b}$$"));
        shows("with two it is a large one", kinds() == QLatin1String("-l-/-/o/"));

        // In and out with the keys
        Q::key(stage, Qt::Key_Left);
        shows("Left goes into it", now().endsWith(QLatin1String("$$\\frac{a}{b}$$")) && editor.inFormula());
        check(kinds() == QLatin1String("-l-/-/o/"), "which changes nothing");
        QQuickItem* tools = stage.in("textBar", "formulaTools");
        check(tools && tools->isVisible() && !stage.in("textBar", "textStyle")->isVisible(), "the bar has other buttons");
        Q::pump(50);
        QQuickItem* preview = Q::Stage::find(stage.app.root(), QLatin1String("formulaPreview"));
        check(preview && preview->isVisible() && preview->height() > 40, "one sees what it will be");
        const auto onText = [&] { return preview->mapRectToScene(QRectF(0, 0, preview->width(), preview->height())).intersects(editor.caret()); };
        check(!onText(), "without being on what one writes");
        for (const char* panel : {"signGreek", "signMore"}) {
            stage.click("textBar", panel);
            Q::pump(300);
            const QQuickItem* signs = Q::Stage::find(stage.app.root(), QLatin1String(panel == QLatin1String("signMore") ? "signsMore" : "signsGreek"));
            const auto placeOf = [](const QQuickItem* item) { return item->mapRectToScene(QRectF(0, 0, item->width(), item->height())); };
            check(signs->isVisible() && preview->isVisible() && !placeOf(signs).intersects(placeOf(preview))
                      && !placeOf(preview).intersects(placeOf(stage.in("textBar", "formulaTools")->parentItem())), "also while one looks for a sign");
            stage.click("textBar", panel);
            Q::pump(200);
        }
        Q::key(stage, Qt::Key_Left);
        type(stage, QStringLiteral("+c"));
        shows("written on", text().endsWith(QLatin1String("$$\\frac{a}{b+c}$$")));
        Q::key(stage, Qt::Key_Right);
        check(editor.inFormula(), "at its end one is still in it");
        Q::key(stage, Qt::Key_Right);
        shows("Right leaves it", now().endsWith(sign) && !editor.inFormula());
        Q::key(stage, Qt::Key_Backspace);
        shows("Backspace goes into it, too", editor.inFormula() && text().endsWith(QLatin1String("$$\\frac{a}{b+c}$$")));
        for (int i = 0; i < 4; ++i) {
            Q::key(stage, Qt::Key_Backspace);
        }
        shows("until it can't be read", text().endsWith(QLatin1String("$$\\frac{a}{$$")));
        check(!preview->isVisible(), "then there is nothing to be seen");
        Q::key(stage, Qt::Key_Return);
        shows("Enter leaves it; it stays as it was typed", now().endsWith(QLatin1String("$$\\frac{a}{$$")) && !editor.inFormula() && kinds().endsWith(QLatin1String("o/")));
        type(stage, QStringLiteral(" x"));
        shows("what follows is no part of it", kinds().endsWith(QLatin1String("o-/")));
        for (int i = 0; i < 2; ++i) {
            combine(stage, Qt::Key_Z);
        }
        combine(stage, Qt::Key_End);

        // With the buttons
        type(stage, QStringLiteral("\nhence "));
        check(stage.click("textBar", "textFormula") && editor.inFormula() && editor.hasFocus(), "a button begins one");
        shows("empty it is nothing", kinds().endsWith(QLatin1String("/-/")) && now().endsWith(QLatin1String("hence $$")));
        check(stage.click("textBar", "signFraction"), "a fraction");
        type(stage, QStringLiteral("1"));
        const auto next = [&] { return stage.in("textBar", "signNext")->property("available").toBool(); };
        check(next() && stage.click("textBar", "signNext"), "next");
        type(stage, QStringLiteral("n"));
        shows("filled in one after the other", text().endsWith(QLatin1String("hence $\\frac{1}{n}$")));
        check(next() && stage.click("textBar", "signNext") && editor.inFormula() && !next(), "then behind the fraction, and there is no next");
        stage.click("textBar", "signNext");
        check(editor.inFormula(), "which does nothing");
        stage.click("textBar", "signPower");
        type(stage, QStringLiteral("2"));
        Q::key(stage, Qt::Key_Tab);
        shows("Tab leaves it when all is filled", text().endsWith(QLatin1String("hence $\\frac{1}{n}^{2}$")) && !editor.inFormula());
        type(stage, QStringLiteral(" "));
        combine(stage, Qt::Key_M);
        stage.click("textBar", "signGreek");
        Q::pump(250);
        check(stage.app.panel() == QLatin1String("signsGreek") && stage.click("signsGreek", "sign \\omega ") && editor.hasFocus(), "a Greek letter");
        check(stage.app.panel() == QLatin1String("signsGreek"), "one could take another one");
        stage.click("textBar", "signMore");
        Q::pump(250);
        check(stage.click("signsMore", "sign \\le "), "a sign");
        type(stage, QStringLiteral("3$"));
        shows("the dollar ends it", text().endsWith(QLatin1String("$\\omega \\le 3$")) && !editor.inFormula());
        check(stage.app.panel().isEmpty(), "and closes the signs");

        // Words that are there become one, and a chosen part goes into a sign
        type(stage, QStringLiteral(" a+b"));
        for (int i = 0; i < 3; ++i) {
            Q::key(stage, Qt::Key_Left, {}, Qt::ShiftModifier);
        }
        combine(stage, Qt::Key_M);
        shows("chosen words become one", text().endsWith(QLatin1String(" $a+b$")) && editor.inFormula());
        for (int i = 0; i < 3; ++i) {
            Q::key(stage, Qt::Key_Left, {}, Qt::ShiftModifier);
        }
        stage.click("textBar", "signRoot");
        shows("around what is chosen", text().endsWith(QLatin1String(" $\\sqrt{a+b}$")));
        combine(stage, Qt::Key_Z);
        shows("a step back in it", text().endsWith(QLatin1String(" $a+b$")) && editor.inFormula());
        combine(stage, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        shows("and forth", text().endsWith(QLatin1String(" $\\sqrt{a+b}$")) && editor.inFormula());
        wordsOf(stage).change(QStringLiteral("typing"), QStringLiteral("color"), QStringLiteral("#da4453"));
        check(editor.content().paragraphs().last().pieces.last().color == QColor(QStringLiteral("#da4453")), "it has one colour");
        auto* data = new QMimeData;
        data->setText(QStringLiteral("$+\\pi$"));
        QGuiApplication::clipboard()->setMimeData(data);
        combine(stage, Qt::Key_End);
        shows("End leaves it", !editor.inFormula());
        Q::key(stage, Qt::Key_Left);
        combine(stage, Qt::Key_V);
        shows("pasted into it", text().endsWith(QLatin1String("$\\sqrt{a+b}+\\pi$")));

        // The mouse
        const StyledText last = editor.content();
        combine(stage, Qt::Key_Home);
        check(!editor.inFormula(), "elsewhere it is drawn");
        const auto middleOf = [&](int position) {
            QRectF a, b;
            QMetaObject::invokeMethod(editor.input(), "positionToRectangle", Q_RETURN_ARG(QRectF, a), Q_ARG(int, position));
            QMetaObject::invokeMethod(editor.input(), "positionToRectangle", Q_RETURN_ARG(QRectF, b), Q_ARG(int, position + 1));
            return editor.input()->mapToScene(QPointF((a.left() + b.left()) / 2, a.center().y()));
        };
        const auto nth = [&](int n) { int at = -1; while (n-- >= 0) at = int(now().indexOf(sign, at + 1)); return at; };
        Q::click(stage, middleOf(nth(0)));
        shows("a click opens it", editor.inFormula() && editor.latex() == QLatin1String("x^2"));
        Q::click(stage, middleOf(nth(1)));
        shows("a click on another one", editor.inFormula() && editor.latex() != QLatin1String("x^2"));
        Q::touch(stage, middleOf(nth(0)));
        Q::pump(100);
        shows("a finger, too", editor.inFormula() && editor.latex() == QLatin1String("x^2"));
        check(editor.content() == last, "all that has changed nothing");
        combine(stage, Qt::Key_M);
        combine(stage, Qt::Key_M);
        type(stage, QStringLiteral("  "));
        Q::key(stage, Qt::Key_Return);
        shows("an empty one leaves nothing", !editor.inFormula() && editor.content() == last);

        // Lines that become higher move what is below
        const qreal height = editor.height();
        combine(stage, Qt::Key_End);
        type(stage, QStringLiteral(" $\\begin{matrix}a\\\\b\\\\c\\end{matrix}$"));
        shows("a high one makes its line higher", editor.height() > height + 8);
        const StyledText end = editor.content();
        Q::key(stage, Qt::Key_Escape);
        Q::pump(100);
        check(boxes(stage).size() == 1 && boxes(stage).first()->asStyled() == end, "it is on the page like that");
        check(qAbs(boxes(stage).first()->size.height() - editor.height()) < 30, "as high as it was");
        stage.app.run(QStringLiteral("edit.undo"));
        check(boxes(stage).isEmpty(), "in the notebook it is one step");
        stage.app.run(QStringLiteral("edit.redo"));

        // Left in the middle of one
        Q::click(stage, Self::middleOf(stage, boxes(stage).first()));
        Q::pump(100);
        if (!wordsOf(stage).isOn()) {
            Q::click(stage, Self::middleOf(stage, boxes(stage).first()));
            Q::pump(100);
        }
        combine(stage, Qt::Key_End);
        combine(stage, Qt::Key_M);
        type(stage, QStringLiteral("e=mc^2"));
        Q::click(stage, {700, 780});
        Q::pump(150);
        check(!wordsOf(stage).isOn() && words(stage).contains(QLatin1String("$e=mc^2$")), "left while one is written: it is one");
    }

    /// `$$`: a line of its own in the middle, however it is typed
    static void ownFormulas()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Words"), 1));
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        Q::click(stage, {600, 200});
        Q::pump(150);
        WordEditor& editor = editorOf(stage);
        const QString sign(QChar::ObjectReplacementCharacter), soft(QChar::LineSeparator);
        const auto now = [&] { return editor.document()->toPlainText(); };  // a line break is \n, too
        const auto at = [&] { return editor.input()->property("cursorPosition").toInt(); };
        const auto centered = [&] {
            QString all;
            for (QTextBlock block = editor.document()->begin(); block.isValid(); block = block.next()) {
                all += block.blockFormat().alignment().testFlag(Qt::AlignHCenter) ? QLatin1Char('c') : QLatin1Char('-');
            }
            return all;
        };
        const auto shows = [&](const char* what, const QString& text, const QString& middle, int cursor = -1) {
            const bool ok = now() == text && centered() == middle && (cursor < 0 || at() == cursor);
            check(ok, what);
            if (!ok) printf("       now \"%s\", centered %s, at %d\n", qPrintable(now()), qPrintable(centered()), at());
        };
        const auto clear = [&] {
            combine(stage, Qt::Key_A);
            Q::key(stage, Qt::Key_Backspace);
            Q::key(stage, Qt::Key_Backspace);  // a list ends, too
            check(now().isEmpty(), "nothing is left");
        };

        type(stage, QStringLiteral("so $$\\frac{a}{b}$$"));
        shows("behind words it goes below them", QStringLiteral("so\n") + sign, QStringLiteral("-c"), 4);
        type(stage, QStringLiteral(" and"));
        shows("what follows is below it", QStringLiteral("so\n") + sign + QStringLiteral("\nand"), QStringLiteral("-c-"), 8);
        for (int i = 0; i < 3; ++i) {
            Q::key(stage, Qt::Key_Left);
        }
        Q::key(stage, Qt::Key_Backspace);
        check(editor.inFormula() && editor.isFormulaOwn(), "Backspace below it goes into it");
        combine(stage, Qt::Key_M);
        clear();

        type(stage, QStringLiteral("$$\n\\frac{a}{b}\n- c\n$$"));
        shows("over several lines", sign, QStringLiteral("c"), 1);
        check(editor.content().paragraphs().first().pieces.first().text == QLatin1String("\\frac{a}{b} - c"), "with all that is in them");
        combine(stage, Qt::Key_Z);
        check(now().contains(QLatin1String("\\frac{a}{b}\n- c")), "one step back it is as typed");
        combine(stage, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        shows("and again", sign, QStringLiteral("c"));
        clear();

        type(stage, QStringLiteral("$$ x^2 $$"));
        shows("with spaces inside", sign, QStringLiteral("c"));
        clear();
        type(stage, QStringLiteral("$$\n\na\n$$"));
        check(!now().contains(sign), "an empty line ends it, as in LaTeX");
        clear();
        type(stage, QStringLiteral("a $$5$$ b"));
        check(!now().contains(sign), "an amount is none");
        clear();

        type(stage, QStringLiteral("- so $$x^2$$ and"));
        shows("in a list it stays in its item", QStringLiteral("so\n") + sign + QStringLiteral("\nand"), QStringLiteral("-"));
        check(editor.content().paragraphs().size() == 1, "which is one paragraph");
        clear();

        // The button
        type(stage, QStringLiteral("so $x^2$ is"));
        for (int i = 0; i < 4; ++i) {
            Q::key(stage, Qt::Key_Left);
        }
        check(editor.inFormula() && !editor.isFormulaOwn(), "among the words");
        const auto on = [&] { return stage.in("textBar", "formulaOwn")->property("on").toBool(); };
        check(!on() && stage.click("textBar", "formulaOwn") && editor.inFormula() && editor.isFormulaOwn() && on(), "the button makes it a large one");
        shot(stage, "ownFormula");
        check(editor.latex() == QLatin1String("x^2"), "of the same signs");
        combine(stage, Qt::Key_M);
        shows("then it has its line", QStringLiteral("so\n") + sign + QStringLiteral("\nis"), QStringLiteral("-c-"));
        clear();
        type(stage, QStringLiteral("$$x^2$$"));
        Q::key(stage, Qt::Key_Left);
        stage.click("textBar", "formulaOwn");
        combine(stage, Qt::Key_M);
        shows("and back", sign, QStringLiteral("-"));
        clear();

        // Aligned by hand it stays there
        type(stage, QStringLiteral("$$x^2$$"));
        const auto isAt = [&](Qt::AlignmentFlag side) { return editor.document()->begin().blockFormat().alignment().testFlag(side); };
        editor.act(QStringLiteral("text.right"));
        check(isAt(Qt::AlignRight), "one's own alignment wins");
        editor.act(QStringLiteral("text.left"));
        check(isAt(Qt::AlignLeft) && editor.content().paragraphs().first().align == TextAlignment::Left, "also to the left, where words are anyway");
        editor.act(QStringLiteral("text.center"));
        check(isAt(Qt::AlignHCenter) && !editor.content().paragraphs().first().align, "the middle is nothing special");
        clear();

        // Pasted
        const auto paste = [&](const char* text) {
            auto* data = new QMimeData;
            data->setText(QString::fromUtf8(text));
            QGuiApplication::clipboard()->setMimeData(data);
            combine(stage, Qt::Key_V);
        };
        paste("so $$\\frac{a}{b}$$ and $c_{1}$");
        shows("pasted", QStringLiteral("so\n") + sign + QStringLiteral("\nand ") + sign, QStringLiteral("-c-"));
        clear();
        paste("export A=$HOME:$PATH");
        shows("a script stays one", QStringLiteral("export A=$HOME:$PATH"), QStringLiteral("-"));
        const StyledText end = editor.content();
        Q::key(stage, Qt::Key_Escape);
        Q::pump(100);
        check(boxes(stage).size() == 1 && boxes(stage).first()->asStyled() == end, "it is on the page like that");
    }

    /// Everything mixed, and undo and redo over anything one can do to it.
    static void textSteps()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Words"), 1));
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        Q::click(stage, {600, 200});
        Q::pump(150);
        WordEditor& editor = editorOf(stage);
        QRandomGenerator r(qEnvironmentVariableIntValue("SN_TEST_SEED") + 11);
        const QStringList parts{"word ", "a", "$x_1$", " ", "\n", "- ", "# ", "**b**", "$", "\\frac", "{", "}", "1", "www.a.de ", "\n\n", "$$x^2$$", "$$", "$$\n"};
        const QStringList acts{"text.bold", "text.points", "text.heading_2", "text.formula", "text.boxes", "text.deeper", "text.less_deep", "text.plain", "text.center", "text.formula_own"};
        const QStringList signs{"\\frac{|}{}", "^{|}", "\\sqrt{|}", "\\alpha "};
        QStringList done;
        int wrong = 0;
        for (int round = 0; round < 6; ++round) {
            const StyledText first = editor.content();
            for (int i = 0; i < 60; ++i) {
                const int what = r.bounded(100);
                QString did;
                done.append(QStringLiteral("[%1]").arg(editor.document()->toPlainText()));
                if (what < 45) {
                    did = parts[r.bounded(int(parts.size()))];
                    for (const QChar c : did) {
                        Q::key(stage, c == QLatin1Char('\n') ? int(Qt::Key_Return) : int(c.toUpper().unicode()), c == QLatin1Char('\n') ? QStringLiteral("\r") : QString(c));
                    }
                } else if (what < 70) {
                    const int keys[] = {Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Home, Qt::Key_End, Qt::Key_Backspace, Qt::Key_Delete, Qt::Key_Tab};
                    const int key = keys[r.bounded(8)];
                    did = QString::number(key, 16);
                    Q::key(stage, key, {}, key < Qt::Key_Home || r.bounded(3) || key == Qt::Key_Backspace || key == Qt::Key_Delete ? Qt::NoModifier : Qt::ShiftModifier);
                } else if (what < 85) {
                    did = acts[r.bounded(int(acts.size()))];
                    editor.act(did);
                } else if (what < 95) {
                    did = signs[r.bounded(int(signs.size()))];
                    editor.insertLatex(did);
                } else {
                    did = QStringLiteral("undo");
                    editor.undo();
                }
                done.append(did);
                done = done.mid(qMax<qsizetype>(0, done.size() - 12));
                if (!wordsOf(stage).isOn()) {
                    check(false, qPrintable(QStringLiteral("still open after ") + done.join(QLatin1Char(' '))));
                    return;
                }
                // What is shown is what is stored: drawn anew it is the same
                const StyledText now = editor.content();
                QTextDocument again;
                now.fill(again, editor.base());
                if (StyledText::of(again) != now) {
                    if (!wrong++) printf("       after %s: %s\n", qPrintable(did), qPrintable(now.toPlain()));
                }
            }
            type(stage, QStringLiteral("a"));  // from here nothing goes forth
            const StyledText last = editor.content();
            int back = 0, forth = 0;
            while (editor.canUndo() && back < 400) {
                editor.undo();
                ++back;
            }
            const bool atStart = round > 0 || editor.content().isEmpty();
            while (editor.canRedo() && forth < 400) {
                editor.redo();
                ++forth;
            }
            if (!atStart || editor.content() != last || back != forth) {
                printf("       round %d: %d back, %d forth\n       \"%s\"\n       \"%s\"\n", round, back, forth, qPrintable(last.toPlain()), qPrintable(editor.content().toPlain()));
                ++wrong;
            }
            if (!wordsOf(stage).isOn()) {
                check(false, "still open");
                return;
            }
        }
        check(wrong == 0, "back to the start and forth again, whatever was done");
    }

    /// Whatever one writes in, and wherever the page goes meanwhile
    static void textLanguages()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Words"), 6));
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        Q::click(stage, {600, 200});
        Q::pump(150);
        WordEditor& editor = editorOf(stage);
        const auto compose = [&](const QString& first, const QString& chosen) {
            QInputMethodEvent composing(first, {});
            QCoreApplication::sendEvent(stage.content()->activeFocusItem(), &composing);
            Q::pump(30);
            QInputMethodEvent commit;
            commit.setCommitString(chosen);
            QCoreApplication::sendEvent(stage.content()->activeFocusItem(), &commit);
            Q::pump(30);
        };
        const QString lines[] = {QString::fromUtf8("速度等于距离除以时间"), QString::fromUtf8("日本語のテキスト、カタカナ"), QString::fromUtf8("مرحبا بالعالم 123"),
                                 QString::fromUtf8("👍🏽 👨‍👩‍👧 é ñ ß"), QString::fromUtf8("ภาษาไทย हिन्दी 한국어")};
        QString all;
        for (const QString& line : lines) {
            if (!all.isEmpty()) {
                type(stage, QStringLiteral("\n"));
                all += QLatin1Char('\n');
            }
            compose(line.left(2), line);
            all += line;
            if (line == lines[2]) {
                check(editor.document()->lastBlock().textDirection() == Qt::RightToLeft && editor.caret().right() < editor.box().right() - 40, "Arabic goes from right to left");
                const qreal before = editor.caret().x();
                type(stage, QString::fromUtf8("ه"));
                check(editor.caret().x() < before, "and so does the cursor");
                Q::key(stage, Qt::Key_Backspace);
            }
        }
        check(editor.content().toPlain() == all, "five lines in many languages");
        Q::key(stage, Qt::Key_Backspace);
        check(editor.content().toPlain() == all.chopped(1), "one letter back");
        combine(stage, Qt::Key_Z);
        combine(stage, Qt::Key_Up, Qt::NoModifier);
        Q::key(stage, Qt::Key_End);
        for (int i = 0; i < 6; ++i) {
            Q::key(stage, Qt::Key_Backspace);
        }
        Q::key(stage, Qt::Key_Home);
        Q::key(stage, Qt::Key_Delete);
        check(!editor.content().toPlain().contains(QString::fromUtf8("👍")) && !editor.content().toPlain().contains(QChar(0xD83C)), "a person of several signs goes as one");
        combine(stage, Qt::Key_Z);
        const QImage seen = stage.grab();
        if (const QString out = qEnvironmentVariable("SN_TEST_SHOT"); !out.isEmpty()) {
            seen.save(out + QStringLiteral("/languages.png"));
        }

        // Written on while the page glides
        combine(stage, Qt::Key_End);
        const StyledText before = editor.content();
        DocumentViewport& view = *stage.view();
        const QPointF pan = view.panOffset();
        const QPointF corner = view.pagePosition(0) + boxes(stage).first()->position;
        const QPointF canvas = Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
        bool stays = true;
        for (int i = 0; i < 40; ++i) {
            view.setPanOffset(pan + QPointF(0, 6 * std::sin(i * 0.4)));
            if (i % 2) {
                Q::key(stage, Qt::Key_A, QStringLiteral("a"));
            }
            Q::pump(8);
            const QPointF at = editor.box().topLeft() - canvas - QPointF(TextBoxObject::CONTENT_PADDING, TextBoxObject::CONTENT_PADDING) * view.zoomLevel();
            stays = stays && (at - view.documentToViewport(corner)).manhattanLength() < 8.0;
        }
        check(editor.content().toPlain().count(QLatin1Char('a')) == before.toPlain().count(QLatin1Char('a')) + 20, "no letter is lost while the page moves");
        check(stays, "and the text stays on its page");
        Q::key(stage, Qt::Key_Escape);
    }

    // A system that makes the window lower for its keyboard, like Plasma, and says where it is or not
    static void textLower()
    {
        Stage stage({900, 1100});
        open(stage, make(QStringLiteral("Words"), 2));
        FormFactor& form = stage.app.form();
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        const auto resize = [&](int height) {
            stage.app.window().frame()->resize(900, height);
            wait([&] { return stage.content()->height() == height; }, 1000);
            Q::pump(50);
        };
        wait([&] { return Q::Stage::find(stage.app.root(), QLatin1String("textBar")) != nullptr; }, 3000);  // a little after the start
        const QQuickItem* bar = Q::Stage::find(stage.app.root(), QLatin1String("textBar"));
        const auto barBottom = [&] { return bar->mapToScene(QPointF(0, bar->height())).y(); };
        for (const bool fits : {false, true}) {
            stage.app.run(fits ? QStringLiteral("zoom.fit") : QStringLiteral("zoom.fit_width"));
            Q::pump(300);
            const QPointF pan = stage.view()->panOffset();
            const qreal zoom = stage.view()->zoomLevel();
            const auto same = [&] { return stage.view()->panOffset() == pan && stage.view()->zoomLevel() == zoom; };
            Q::click(stage, {500, 300});
            Q::pump(100);
            type(stage, QStringLiteral("a"));
            form.keyboardSays(true, {});
            resize(700);
            check(same(), "the window gets lower for a keyboard: the page stays as it is");
            check(form.keyboard() == 400 && qAbs(barBottom() - 700) <= 1, "the bar is right above the keyboard, also if nobody says how high that is");
            form.keyboardSays(true, QRectF(0, 699, 900, 1));
            check(form.keyboard() == 400, "a rounded pixel is nothing");
            resize(650);
            check(same() && form.keyboard() == 450 && qAbs(barBottom() - 650) <= 1, "it may get higher");
            stage.click("textBar", "textDone");
            form.keyboardSays(false, {});
            resize(1100);
            Q::pump(400);
            check(same() && form.keyboard() == 0 && !wordsOf(stage).isOn(), "and goes");

            // The window first, and a keyboard that goes first as well
            Q::click(stage, {500, 500});
            Q::pump(100);
            resize(700);
            form.keyboardSays(true, {});
            Q::pump(400);
            check(same() && form.keyboard() == 400, "the other way round");
            resize(1100);
            form.keyboardSays(false, {});
            Q::pump(400);
            check(same() && form.keyboard() == 0, "there and back");
            Q::key(stage, Qt::Key_Escape);
        }
        form.keyboardSays(true, {});
        resize(700);
        form.keyboardSays(false, {});
        Q::pump(500);
        check(form.keyboard() == 0 && stage.app.root()->height() == 700, "a window that stays low is just lower");
        Q::pump(1100);
        resize(500);
        check(form.keyboard() == 0 && stage.app.root()->height() == 500, "without a keyboard, too");
    }

    // Lines, boxes and circles: pulled open, drawn by hand, changed, cut
    static void shapes() { shapesIn(false); }
    static void shapesOnCanvas() { shapesIn(true); }
    static void shapesIn(bool canvas)
    {
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Stage stage({800, 1200});
        open(stage, canvas ? makeWide(QStringLiteral("Shapes"), {{40, 40}}) : make(QStringLiteral("Shapes"), 2));
        QuickTools& tools = part<QuickTools>(stage);
        DocumentViewport& view = *stage.view();
        stage.app.setSidebarOpen(false);  // it lies on the page here
        Q::pump(400);
        if (canvas) {
            view.setZoomLevel(1.0);
            view.setPanOffset({500, 500});  // the border of four tiles is in the middle
            Q::pump(200);
        }
        const auto all = [&] {
            QVector<VectorStroke> strokes;
            if (!canvas) {
                return stage.notebook()->page(0)->activeLayer()->strokes();
            }
            StrokeTiles::StrokeFollower follower(stage.notebook(), 0, StrokeTiles::StrokeFollower::Tiles::All);
            for (const auto& tile : stage.notebook()->tilesInRect(QRectF(0, 0, 2047, 2047))) {
                Page* page = stage.notebook()->getTile(tile.first, tile.second);
                const QVector<VectorStroke> pieces = page && page->layer(0) ? page->layer(0)->strokes() : QVector<VectorStroke>();
                for (const VectorStroke& piece : pieces) {
                    if (const auto whole = follower.whole(tile, piece.id); !whole.isEmpty()) strokes += whole.joined();
                }
            }
            return strokes;
        };
        const auto shape = [&] {
            for (const VectorStroke& stroke : all()) {
                if (const Shape found = Shape::of(stroke); found.isValid()) return found;
            }
            return Shape();
        };
        const auto pen = [&](const QVector<QPointF>& way, int rest = 0) {
            Q::pen(stage, QEvent::TabletPress, way.first());
            for (int i = 1; i < way.size(); ++i) {
                for (int k = 1; k <= 12; ++k) Q::pen(stage, QEvent::TabletMove, way[i - 1] + (way[i] - way[i - 1]) * k / 12);
            }
            Q::pump(rest);
        };
        const auto lift = [&](QPointF at) { Q::pen(stage, QEvent::TabletRelease, at); Q::pump(100); };
        const auto seen = [&](const Shape& s, int corner) {
            const QPointF at = s.corners.value(corner);
            return view.documentToViewport(canvas ? at : at + view.pagePosition(0)) + Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
        };
        const auto none = all().size();
        tools.pick(QStringLiteral("pen"));

        // Pulled open
        tools.setShape(QStringLiteral("rectangle"));
        pen({{300, 400}, {600, 700}});
        shot(stage, canvas ? "shapePulledCanvas" : "shapePulled");
        lift({600, 700});
        Shape box = shape();
        check(all().size() == none + 1 && box.kind == Shape::Kind::Rectangle, "a rectangle is pulled open");
        check(qAbs(QLineF(box.corners.value(0), box.corners.value(1)).length() * view.zoomLevel() - 300) < 1, "as large as that");
        stage.app.run(QStringLiteral("edit.undo"));
        check(all().size() == none, "one step to undo");
        stage.app.run(QStringLiteral("edit.redo"));
        check(shape().kind == Shape::Kind::Rectangle, "and it comes back");

        // It is selected with a tap on its line, and changed at its corners
        tools.pick(QStringLiteral("lasso"));
        check(tools.shape().isEmpty(), "with the lasso nothing is pulled open");
        pen({{450, 400}});
        lift({450, 400});
        check(view.selectedShape() == Shape::Kind::Rectangle && stage.app.selected().value(QStringLiteral("shape")) == QLatin1String("rectangle"), "a tap on its line selects it");
        Q::pump(300);
        shot(stage, canvas ? "shapeSelectedCanvas" : "shapeSelected");
        pen({seen(box, 2), seen(box, 2) + QPointF(60, 90)});
        shot(stage, canvas ? "shapeDraggedCanvas" : "shapeDragged");
        lift(seen(box, 2) + QPointF(60, 90));
        // The body is moved as well, and it all belongs together
        pen({{450, 550}, {470, 580}});
        lift({470, 580});
        stage.app.setShapeWidth(6.0);
        view.putDownSelection();
        Q::pump(200);
        const Shape changed = shape();
        const auto length = [&](const Shape& s, int a, int b) { return QLineF(s.corners.value(a), s.corners.value(b)).length() * view.zoomLevel(); };
        check(all().size() == none + 1 && changed.kind == Shape::Kind::Rectangle && qAbs(length(changed, 0, 1) - 360) < 1.5 && qAbs(length(changed, 1, 2) - 390) < 1.5, "a corner makes it larger");
        check(QLineF(seen(changed, 0), seen(box, 0) + QPointF(20, 30)).length() < 1.5, "and it was moved");
        const auto wide = [&] { for (const VectorStroke& s : all()) if (Shape::of(s).isValid()) return s.baseThickness; return 0.0; };
        check(qFuzzyCompare(wide(), 6.0), "and got another width");
        stage.app.run(QStringLiteral("edit.undo"));
        check(length(shape(), 0, 1) < 301.5 && all().size() == none + 1, "all of that is one step");

        // Erased in parts it is ink
        tools.pick(QStringLiteral("eraser"));
        tools.setEraserMode(int(EraserMode::Partial));
        pen({{450, 380}, {450, 420}});
        lift({450, 420});
        check(!shape().isValid() && all().size() >= none + 1, "a part erased, the rest is ink");
        stage.app.run(QStringLiteral("edit.undo"));
        check(shape().kind == Shape::Kind::Rectangle, "undo makes it a shape again");
        stage.app.run(QStringLiteral("edit.undo"));
        check(all().size() == none, "and then nothing is left");

        // By hand
        tools.pick(QStringLiteral("pen"));
        const auto round = [](QPointF at, qreal rx, qreal ry) {
            QVector<QPointF> way;
            for (int i = 0; i <= 40; ++i) way.append(at + QPointF(rx * std::cos(i * M_PI / 20.0) + (i % 3 - 1), ry * std::sin(i * M_PI / 20.0)));
            return way;
        };
        const QVector<QPointF> circle = round({500, 550}, 120, 116);
        pen(circle);
        lift(circle.last());
        check(all().size() == none + 1 && !shape().isValid(), "what is written quickly stays as it is");
        stage.app.run(QStringLiteral("edit.undo"));
        pen(circle, 750);
        shot(stage, canvas ? "shapeHeldCanvas" : "shapeHeld");
        lift(circle.last());
        const Shape held = shape();
        check(all().size() == none + 1 && held.kind == Shape::Kind::Ellipse && qAbs(length(held, 0, 2) - length(held, 1, 3)) < 0.5, "held at its end, it is a circle");
        stage.app.run(QStringLiteral("edit.undo"));
        check(all().size() == none + 1 && !shape().isValid(), "undo brings back what was drawn");
        stage.app.run(QStringLiteral("edit.undo"));
        check(all().size() == none, "and then takes it away");
        stage.app.run(QStringLiteral("edit.redo"));
        stage.app.run(QStringLiteral("edit.redo"));
        check(shape().kind == Shape::Kind::Ellipse && all().size() == none + 1, "redo, too");
        stage.app.run(QStringLiteral("edit.undo"));
        stage.app.run(QStringLiteral("edit.undo"));
        pen({{300, 500}, {500, 504}}, 750);
        for (int k = 1; k <= 10; ++k) Q::pen(stage, QEvent::TabletMove, {500.0 + 10 * k, 504.0 + 10 * k});
        lift({600, 604});
        check(shape().kind == Shape::Kind::Line && qAbs(length(shape(), 0, 1) - QLineF(300, 502, 600, 602).length()) < 6, "a line goes on following the pen");
        stage.app.run(QStringLiteral("edit.undo"));
        stage.app.run(QStringLiteral("edit.undo"));
        Settings::set(Option::holdMakesShapes, false);
        pen(circle, 750);
        lift(circle.last());
        check(!shape().isValid() && all().size() == none + 1, "it can be turned off");
        Settings::remove(Option::holdMakesShapes);
        stage.app.run(QStringLiteral("edit.undo"));

        // Drawn as a polygon, it always is one
        tools.setShape(QStringLiteral("polygon"));
        pen({{400, 400}, {600, 420}, {650, 600}, {500, 700}, {350, 580}, {402, 404}});
        lift({402, 404});
        check(shape().kind == Shape::Kind::Polygon && shape().corners.size() == 5, "five sides, drawn");
        stage.app.run(QStringLiteral("edit.undo"));
        check(all().size() == none, "one step, as it was asked for");

        // A finger takes the end of an arrow
        tools.setShape(QStringLiteral("arrow"));
        pen({{300, 800}, {600, 500}});
        lift({600, 500});
        const Shape arrow = shape();
        tools.pick(QStringLiteral("lasso"));
        pen({{450, 650}});
        lift({450, 650});
        check(view.selectedShape() == Shape::Kind::Arrow, "an arrow");
        const QPointF tip = seen(arrow, 1);
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, tip}});
        for (int i = 1; i <= 10; ++i) Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, tip + QPointF(10 * i, 0)}});
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, tip + QPointF(100, 0)}});
        Q::pump(200);
        shot(stage, canvas ? "shapeArrowCanvas" : "shapeArrow");
        view.putDownSelection();
        Q::pump(100);
        check(QLineF(seen(shape(), 1), tip + QPointF(100, 0)).length() < 2 && QLineF(seen(shape(), 0), seen(arrow, 0)).length() < 1, "a finger points it elsewhere");
        stage.notebook()->clearModified();
    }

    // One finger writes, if the user wants that, and two move the page
    static void oneFinger()
    {
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        for (const auto& setting : {Option::fingerDraws, Option::fingerOffered, Option::penSeen}) {
            Settings::remove(setting);
        }
        Stage stage({800, 1200});
        open(stage, make(QStringLiteral("Finger"), 3));
        QuickTools& tools = part<QuickTools>(stage);
        DocumentViewport& view = *stage.view();
        const auto count = [&] { return Q::strokes(*stage.notebook()); };
        const auto last = [&]() -> VectorStroke {
            const auto& all = stage.notebook()->page(0)->activeLayer()->strokes();
            return all.isEmpty() ? VectorStroke() : all.last();
        };
        const auto down = [&](QPointF at) { Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, at}}); };
        const auto to = [&](QPointF at) { Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, at}}); };
        const auto up = [&](QPointF at) { Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, at}}); Q::pump(60); };
        const auto line = [&](QPointF from, QPointF by, int ms = 5) {
            down(from);
            for (int i = 1; i <= 12; ++i) {
                Q::pump(ms);
                to(from + by * i / 12);
            }
            up(from + by);
        };
        const auto scribble = [&](QPointF at) {
            down(at);
            for (int i = 1; i <= 20; ++i) {
                to(at + QPointF(i * 3, i % 2 ? 40 : 0));
            }
            up(at + QPointF(60, 0));
        };
        tools.pick(QStringLiteral("pen"));
        const auto none = count();

        // Offered once
        line({400, 700}, {0, -200});
        Q::pump(600);
        check(stage.app.talk().told().isEmpty() && count() == none, "moving the page is no wish to write");
        stage.app.goToPage(1);
        Q::pump(300);
        scribble({300, 500});
        scribble({400, 500});
        check(wait([&] { return stage.app.talk().told().contains(QLatin1String("finger")); }), "a finger that scribbles is asked");
        shot(stage, "finger");
        check(stage.click("undoTold") && Settings::get(Option::fingerDraws) && view.fingerDraws(), "and may write");
        stage.app.goToPage(1);
        Q::pump(400);

        // Lines and dots
        const QPointF pan = view.panOffset();
        line({200, 500}, {200, 0});
        check(count() == none + 1 && view.panOffset() == pan, "one finger writes");
        const auto points = last().points;
        check(points.size() > 3 && qAbs(QLineF(points.first().pos, points.last().pos).length() * view.zoomLevel() - 200) < 2, "from where it landed to where it left");
        const auto widest = [&] { qreal most = 0; for (const StrokePoint& p : last().points) most = qMax(most, qreal(p.pressure)); return most; };
        const auto thinnest = [&] { qreal least = 1; for (const StrokePoint& p : last().points) least = qMin(least, qreal(p.pressure)); return least; };
        line({200, 560}, {60, 0}, 30);
        const qreal slow = thinnest();
        line({150, 620}, {500, 0}, 2);
        check(slow > 0.6 && widest() <= 0.701 && thinnest() < slow - 0.05, "a little thinner where it is quick");
        const auto had = count();
        Q::touch(stage, {300, 700});
        check(count() == had + 1 && last().points.size() == 1, "a tap is a dot");
        stage.app.run(QStringLiteral("edit.undo"));
        check(count() == had, "to undo like any other");

        // Two
        const qreal zoom = view.zoomLevel();
        const auto two = [&](QPointF by, QPointF apart) {
            const QPointF one(300, 600), other(450, 600);
            down(one);
            to(one + QPointF(0, 10));  // the first is a bit ahead, and has begun a line
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, one}, {2, QEventPoint::Pressed, other}});
            for (int i = 1; i <= 10; ++i) {
                Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, one + (by - apart) * i / 10}, {2, QEventPoint::Updated, other + (by + apart) * i / 10}});
            }
            Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, one + by - apart}, {2, QEventPoint::Released, other + by + apart}});
            Q::pump(500);
        };
        two({0, -150}, {});
        check(count() == had && view.panOffset().y() > pan.y() + 50 && qAbs(view.zoomLevel() / zoom - 1.0) < 0.01, "two move the page, and leave no line");
        two({}, {60, 0});
        check(count() == had && view.zoomLevel() > zoom * 1.2, "or zoom");
        stage.app.run(QStringLiteral("zoom.fit_width"));
        stage.app.goToPage(1);
        Q::pump(500);

        // A hand that comes down later
        const QPointF before = view.panOffset();
        down({200, 700});
        to({260, 700});
        Q::pump(300);
        Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, {280, 700}}, {2, QEventPoint::Pressed, {500, 900}}});
        Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, {400, 700}}, {2, QEventPoint::Updated, {505, 905}}});
        Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Released, {400, 700}}, {2, QEventPoint::Updated, {505, 905}}});
        check(count() == had + 1 && !view.isFingerDrawing(), "a hand that comes down later disturbs nothing");
        Q::fingers(stage, QEvent::TouchUpdate, {{2, QEventPoint::Updated, {505, 700}}});
        Q::fingers(stage, QEvent::TouchEnd, {{2, QEventPoint::Released, {505, 700}}});
        Q::pump(300);
        check(count() == had + 1 && view.panOffset() == before, "nor when it is all that is left");
        down({200, 760});
        to({300, 760});
        Q::fingers(stage, QEvent::TouchCancel, {});
        Q::pump(60);
        check(count() == had + 1 && !view.isFingerDrawing(), "what the system takes back was none");

        // Other tools
        tools.pick(QStringLiteral("eraser"));
        line({300, 470}, {0, 60});
        check(count() < had + 1 || last().points.size() != points.size(), "it erases");
        tools.pick(QStringLiteral("hand"));
        const auto now = count();
        line({400, 700}, {0, -150});
        Q::pump(500);
        check(count() == now && view.panOffset().y() > before.y() + 50, "the hand moves the page");
        stage.app.goToPage(1);
        tools.pick(QStringLiteral("pen"));
        Q::pump(400);

        // A pen comes
        Q::pen(stage, QEvent::TabletPress, {300, 820});
        Q::pen(stage, QEvent::TabletRelease, {300, 820});
        Q::pump(100);
        check(!Settings::get(Option::fingerDraws) && Settings::get(Option::penSeen) && !stage.app.talk().told().isEmpty(), "with a pen here the finger moves the page again");
        const auto withPen = count();
        line({400, 700}, {0, -150});
        Q::pump(500);
        check(count() == withPen, "and writes nothing");
        check(stage.click("undoTold") && Settings::get(Option::fingerDraws), "unless one wants both");
        stage.app.goToPage(1);
        Q::pump(400);

        // The menu
        stage.app.setPanel(QStringLiteral("more"));
        Q::pump(300);
        shot(stage, "fingerMenu");
        const QVariantList entries = Q::Stage::find(stage.app.root(), QLatin1String("more"))->property("entries").value<QJSValue>().toVariant().toList();
        const auto entry = std::find_if(entries.cbegin(), entries.cend(), [](const QVariant& e) { return e.toMap().value(QStringLiteral("key")) == QLatin1String("finger"); });
        check(entry != entries.cend() && stage.click("more", qPrintable(QStringLiteral("entry%1").arg(entry - entries.cbegin()))) && !Settings::get(Option::fingerDraws), "off in the menu");
        for (const auto& setting : {Option::fingerDraws, Option::fingerOffered, Option::penSeen}) {
            Settings::remove(setting);
        }
        scribble({300, 500});
        scribble({400, 500});
        Q::pump(300);
        check(count() == withPen, "off is off");
    }

    // A finger takes along what is selected, and only that
    static void grabbing()
    {
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Stage stage({800, 1200});
        open(stage, make(QStringLiteral("Words"), 2));
        QuickTools& tools = part<QuickTools>(stage);
        DocumentViewport& view = *stage.view();
        const auto down = [&](QPointF at) { Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, at}}); };
        const auto move = [&](QPointF from, QPointF by) {
            for (int i = 1; i <= 8; ++i) {
                Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, from + by * i / 8}});
            }
        };
        const auto up = [&](QPointF at) {
            Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, at}});
            Q::pump(100);
        };
        const auto drag = [&](QPointF from, QPointF by) { down(from); move(from, by); up(from + by); };
        const int held = 700;
        const auto close = [](QPointF a, QPointF b) {
            const bool is = (a - b).manhattanLength() < 2.0;
            if (!is) printf("       %.1f, %.1f instead of %.1f, %.1f\n", a.x(), a.y(), b.x(), b.y());
            return is;
        };

        tools.pick(QStringLiteral("text"));
        Q::touch(stage, {420, 500});
        Q::pump(100);
        type(stage, QStringLiteral("some words"));
        stage.click("textBar", "textDone");
        Q::pump(600);
        if (check(boxes(stage).size() == 1, "a text"); boxes(stage).isEmpty()) {
            return;
        }
        tools.pick(QStringLiteral("pen"));
        view.putDownSelection();
        const auto box = [&] { return boxes(stage).first(); };
        const auto middle = [&] { return middleOf(stage, box()); };
        const auto rightEdge = [&] { return middle() + QPointF(box()->size.width() / 2 * view.zoomLevel(), 0); };
        const qsizetype strokes = Q::strokes(*stage.notebook());

        // Not selected: it moves the page
        QPointF at = box()->position;
        QPointF pan = view.panOffset();
        drag(middle(), {0, -120});
        Q::pump(600);
        check(box()->position == at && view.panOffset().y() > pan.y() + 50, "a text that isn't selected goes with the page");
        stage.app.goToPage(1);
        Q::pump(300);

        Q::touch(stage, middle());
        Q::pump(100);
        check(view.selectedObjects().size() == 1 && !wordsOf(stage).isOn(), "a tap selects it");
        const QQuickItem* menu = Q::Stage::find(stage.app.root(), QLatin1String("selection"));
        check(menu->isVisible() && stage.in("selection", "edit")->isVisible(), "with a menu that says how to write in it");
        pan = view.panOffset();
        const QPointF from = middle();
        down(from);
        move(from, {-60, 110});
        Q::pump(600);
        check(view.isFingerGrabbing() && !menu->isVisible(), "a finger on it takes hold of it, and the menu goes out of the way");
        check(stage.in("tray", "undo") && stage.in("tray", "undo")->isVisible(), "the tray stays, as nobody writes");
        up(from + QPointF(-60, 110));
        check(close((box()->position - at) * view.zoomLevel(), {-60, 110}), "it goes with the finger, exactly");
        check(view.panOffset() == pan && Q::strokes(*stage.notebook()) == strokes && !wordsOf(stage).isOn(), "the page stays, and nothing is written");
        check(menu->isVisible() && view.selectedObjects().size() == 1, "it is still selected");
        stage.app.run(QStringLiteral("edit.undo"));
        check(box()->position == at, "one step to undo");
        drag({420, 900}, {0, -120});
        Q::pump(600);
        check(view.panOffset().y() > pan.y() + 50 && box()->position == at && view.selectedObjects().size() == 1, "beside it a finger moves the page, and it stays selected");
        stage.app.goToPage(1);
        Q::pump(300);

        // A second finger
        const QPointF first = middle();
        const qreal zoom = view.zoomLevel();
        down(first);
        move(first, {0, 80});
        check(box()->position != at, "on its way");
        const QPointF one = first + QPointF(0, 80), two = one + QPointF(150, 0);
        Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, one}, {2, QEventPoint::Pressed, two}});
        check(box()->position == at && !view.isFingerGrabbing(), "a second finger: it goes back");
        for (int i = 1; i <= 10; ++i) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, one - QPointF(8 * i, 0)}, {2, QEventPoint::Updated, two + QPointF(8 * i, 0)}});
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, one - QPointF(80, 0)}, {2, QEventPoint::Released, two + QPointF(80, 0)}});
        Q::pump(300);
        check(view.zoomLevel() > zoom * 1.3 && box()->position == at, "and both zoom");
        stage.app.run(QStringLiteral("zoom.fit_width"));
        stage.app.goToPage(1);
        Q::pump(400);

        // The system takes the finger away, as for a palm
        down(middle());
        move(middle(), {0, 80});
        Q::fingers(stage, QEvent::TouchCancel, {});
        Q::pump(100);
        check(box()->position == at && !view.isFingerGrabbing() && menu->isVisible(), "a finger that the system takes back has moved nothing");
        // The pen lands: it was the hand
        down(middle());
        move(middle(), {0, 80});
        Q::pen(stage, QEvent::TabletPress, {420, 900});
        check(box()->position == at && !view.isFingerGrabbing(), "nor has one before the pen");
        Q::pen(stage, QEvent::TabletRelease, {420, 900});
        up(middle());
        Q::pump(1500);
        if (Q::strokes(*stage.notebook()) > strokes) {
            stage.app.run(QStringLiteral("edit.undo"));
        }
        view.putDownSelection();
        Q::touch(stage, middle());
        Q::pump(100);
        if (view.selectedObjects().isEmpty()) {
            check(false, "selected again");
            return;
        }

        // Its width, a little beside the handle
        qreal width = box()->size.width();
        drag(middle(), {-120, 0});  // away from the scroll bar
        at = box()->position;
        drag(rightEdge() + QPointF(17, 6), {-100, 0});
        check(box()->size.width() < width - 80 / view.zoomLevel() && close(box()->position, at), "the handle needn't be hit exactly");
        stage.app.run(QStringLiteral("edit.undo"));
        check(box()->size.width() == width, "undone");

        // A small one can still be moved
        drag(rightEdge(), {-(box()->size.width() - 60 / view.zoomLevel()) * view.zoomLevel(), 0});
        width = box()->size.width();
        check(width * view.zoomLevel() < 90, "small");
        at = box()->position;
        drag(middle(), {40, 0});
        check(box()->size.width() == width && close((box()->position - at) * view.zoomLevel(), {40, 0}), "a small one can be moved, too");
        at = box()->position;
        drag(middle() + QPointF(0, box()->size.height() / 2 * view.zoomLevel() + 5), {0, 50});
        check(close((box()->position - at) * view.zoomLevel(), {0, 50}), "also from right below it");

        // Tap and button
        Q::touch(stage, middle());
        Q::pump(100);
        check(wordsOf(stage).isOn(), "a tap on the selected one writes");
        at = box()->position;
        drag(middle(), {0, -60});
        Q::pump(500);
        check(box()->position == at && wordsOf(stage).isOn(), "while one writes, a finger moves the page");
        stage.click("textBar", "textDone");
        Q::pump(400);
        stage.app.goToPage(1);
        Q::pump(300);
        view.putDownSelection();
        Q::touch(stage, middle());
        check(stage.click("selection", "edit") && wordsOf(stage).isOn(), "so does the button");
        stage.click("textBar", "textDone");
        Q::pump(400);
        view.putDownSelection();
        stage.app.goToPage(1);
        Q::pump(300);

        // Held
        at = box()->position;
        QPointF hold = middle();
        down(hold);
        Q::pump(held);
        check(view.selectedObjects().size() == 1, "held, it is selected at once");
        move(hold, {0, 90});
        up(hold + QPointF(0, 90));
        check(close((box()->position - at) * view.zoomLevel(), {0, 90}) && !wordsOf(stage).isOn(), "and comes along without letting go");
        view.putDownSelection();
        hold = middle();
        down(hold);
        Q::pump(held);
        up(hold);
        check(view.selectedObjects().size() == 1 && !wordsOf(stage).isOn(), "held and let go, it is only selected");
        view.putDownSelection();
        pan = view.panOffset();
        down({420, 900});
        Q::pump(held);
        move({420, 900}, {0, -100});
        up({420, 800});
        Q::pump(600);
        check(view.panOffset().y() > pan.y() + 50 && !view.hasSelectedObjects(), "held where nothing is, the page still moves");
        stage.app.goToPage(1);
        Q::pump(300);

        // A picture, turned
        CanvasItem::nextImage = makePicture();
        tools.pick(QStringLiteral("image"));
        Q::pump(400);
        InsertedObject* picture = view.selectedObjects().value(0);
        if (check(picture && picture->type() == QLatin1String("image"), "a picture"); !picture) {
            return;
        }
        view.putDownSelection();
        const auto centre = [&] { return view.documentToViewport(view.pagePosition(0) + picture->position + QPointF(picture->size.width(), picture->size.height()) / 2)
                                      + Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF()); };
        at = picture->position;
        down(centre());
        const QPointF start = centre();
        Q::pump(held);
        move(start, {-50, 40});
        up(start + QPointF(-50, 40));
        check(close((picture->position - at) * view.zoomLevel(), {-50, 40}), "a picture is taken the same way");
        const qreal tall = picture->size.height() * view.zoomLevel();
        drag(centre() - QPointF(0, tall / 2 + 25), {200, 25 + tall / 2});
        check(qAbs(picture->rotation - 90) < 12, "turned at its handle");
        const QSizeF size = picture->size;
        const qreal corner = picture->size.width() * view.zoomLevel() / 2;
        const QPointF turnedCorner = centre() + QPointF(-tall / 2, corner);     // was at the lower right
        const QPointF outwards(-14, 14);
        drag(turnedCorner + outwards, {-40, 40});
        check(picture->size.width() > size.width() + 5, "turned, it still has its corners");
        stage.app.run(QStringLiteral("edit.undo"));
        view.putDownSelection();

        // Strokes
        tools.pick(QStringLiteral("lasso"));
        stage.app.run(QStringLiteral("edit.select_all"));
        Q::pump(200);
        if (view.hasLassoSelection()) {
            const QRectF was = stage.app.selection();
            drag(was.center(), {30, 100});
            check(close(stage.app.selection().center() - was.center(), {30, 100}), "strokes, too");
            const QRectF now = stage.app.selection();
            down(now.center());
            move(now.center(), {0, 60});
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, now.center() + QPointF(0, 60)}, {2, QEventPoint::Pressed, now.center() + QPointF(120, 60)}});
            Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, now.center() + QPointF(0, 60)}, {2, QEventPoint::Released, now.center() + QPointF(120, 60)}});
            Q::pump(200);
            check(close(stage.app.selection().center(), now.center()) && view.hasLassoSelection(), "a second finger takes back only the last way");
        } else {
            check(false, "strokes selected");
        }
    }

    static void textFingers()
    {
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Stage stage({800, 1200});
        open(stage, make(QStringLiteral("Words"), 2));
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        const auto drag = [&](QPointF from, QPointF by) {
            Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, from}});
            for (int i = 1; i <= 8; ++i) {
                Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, from + by * i / 8}});
            }
            Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, from + by}});
            Q::pump(100);
        };
        drag({400, 700}, {0, -150});
        Q::pump(600);
        check(!wordsOf(stage).isOn() && boxes(stage).isEmpty(), "a finger that moves the page writes nothing");
        stage.app.goToPage(1);
        Q::pump(300);
        const QPointF start = stage.view()->panOffset();
        Q::touch(stage, {300, 900});
        stage.app.form().setKeyboard(500);
        Q::pump(500);
        type(stage, QStringLiteral("a"));
        check(stage.view()->panOffset().y() > start.y() + 50, "the page goes up for the keyboard");
        stage.click("textBar", "textDone");
        stage.app.form().setKeyboard(0);
        Q::pump(500);
        check(stage.view()->panOffset() == start, "and back when one is done");
        stage.app.run(QStringLiteral("edit.undo"));
        Q::touch(stage, {300, 900});
        Q::pump(200);
        check(wordsOf(stage).isOn(), "a tap does");
        for (const QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent again(type, QPointF(300, 900), QPointF(300, 900), QPointF(300, 900), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier, Qt::MouseEventSynthesizedBySystem);
            QCoreApplication::sendEvent(stage.content(), &again);
        }
        Q::pump(100);
        check(wordsOf(stage).isOn(), "also where Windows repeats it as a mouse");
        stage.app.form().setKeyboard(500);
        Q::pump(500);
        const QQuickItem* bar = Q::Stage::find(stage.app.root(), QLatin1String("textBar"));
        const auto barTop = [&] { return bar->mapToScene(QPointF()).y(); };
        check(bar->isVisible() && qAbs(barTop() + bar->height() - 700) <= 1 && bar->width() >= 800, "the bar is right above the keyboard");
        check(editorOf(stage).caret().bottom() < barTop() && editorOf(stage).caret().top() > 50, "and the line above the bar");
        for (int i = 0; i < 12; ++i) {
            type(stage, QStringLiteral("line\n"));
        }
        Q::pump(400);
        check(editorOf(stage).caret().bottom() < barTop(), "also the last of many");
        const QPointF pan = stage.view()->panOffset();
        drag({300, 300}, {0, 120});
        Q::pump(700);
        check(stage.view()->panOffset().y() < pan.y() && wordsOf(stage).isOn() && editorOf(stage).hasFocus(), "a finger moves the page, and one is still writing");
        const QPointF moved = stage.view()->panOffset();
        Q::pump(300);
        check(stage.view()->panOffset() == moved, "it stays where it was moved to");
        type(stage, QStringLiteral("x"));
        Q::pump(400);
        check(editorOf(stage).caret().bottom() < barTop(), "until one goes on");

        // Where the finger taps
        const QRectF end = editorOf(stage).caret();
        Q::touch(stage, end.center() - QPointF(0, 3 * end.height()));
        Q::pump(100);
        check(editorOf(stage).caret().top() < end.top() - 1.5 * end.height(), "a tap puts the cursor there");
        Q::touch(stage, editorOf(stage).caret().center() + QPointF(10, 0), 700);
        Q::pump(100);
        check(editorOf(stage).selectedText() == QLatin1String("line"), "held, it marks the word");
        stage.click("textBar", "textMore");
        Q::pump(200);
        const QQuickItem* menu = Q::Stage::find(stage.app.root(), QLatin1String("textMoreMenu"));
        check(menu && menu->mapToScene(QPointF(0, menu->height())).y() <= barTop() && menu->mapToScene(QPointF()).y() >= 0, "menus open above the bar");
        stage.click("textMoreMenu", "entry1");
        check(editorOf(stage).selectedText().isEmpty() && QGuiApplication::clipboard()->text() == QLatin1String("line"), "cut");
        stage.click("textBar", "textDone");
        stage.app.form().setKeyboard(0);
        Q::pump(300);
        check(!wordsOf(stage).isOn() && boxes(stage).size() == 1, "done");

        // Boxes to tick, without opening the text
        Q::touch(stage, {300, 200});
        Q::pump(100);
        type(stage, QStringLiteral("[] milk\nbread"));
        check(editorOf(stage).paragraph().list == TextParagraph::List::Boxes, "[] and a space is a box to tick");
        stage.click("textBar", "textDone");
        Q::pump(200);
        stage.view()->putDownSelection();
        const TextBoxObject* box = boxes(stage).size() == 2 ? boxes(stage).last() : nullptr;
        check(box, "a second text");
        if (box) {
            const QPointF corner = stage.view()->documentToViewport(stage.view()->pagePosition(0) + box->position)
                + Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
            const qreal zoom = stage.view()->zoomLevel();
            Q::touch(stage, corner + QPointF(18, 18) * zoom);
            Q::pump(100);
            check(box->asStyled().paragraphs().first().done && !wordsOf(stage).isOn(), "ticked with a tap");
            stage.app.run(QStringLiteral("edit.undo"));
            check(!box->asStyled().paragraphs().first().done, "undo");
        }
    }

    // ----- On the lines of the paper (4.11) -----

    static QString makeLined(const QString& name, Page::BackgroundType type, int apart, bool canvas = false)
    {
        const QString path = make(name, 2, canvas);
        const std::unique_ptr<Document> doc = Document::loadBundle(path);
        doc->defaultBackgroundType = type;
        doc->defaultGridSpacing = doc->defaultLineSpacing = apart;
        for (int i = 0; !canvas && i < doc->pageCount(); ++i) {
            Page* page = doc->page(i);
            page->backgroundType = type;
            page->gridSpacing = page->lineSpacing = apart;
            doc->markPageDirty(i);
        }
        doc->markModified();
        check(doc->saveBundle(path), "on lined paper");
        return path;
    }
    /// Of a box in its page or tile: how far its base lines are from the paper's, at worst
    static qreal offLines(const TextBoxObject* box, qreal apart)
    {
        const TextBoxLayoutResult* layout = box->ensureLayout();
        qreal worst = 0.0;
        for (QTextBlock block = layout->document->begin(); block.isValid(); block = block.next()) {
            if (block.length() == 2 && StyledText::isFormula(block.begin().fragment().charFormat())) {
                continue;  // alone it is in the middle of its lines
            }
            for (int i = 0; i < block.layout()->lineCount(); ++i) {
                const QTextLine line = block.layout()->lineAt(i);
                const qreal base = box->position.y() + layout->contentRect.top() + block.layout()->position().y() + line.y() + line.ascent() + 0.5;
                worst = qMax(worst, qAbs(base - apart * std::round(base / apart)));
            }
        }
        if (worst >= 0.1) printf("       off by %.2f, box at %.2f, %.2f, %g high\n", worst, box->position.x(), box->position.y(), box->size.height());
        return worst;
    }
    static bool onNode(qreal x, qreal apart) { return qAbs(x - apart * std::round(x / apart)) < 0.01; }

    static void textLines()
    {
        Stage stage({900, 1100});
        QuickTools& tools = part<QuickTools>(stage);
        const auto write = [&](QPointF at, const char* text) {
            tools.pick(QStringLiteral("text"));
            Q::click(stage, at);
            Q::pump(100);
            type(stage, QString::fromUtf8(text));
        };
        const auto done = [&] {
            stage.click("textBar", "textDone");
            Q::pump(100);
            tools.pick(QStringLiteral("pen"));
        };
        const auto drag = [&](QPointF from, QPointF by) {
            Q::pump(500);  // or it is a second click, which writes in it
            Q::mouse(stage, QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            Q::mouse(stage, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 8; ++i) {
                Q::mouse(stage, QEvent::MouseMove, from + by * i / 8, Qt::NoButton, Qt::LeftButton);
            }
            Q::mouse(stage, QEvent::MouseButtonRelease, from + by, Qt::LeftButton, Qt::NoButton);
            Q::pump(100);
        };

        // Squares
        open(stage, makeLined(QStringLiteral("Squares"), Page::BackgroundType::Grid, 32));
        DocumentViewport* view = stage.view();
        const auto fit = [&] {
            // On a screen that is wide and low, all of it can be reached
            stage.app.run(QStringLiteral("zoom.fit"));
            Q::pump(400);
        };
        fit();
        const auto box = [&](int page = 0) { return boxes(stage, page).value(0); };
        const QPointF canvas = Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
        const auto inWindow = [&](QPointF onPage) { return view->documentToViewport(view->pagePosition(0) + onPage) + canvas; };
        write(inWindow({155, 305}), "words");
        check(editorOf(stage).base().size == 20, "a size that fits the squares");
        check(box() && box()->position == QPointF(160, 288) && onNode(box()->position.x() + box()->size.width(), 32), "it begins at the nearest corner, in the row that was tapped");
        if (!box()) return;
        qreal high = box()->size.height();
        type(stage, QStringLiteral(" that go on and on until they reach the edge of the page and beyond, and more"));
        check(box()->size.height() - high == 32, "it grows by a square");
        type(stage, QStringLiteral("\n# Heading\n$$\\frac{\\frac{a}{b}}{c}$$\n速度 and"));
        const QRectF caret = editorOf(stage).caret();
        done();
        {
            const TextBoxLayoutResult* layout = box()->ensureLayout();
            const QTextBlock last = layout->document->lastBlock();
            const qreal line = box()->position.y() + layout->contentRect.top() + last.layout()->position().y() + last.layout()->lineAt(last.layout()->lineCount() - 1).y();
            check(qAbs(caret.top() - inWindow({0, line}).y()) < 1.5, "it is where it was while it was written");
            if (qAbs(caret.top() - inWindow({0, line}).y()) >= 1.5) printf("       cursor at %g, line at %g\n", caret.top(), inWindow({0, line}).y());
        }
        check(offLines(box(), 32) < 0.1 && onNode(box()->position.y(), 32), "with a heading and a formula, all on the lines");
        check(view->selectedObjects().isEmpty(), "done");

        // Like a piece of Lego
        const QPointF at = box()->position;
        const auto middle = [&] { return middleOf(stage, box()); };
        tools.pick(QStringLiteral("text"));
        Q::click(stage, middle());
        Q::pump(100);
        const qreal zoom = view->zoomLevel();
        drag(middle(), QPointF(-50, 75) * zoom);
        check(box()->position == at + QPointF(-64, 64), "it moves from corner to corner");
        stage.app.run(QStringLiteral("edit.undo"));
        check(box()->position == at, "undone");
        drag(middle(), QPointF(5, -7) * zoom);
        check(box()->position == at, "a little is nothing");
        drag(middle(), QPointF(3000, 0) * zoom);
        check(onNode(box()->position.x(), 32) && box()->position.x() + box()->size.width() <= stage.notebook()->page(0)->size.width(), "it stays on the page");
        stage.app.run(QStringLiteral("edit.undo"));
        drag(middle(), QPointF(0, 5000) * zoom);
        for (int page = 0; page < 2; ++page) {
            if (box(page)) check(onNode(box(page)->position.y(), 32) && offLines(box(page), 32) < 0.1, "below it, too");
        }
        stage.app.run(QStringLiteral("edit.undo"));
        if (check(box() && box()->position == at, "back"); !box()) return;
        const auto select = [&] {
            view->putDownSelection();
            tools.pick(QStringLiteral("text"));
            Q::pump(500);
            Q::click(stage, middle());
            Q::pump(100);
        };
        select();
        const qreal width = box()->size.width();
        const QPointF edge = middle() + QPointF(width / 2 * zoom, 0);
        drag(edge, QPointF(-100, 0) * zoom);
        check(box()->size.width() == width - 96 && box()->position == at && offLines(box(), 32) < 0.1, "its width changes by whole squares");
        stage.app.run(QStringLiteral("edit.copy"));
        stage.app.run(QStringLiteral("edit.paste"));
        Q::pump(200);
        check(boxes(stage).size() == 2 && offLines(boxes(stage)[1], 32) < 0.1 && onNode(boxes(stage)[1]->position.x(), 32), "a copy is on the lines as well");
        stage.app.run(QStringLiteral("edit.undo"));
        shot(stage, "lines-squares");
        select();
        Q::pump(300);
        Q::click(stage, middle());
        Q::pump(300);
        shot(stage, "lines-writing");
        done();
        Q::pump(200);

        // Turned, it goes anywhere
        TextBoxObject* turned = const_cast<TextBoxObject*>(box());
        turned->rotation = 15;
        const QPointF free = turned->position;
        select();
        drag(middle(), QPointF(10, 11) * zoom);
        check((box()->position - free - QPointF(10, 11)).manhattanLength() < 2, "one that is turned goes anywhere");
        turned->rotation = 0;

        // Turned off
        view->putDownSelection();
        wordsOf(stage).change(QStringLiteral("new"), QStringLiteral("lines"), false);
        write(inWindow({150, 903}), "free");
        done();
        const TextBoxObject* plain = boxes(stage).value(1);
        check(plain && plain->lineStep == 0 && plain->fontSize == 16 && !onNode(plain->position.y(), 32), "turned off a text begins where it was tapped");
        select();
        const QPointF before = box()->position;
        drag(middle(), QPointF(10, 11) * zoom);
        check((box()->position - before - QPointF(10, 11)).manhattanLength() < 2 && box()->lineStep == 32, "and those that are there can go anywhere");
        view->putDownSelection();
        wordsOf(stage).change(QStringLiteral("new"), QStringLiteral("lines"), true);
        wordsOf(stage).change(QStringLiteral("new"), QStringLiteral("size"), 36);
        write(inWindow({500, 1003}), "large");
        done();
        const TextBoxObject* large = boxes(stage).value(2);
        check(large && large->fontSize == 36 && large->size.height() == 74 && offLines(large, 32) < 0.1, "a larger size takes two lines");
        Settings::remove(Option::textSize);

        // Lines: only up and down
        open(stage, makeLined(QStringLiteral("Lines"), Page::BackgroundType::Lines, 45));
        view = stage.view();
        fit();
        write(inWindow({151, 300}), "words\nand more");
        done();
        check(box() && box()->position == QPointF(145, 270) && box()->fontSize == 28 && offLines(box(), 45) < 0.1, "on lines it begins where it was tapped, but on one");
        if (!box()) return;
        select();
        const QPointF was = box()->position;
        drag(middle(), QPointF(21, 60) * view->zoomLevel());
        check(qAbs(box()->position.x() - was.x() - 21) < 1.5 && box()->position.y() == was.y() + 45, "and goes from line to line");
        check(stage.app.canUndo(), "a step");
        view->putDownSelection();
        // At the end of the page there is no line left: it goes up
        const qreal end = stage.notebook()->page(0)->size.height();
        view->setPanOffset({0, end - 500});
        Q::pump(100);
        write(inWindow({151, end - 40}), "a\nb\nc\nd");
        done();
        const TextBoxObject* last = boxes(stage).value(1);
        check(last && last->plainText() == QLatin1String("a\nb\nc\nd") && last->position.y() + last->size.height() <= end && onNode(last->position.y(), 45) && offLines(last, 45) < 0.1, "at the end of the page it goes up by lines");

        // Paper without any
        open(stage, make(QStringLiteral("Plain"), 1));
        view = stage.view();
        fit();
        write(inWindow({150, 300}), "words");
        done();
        check(box() && box()->lineStep == 0 && box()->fontSize == 16, "on plain paper nothing is different");

        // A canvas, whose squares begin anew with each tile
        open(stage, makeLined(QStringLiteral("Canvas"), Page::BackgroundType::Grid, 60, true));
        view = stage.view();
        fit();
        write({500, 500}, "words\nmore");
        done();
        check(box() && box()->lineStep == 60 && onNode(box()->position.x(), 60) && offLines(box(), 60) < 0.1, "on a canvas");
        if (!box()) return;
        select();
        for (int i = 0; i < 6; ++i) {
            drag(middle(), i % 2 ? QPointF(-310, 130) : QPointF(290, 95));
            if (!box()) {
                check(false, "it is somewhere");
                return;
            }
            check(onNode(box()->position.x(), 60) && onNode(box()->position.y(), 60), "from square to square, also into the next tile");
        }

        // Kept
        const QString path = stage.notebook()->bundlePath();
        const QPointF where = box()->position;
        stage.app.run(QStringLiteral("file.save"));
        Q::pump(500);
        const std::unique_ptr<Document> saved = Document::loadBundle(path);
        bool found = false;
        for (const auto& tile : saved->allKnownTileCoords()) {
            const Page* page = saved->getTile(tile.first, tile.second);
            if (!page) {
                continue;
            }
            for (const auto& object : page->objects) {
                found |= object->type() == QLatin1String("textbox") && static_cast<TextBoxObject&>(*object).lineStep == 60 && object->position == where;
            }
        }
        check(found, "saved");
    }

    static void textPhone()
    {
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Stage stage({360, 760});
        open(stage, make(QStringLiteral("Words"), 2));
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        const qreal zoom = stage.view()->zoomLevel();
        const QPointF pan = stage.view()->panOffset();
        Q::touch(stage, {180, 400});
        stage.app.form().setKeyboard(300);
        Q::pump(700);
        const QQuickItem* bar = Q::Stage::find(stage.app.root(), QLatin1String("textBar"));
        const auto barTop = [&] { return bar->mapToScene(QPointF()).y(); };
        const qreal closer = stage.view()->zoomLevel();
        check(wordsOf(stage).isOn() && closer > 1.3 * zoom && closer * 16 >= 14, "the page comes closer");
        const auto seen = [&] {
            const QRectF caret = editorOf(stage).caret();
            const bool ok = caret.left() >= 0 && caret.right() <= 360 && caret.top() > 40 && caret.bottom() < barTop();
            if (!ok) {
                printf("       %g %g %g %g bar %g\n", caret.left(), caret.top(), caret.right(), caret.bottom(), barTop());
            }
            return ok;
        };
        check(seen(), "so that one sees where one writes");
        type(stage, QStringLiteral("many words that go on and on until they reach the edge of the page and beyond"));
        Q::pump(400);
        check(seen(), "also in long lines");
        for (const char* name : {"textStyle", "textBold", "textColor", "textList", "textUndo", "textMore", "textDone"}) {
            const QQuickItem* button = stage.in("textBar", name);
            const QRectF at = button ? QRectF(button->mapToScene(QPointF()), QSizeF(button->width(), button->height())) : QRectF();
            check(button && button->isVisible() && at.left() >= 0 && at.right() <= 360 && at.width() >= 44, name);
        }
        editorOf(stage).act(QStringLiteral("text.formula"));
        Q::pump(300);
        for (const char* name : {"signFraction", "signMore", "formulaOwn", "signNext", "formulaDone"}) {
            const QQuickItem* button = stage.in("textBar", name);
            const QRectF at = button ? QRectF(button->mapToScene(QPointF()), QSizeF(button->width(), button->height())) : QRectF();
            check(button && button->isVisible() && at.left() >= 0 && at.right() <= 360 && at.width() >= 44, name);
        }
        shot(stage, "ownFormulaPhone");
        stage.click("textBar", "formulaDone");
        stage.click("textBar", "textDone");
        stage.app.form().setKeyboard(0);
        Q::pump(700);
        check(qFuzzyCompare(stage.view()->zoomLevel(), zoom) && (stage.view()->panOffset() - pan).manhattanLength() < 40, "and goes back");

        // A canvas is a notepad
        open(stage, make(QStringLiteral("Pad"), 0, true));
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        Q::touch(stage, {200, 300});
        Q::pump(500);
        type(stage, QStringLiteral("notes"));
        const QRectF box = wordsOf(stage).box();
        check(wordsOf(stage).isOn() && box.left() >= 0 && box.left() < 30 && box.right() > 320 && box.right() <= 360, "a text as wide as the screen");
        stage.click("textBar", "textDone");
        Q::pump(300);
        check(boxes(stage).size() == 1, "is on it");
        const qreal x = stage.view()->panOffset().x(), y = stage.view()->panOffset().y();
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, {180, 500}}});
        for (int i = 1; i <= 8; ++i) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, QPointF(180 - 4 * i, 500 - 20 * i)}});
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, {148, 340}}});
        Q::pump(700);
        check(stage.view()->panOffset().y() > y + 50 && qAbs(stage.view()->panOffset().x() - x) < 0.5, "a finger moves it up and down, not sideways");
    }

    static void textLinks()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Words"), 5));
        QuickTools& tools = part<QuickTools>(stage);
        tools.pick(QStringLiteral("text"));
        Q::click(stage, {600, 300});
        Q::pump(150);
        type(stage, QStringLiteral("see there"));
        combine(stage, Qt::Key_Left, Qt::ControlModifier | Qt::ShiftModifier);
        stage.click("textBar", "textLink");
        Q::pump(300);
        Q::type(stage, QStringLiteral("9"));
        stage.click("sheet", "ok");
        Q::pump(300);
        check(editorOf(stage).look().link.isEmpty(), "there is no page 9");
        stage.click("textBar", "textLink");
        Q::pump(300);
        Q::type(stage, QStringLiteral("4"));
        stage.click("sheet", "ok");
        Q::pump(300);
        check(editorOf(stage).look().link == QLatin1String("speedynote:page/") + stage.notebook()->pageUuidAt(3), "a link to page 4");
        combine(stage, Qt::Key_End);
        type(stage, QStringLiteral(" www.example.org "));
        const auto pieces = editorOf(stage).content().paragraphs().first().pieces;
        check(std::any_of(pieces.begin(), pieces.end(), [](const TextPiece& p) { return p.link.endsWith(QLatin1String("www.example.org")); }), "an address becomes one by itself");
        Q::key(stage, Qt::Key_Escape);
        Q::pump(100);
        stage.view()->putDownSelection();
        tools.pick(QStringLiteral("pen"));
        const auto cornerNow = [&] {
            const TextBoxObject* box = boxes(stage).first();
            return stage.view()->documentToViewport(stage.view()->pagePosition(0) + box->position)
                + Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
        };
        Q::touch(stage, cornerNow() + QPointF(55, 18) * stage.view()->zoomLevel());
        Q::pump(500);
        check(stage.app.pageNumber() == 4, "a tap goes there");

        // Copied from what is selected
        stage.app.goToPage(1);
        Q::pump(400);
        Q::touch(stage, cornerNow() + QPointF(boxes(stage).first()->size.width() - 10, 18) * stage.view()->zoomLevel());
        Q::pump(200);
        check(stage.view()->hasSelectedObjects(), "beside the words it is chosen");
        wordsOf(stage).copyPlace();
        check(QGuiApplication::clipboard()->text().startsWith(QLatin1String("speedynote:page/") + stage.notebook()->pageUuidAt(0) + QLatin1Char('?')), "a link to it");
    }

    /// The end of the page, and everything else that shows text
    static void textElsewhere()
    {
        Stage stage;
        const QString path = make(QStringLiteral("Words"), 2);
        open(stage, path);
        const QSizeF page = stage.notebook()->pageSizeAt(0);
        stage.view()->setPanOffset({0, page.height() - 500});
        Q::pump(200);
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        PagesModel& pages = pagesOf(stage);
        Q::pump(500);
        const int drawn = pages.pictures().drawn();
        const QPointF at = stage.view()->documentToViewport({200, page.height() - 60}) + Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
        Q::click(stage, at);
        Q::pump(150);
        type(stage, QStringLiteral("# Zebra\n"));
        for (int i = 0; i < 6; ++i) {
            type(stage, QStringLiteral("line\n"));
        }
        type(stage, QStringLiteral("- end"));
        check(wordsOf(stage).isOn() && editorOf(stage).content().toPlain().count(QLatin1Char('\n')) == 7, "at the end of the page there is room for more: the text goes up");
        Q::key(stage, Qt::Key_Escape);
        Q::pump(200);
        const TextBoxObject* box = boxes(stage).value(0);
        check(box && box->position.y() + box->size.height() <= page.height() + 0.5 && box->asStyled().paragraphs().first().heading == 1, "and stays on it");
        check(wait([&] { return pages.pictures().drawn() > drawn; }, 4000), "the small picture is new");

        FindModel& find = part<FindModel>(stage);
        find.setOpen(true);
        find.setText(QStringLiteral("zebra"));
        check(wait([&] { return !find.isBusy() && find.count() == 1; }), "found");
        find.setText(QStringLiteral("# zebra"));
        Q::pump(600);
        check(wait([&] { return !find.isBusy() && find.count() == 0; }), "as it is read, not as Markdown");
        find.setOpen(false);

        stage.app.run(QStringLiteral("file.save"));
        Q::pump(500);
        const QString file = s_folder + QStringLiteral("/Words.pdf");
        part<Shelf>(stage).write({path}, {{QStringLiteral("kind"), QStringLiteral("pdf")}}, file);
        check(wait([&] { return QFileInfo::exists(file) && stage.app.talk().work().isEmpty(); }), "exported");
        const auto pdf = Document::createForPdf(QStringLiteral("Words"), file);
        check(pdf && pdf->pdfPageCount() == 2, "as a PDF");
        const QImage there = pdf ? pdf->renderPdfPageToImage(0, 96.0) : QImage();
        const auto dark = [&](const QImage& in, const QRectF& where) {
            const qreal scale = in.width() / page.width();
            int count = 0;
            for (int y = int(where.top() * scale); y < int(where.bottom() * scale) && y < in.height(); ++y) {
                for (int x = int(where.left() * scale); x < int(where.right() * scale) && x < in.width(); ++x) {
                    count += qGray(in.pixel(x, y)) < 100;
                }
            }
            return count;
        };
        if (box && !there.isNull()) {
            const int all = dark(there, QRectF(box->position, box->size));
            printf("       %d dark dots in the PDF\n", all);
            check(all > 300, "with the text in it");
        }
    }

    // ===== Annotations and notes (Phase 5) =====

    static QuickCards& cardsOf(Stage& stage) { return part<QuickCards>(stage); }
    static QPointF canvasCorner(Stage& stage) { return Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF()); }
    /// Where a place of a page is in the window
    static QPointF at(Stage& stage, const QPointF& onPage, int page = 0)
    {
        const QPointF in = stage.notebook()->isEdgeless() ? QPointF() : stage.view()->pagePosition(page);
        return stage.view()->documentToViewport(in + onPage) + canvasCorner(stage);
    }
    /// On the first page, and nothing is there
    static QPointF bare(Stage& stage)
    {
        QPointF spot(at(stage, {60, 0}).x(), qMin(stage.content()->height() - 40.0, at(stage, {60, 1000}).y()));
        // The bar for text lies there, if the system has put up its keyboard
        while (spot.y() > 200 && !qobject_cast<CanvasItem*>(QuickInput::of(stage.content())->itemAt(spot))) {
            spot.ry() -= 20;
        }
        return spot;
    }
    static QList<LinkObject*> links(Stage& stage, int page = 0)
    {
        QList<LinkObject*> all;
        const auto from = [&](const Page* on) {
            for (const auto& object : on->objects) {
                if (auto* link = dynamic_cast<LinkObject*>(object.get())) {
                    all += link;
                }
            }
        };
        if (!stage.notebook()->isEdgeless()) {
            from(stage.notebook()->page(page));
        } else {
            for (const auto& tile : stage.notebook()->allLoadedTileCoords()) {
                from(stage.notebook()->getTile(tile.first, tile.second));
            }
        }
        return all;
    }
    static QVariantList things(Stage& stage) { return cardsOf(stage).card().value(QStringLiteral("things")).toList(); }
    static QString thing(Stage& stage, int which, const char* what) { return things(stage).value(which).toMap().value(QLatin1String(what)).toString(); }
    static QPointF middle(const QQuickItem* item) { return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)); }
    static LinkObject* putSign(Stage& stage, int page, const QPointF& onPage, const QStringList& notes, bool pinned = false, const QString& about = {})
    {
        auto link = std::make_unique<LinkObject>();
        link->position = onPage;
        link->description = about;
        link->pinned = pinned;
        for (const QString& text : notes) {
            MarkdownNote note = Annotations::newNote(about);
            note.content = text;
            stage.notebook()->saveNote(note);
            LinkSlot slot;
            slot.type = LinkSlot::Type::Markdown;
            slot.markdownNoteId = note.id;
            link->attach(slot);
        }
        LinkObject* made = link.get();
        stage.notebook()->page(page)->addObject(std::move(link));
        stage.notebook()->markPageDirty(page);
        return made;
    }

    /// Something on page 1 was changed by the test itself.
    static void tellCards(Stage& stage)
    {
        DocumentChange change;
        change.kind = DocumentChange::Kind::Content;
        change.origin = DocumentChange::Origin::Program;
        change.page = 0;
        emit stage.view()->session()->changed(change);
    }

    static void hoverPen(Stage& stage, QPointF at)
    {
        static const QPointingDevice device(QStringLiteral("test pen in the air"), 79, QInputDevice::DeviceType::Stylus, QPointingDevice::PointerType::Pen,
                                            QInputDevice::Capability::Position | QInputDevice::Capability::Pressure | QInputDevice::Capability::Hover, 1, 1);
        QTabletEvent event(QEvent::TabletMove, &device, at, stage.content()->mapToGlobal(at), 0.0, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
        QCoreApplication::sendEvent(stage.content(), &event);
    }

    static void notes()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Notes"), 3));
        QuickTools& tools = part<QuickTools>(stage);
        QuickCards& cards = cardsOf(stage);
        tools.pick(QStringLiteral("pen"));
        const qsizetype strokes = Q::strokes(*stage.notebook());
        tools.pick(QStringLiteral("note"));
        Q::pump(100);
        check(!cards.wanted().isEmpty() && Q::Stage::find(stage.app.root(), QLatin1String("wanted"))->isVisible(), "a note: where?");
        check(stage.app.back() && cards.wanted().isEmpty(), "one can go back");
        tools.pick(QStringLiteral("note"));
        Q::click(stage, at(stage, {300, 250}));
        Q::pump(300);
        check(cards.isOpen() && wordsOf(stage).isOn() && wordsOf(stage).isNote() && cards.writing() == 0, "a tap, and one can write");
        check(links(stage).isEmpty(), "nothing is on the page yet");
        Q::key(stage, Qt::Key_Escape);
        Q::pump(200);
        check(!cards.isOpen() && links(stage).isEmpty() && !stage.view()->canUndo(), "nothing written: nothing is left");

        tools.pick(QStringLiteral("note"));
        Q::click(stage, at(stage, {300, 250}));
        Q::pump(300);
        type(stage, QStringLiteral("a bold idea"));
        Q::key(stage, Qt::Key_Left, {}, Qt::ControlModifier | Qt::ShiftModifier);
        combine(stage, Qt::Key_B);
        combine(stage, Qt::Key_U);
        const QQuickItem* card = Q::Stage::find(stage.app.root(), QLatin1String("card"));
        const auto rect = [](const QQuickItem* item) { return QRectF(item->mapToScene(QPointF()), QSizeF(item->width(), item->height())); };
        check(rect(card).contains(editorOf(stage).caret()), "the cursor is in the card");
        const QQuickItem* bar = Q::Stage::find(stage.app.root(), QLatin1String("textBar"));
        check(bar->isVisible() && !rect(bar).intersects(rect(card)), "the bar is beside it");
        check(!stage.in("textBar", "textUnderline")->isVisible() && !stage.in("textBar", "textColor")->isVisible() && stage.in("textBar", "textBold")->isVisible(),
              "with what a note can be");
        Q::key(stage, Qt::Key_Escape);
        Q::pump(200);
        check(cards.isOpen() && cards.writing() < 0, "Escape is done with writing");
        check(links(stage).size() == 1 && links(stage).first()->filledSlotCount() == 1, "there is a sign");
        const QString id = links(stage).first()->linkSlots.first().markdownNoteId;
        check(stage.notebook()->note(id).content.trimmed() == QLatin1String("a bold **idea**"), "with the note, as Markdown");
        printf("       %s\n", qPrintable(stage.notebook()->note(id).content));
        Q::key(stage, Qt::Key_Escape);
        Q::pump(250);
        check(!cards.isOpen() && tools.tool() == QLatin1String("pen") && Q::strokes(*stage.notebook()) == strokes, "again, and it is closed; the pen is still in hand");
        stage.app.run(QStringLiteral("edit.undo"));
        check(links(stage).isEmpty() && !stage.notebook()->note(id).isValid(), "one step takes it away");
        stage.app.run(QStringLiteral("edit.redo"));
        check(links(stage).size() == 1 && stage.notebook()->note(id).content.contains(QLatin1String("idea")), "and brings it back");

        // Open and write on
        const QPointF sign = at(stage, links(stage).first()->iconRect().center());
        Q::click(stage, sign);
        Q::pump(300);
        check(cards.isOpen() && things(stage).size() == 1 && Q::strokes(*stage.notebook()) == strokes, "a click on the sign opens it, and draws nothing");
        Q::click(stage, sign);
        Q::pump(250);
        check(!cards.isOpen(), "another one closes it");
        Q::touch(stage, sign);
        Q::pump(300);
        check(cards.isOpen(), "a finger, too");
        const QByteArray before = stage.notebook()->noteData(id);
        QQuickItem* text = stage.in("card", "noteText");
        Q::click(stage, middle(text));
        Q::pump(200);
        check(cards.writing() == 0 && wordsOf(stage).isOn(), "a click on the words: one can write");
        Q::key(stage, Qt::Key_Escape);
        Q::pump(100);
        check(stage.notebook()->noteData(id) == before, "nothing written, nothing changed");
        Q::click(stage, middle(text));
        Q::pump(200);
        combine(stage, Qt::Key_End);
        type(stage, QStringLiteral(" more\n[] one\ntwo"));
        Q::pump(100);
        check(rect(card).contains(editorOf(stage).caret()), "the card grows with it");
        Q::click(stage, bare(stage));
        Q::pump(300);
        check(!cards.isOpen() && !wordsOf(stage).isOn(), "a click on the page ends it all");
        const QString now = stage.notebook()->note(id).content;
        printf("       %s\n", qPrintable(QString(now).replace(QLatin1Char('\n'), QLatin1String(" / "))));
        check(now.contains(QLatin1String("more")) && now.contains(QLatin1String("[ ] ")), "and it is kept");
        stage.view()->undo();  // the dot that the click made, if any
        if (stage.notebook()->note(id).content == now) {
            stage.view()->undo();
        }
        check(stage.notebook()->note(id).content.trimmed() == QLatin1String("a bold **idea**"), "writing was one step");
        stage.app.run(QStringLiteral("edit.redo"));
        check(stage.notebook()->note(id).content == now, "there and back");

        // Boxes can be ticked without writing
        Q::click(stage, sign);
        Q::pump(300);
        text = stage.in("card", "noteText");
        for (qreal y = 4; y < text->height() && !stage.notebook()->note(id).content.contains(QLatin1String("[x]")); y += 8) {
            Q::click(stage, text->mapToScene({8, y}));
            Q::pump(80);
            if (cards.writing() >= 0) {
                Q::key(stage, Qt::Key_Escape);
                Q::pump(80);
            }
        }
        check(stage.notebook()->note(id).content.contains(QLatin1String("[x]")) && cards.writing() < 0, "a box is ticked with a tap");

        // Several, and away with one
        stage.click("card", "attach");
        Q::pump(200);
        stage.click("cardMenu", "entry0");
        Q::pump(300);
        check(cards.writing() == 1, "another note");
        type(stage, QStringLiteral("the second"));
        Q::key(stage, Qt::Key_Escape);
        Q::pump(200);
        check(things(stage).size() == 2 && thing(stage, 1, "text").trimmed() == QLatin1String("the second"), "is below the first one");
        const QString second = thing(stage, 1, "note");
        cards.remove(1);
        check(things(stage).size() == 1 && !stage.notebook()->note(second).isValid(), "and gone");
        stage.view()->undo();
        Q::pump(100);
        check(things(stage).size() == 2 && stage.notebook()->note(second).isValid(), "and back, while the card is open");
        cards.erase();
        Q::pump(200);
        check(!cards.isOpen() && links(stage).isEmpty() && !stage.notebook()->note(id).isValid(), "all of it deleted");
        stage.view()->undo();
        check(links(stage).size() == 1 && stage.notebook()->note(id).isValid() && stage.notebook()->note(second).isValid(), "and back with both notes");

        // Saved and opened again
        stage.app.run(QStringLiteral("file.save"));
        Q::pump(400);
        const auto again = Document::loadBundle(s_folder + QStringLiteral("/Notes.snb"));
        check(again && again->note(id).content.contains(QLatin1String("[x]")) && again->note(second).isValid(), "it is in the notebook");

        // The pen opens it, too, and hovering is enough. Elsewhere it writes
        Q::pen(stage, QEvent::TabletPress, sign);
        Q::pen(stage, QEvent::TabletRelease, sign);
        Q::pump(300);
        check(cards.isOpen(), "a tap of the pen");
        cards.close();
        Q::pump(200);
        hoverPen(stage, sign);
        Q::pump(600);
        check(cards.isOpen(), "or hovering above it");
        const qsizetype drawn = Q::strokes(*stage.notebook());
        stage.write(at(stage, {150, 500}), at(stage, {350, 520}));
        Q::pump(100);
        check(!cards.isOpen() && Q::strokes(*stage.notebook()) == drawn + 1, "the pen goes on writing, and the card closes");
    }

    static void notesOnWords()
    {
        Stage stage;
        open(stage, makePdf(QStringLiteral("Script"), 3));
        QuickTools& tools = part<QuickTools>(stage);
        QuickCards& cards = cardsOf(stage);
        const auto choose = [&] {
            tools.pick(QStringLiteral("highlighter"));
            Q::pump(200);
            const qreal unit = 96.0 / 72.0;
            stage.write(at(stage, {84 * unit, (842 - 705) * unit}), at(stage, {200 * unit, (842 - 705) * unit}));
            Q::pump(300);
        };
        choose();
        if (links(stage).isEmpty()) {
            check(stage.app.selected().value(QStringLiteral("kind")) == QLatin1String("text"), "words of the PDF are chosen");
            check(stage.click("selection", "highlight"), "a button");
        }
        Q::pump(200);
        check(links(stage).size() == 1 && links(stage).first()->region.isEmpty() == false, "they are highlighted");
        LinkObject* mark = links(stage).value(0);
        if (!mark) {
            return;
        }
        tools.pick(QStringLiteral("pen"));
        stage.view()->putDownSelection();
        Q::pump(100);
        const QPointF on = at(stage, mark->boundingRect().center());
        Q::touch(stage, on);
        Q::pump(200);
        check(!cards.isOpen() && stage.app.selected().value(QStringLiteral("marked")).toBool(), "nothing is in it: a tap chooses it");
        const QColor was = mark->region.color;
        stage.app.recolorSelection(QColor(29, 153, 243));
        check(links(stage).first()->region.color != was && links(stage).first()->region.color.alpha() < 255, "another colour");
        stage.app.run(QStringLiteral("annotation.style_2"));
        check(links(stage).first()->region.style == HighlightRegion::Style::Underline, "another style");
        stage.view()->undo();
        stage.view()->undo();
        check(links(stage).first()->region.color == was && links(stage).first()->region.style == HighlightRegion::Style::Cover, "two steps");
        stage.view()->selectOnly(links(stage).first());
        Q::pump(100);
        stage.click("selection", "note");
        Q::pump(300);
        check(cards.isOpen() && cards.writing() == 0, "a note about it");
        type(stage, QStringLiteral("important"));
        Q::key(stage, Qt::Key_Escape);
        Q::pump(150);
        check(things(stage).size() == 1 && cards.card().value(QStringLiteral("words")).toString().contains(QLatin1String("Kernel")), "the card says what it is about");
        cards.close();
        Q::pump(250);
        Q::touch(stage, on);
        Q::pump(300);
        check(cards.isOpen(), "now a tap opens the note");
        cards.select();
        Q::pump(100);
        stage.app.run(QStringLiteral("annotation.adjust"));
        check(stage.app.selected().value(QStringLiteral("adjusting")).toBool(), "larger or smaller");
        stage.app.run(QStringLiteral("annotation.adjust"));

        // Straight from the words to a note
        stage.view()->putDownSelection();
        stage.app.goToPage(2);
        Q::pump(300);
        check(wait([&] { return stage.notebook()->pageCount() == 3; }), "page 2");
    }

    static void noteLinks()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Links"), 30));
        QuickCards& cards = cardsOf(stage);
        part<QuickTools>(stage).pick(QStringLiteral("pen"));
        LinkObject* link = putSign(stage, 0, {300, 250}, {QStringLiteral("about this")});
        const QString id = link->id;
        const QPointF sign = at(stage, link->iconRect().center());
        const QPointF pan = stage.view()->panOffset();
        Q::click(stage, sign);
        Q::pump(300);
        cards.addPlace();
        Q::pump(150);
        check(!cards.isOpen() && !cards.wanted().isEmpty(), "a place: where?");
        stage.app.goToPage(20);
        Q::pump(500);
        Q::click(stage, at(stage, {200, 300}, 19));
        Q::pump(400);
        check(cards.isOpen() && things(stage).size() == 2 && thing(stage, 1, "kind") == QLatin1String("place"), "it is in the card");
        check((stage.view()->panOffset() - pan).manhattanLength() < 2.0, "and we are where we were");
        QQuickItem* there = stage.in("card", "thing1");
        Q::click(stage, there->mapToScene({30, 22}));
        Q::pump(500);
        check(stage.app.pageNumber() == 20 && !cards.isOpen() && cards.arrived().width() > 0, "a click goes there, and a ring shows the place");
        check(cards.canGoBack() && stage.app.talk().canUndo(), "with a way back");
        stage.click("told", "undoTold");
        Q::pump(500);
        check(stage.app.pageNumber() == 1 && cards.isOpen() && !cards.canGoBack(), "to the card");

        cards.addLink();
        Q::pump(300);
        Q::type(stage, QStringLiteral("www.example.org/a"));
        stage.click("sheet", "ok");
        Q::pump(300);
        check(things(stage).size() == 3 && thing(stage, 2, "address") == QLatin1String("https://www.example.org/a") && thing(stage, 2, "text") == QLatin1String("example.org/a"), "a link to a page of the web");
        for (int i = 0; i < 4; ++i) {
            LinkSlot place;
            place.type = LinkSlot::Type::Position;
            place.targetPageUuid = stage.notebook()->pageUuidAt(3 + i);
            Annotations::attach(*stage.view()->session(), nullptr, {stage.notebook()->pageUuidAt(0), {0, 0}, id}, place);
        }
        Q::pump(200);
        check(things(stage).size() == 7 && thing(stage, 6, "text").contains(QLatin1Char('7')), "seven things, there is no end at three");
        const QQuickItem* scroll = stage.in("card", "thing6");
        check(scroll && scroll->isVisible(), "all of them are in the card");
        stage.notebook()->clearModified();
        stage.view()->undo();
        Q::pump(100);
        check(things(stage).size() == 6, "one step back while it is open");
        cards.close();
        Q::pump(200);

        // Only one place: straight there
        auto one = std::make_unique<LinkObject>();
        one->position = {500, 600};
        LinkSlot to;
        to.type = LinkSlot::Type::Position;
        to.targetPageUuid = stage.notebook()->pageUuidAt(9);
        to.targetPosition = {100, 100};
        one->attach(to);
        const QPointF onIt = at(stage, one->iconRect().center());
        stage.notebook()->page(0)->addObject(std::move(one));
        Q::click(stage, onIt);
        Q::pump(500);
        check(stage.app.pageNumber() == 10 && !cards.isOpen(), "a sign with one place leads straight there");
        stage.app.run(QStringLiteral("navigation.back"));
        Q::pump(400);
        check(stage.app.pageNumber() == 1 && !cards.isOpen(), "and back");
        stage.view()->session()->deletePages({9});
        Q::pump(300);
        Q::click(stage, onIt);
        Q::pump(300);
        check(stage.app.pageNumber() == 1 && !stage.app.talk().told().isEmpty(), "its page is deleted: it says so");
    }

    static void pinned()
    {
        Settings::set(Option::sidebarOpen, false);
        Stage stage({1400, 900});
        open(stage, make(QStringLiteral("Pinned"), 12));
        QuickCards& cards = cardsOf(stage);
        part<QuickTools>(stage).pick(QStringLiteral("pen"));
        stage.view()->setZoomLevel(0.8);
        LinkObject* link = putSign(stage, 0, {400, 300}, {QStringLiteral("beside the page")});
        Q::pump(100);
        check(!stage.view()->hasBeside(), "no space beside the page");
        Q::click(stage, at(stage, link->iconRect().center()));
        Q::pump(300);
        check(stage.click("card", "pin"), "the pin");
        Q::pump(400);
        QQuickItem* desk = Q::Stage::find(stage.app.root(), QLatin1String("desk"));
        const auto pin = [&](int which = 0) -> QQuickItem* {
            QList<QQuickItem*> all;
            for (const QQuickItem* place : desk->childItems()) {
                for (QQuickItem* child : place->childItems()) {
                    if (child->objectName() == QLatin1String("pinned")) {
                        all += child;
                    }
                }
            }
            return all.value(which);
        };
        const auto rect = [](const QQuickItem* item) { return QRectF(item->mapToScene(QPointF()), item->mapToScene(QPointF(item->width(), item->height()))); };
        check(!cards.isOpen() && pin() && links(stage).first()->pinned, "the card lies beside the page");
        if (!pin()) {
            return;
        }
        const auto lies = [&] {
            const QRectF page = QRectF(at(stage, {}), at(stage, QPointF(stage.notebook()->pageSizeAt(0).width(), stage.notebook()->pageSizeAt(0).height())));
            const QRectF card = rect(pin()), sign(at(stage, link->position), QSizeF(1, 1));
            const bool ok = card.left() > page.right() && card.left() < page.right() + 40 && qAbs(card.top() - sign.top()) < 3.0;
            if (!ok) {
                printf("       card %g %g page to %g sign %g\n", card.left(), card.top(), page.right(), sign.top());
            }
            return ok;
        };
        check(lies(), "at the height of its sign");
        check(rect(pin()).right() <= stage.content()->width(), "it can be seen, the page has made room");
        check(stage.view()->hasBeside(), "there is space for it");

        // It follows the page, in the same frame
        stage.view()->setPanOffset(stage.view()->panOffset() + QPointF(0, 120));
        Q::pump(60);
        check(lies(), "it moves with it");
        stage.view()->setZoomLevel(1.1);
        Q::pump(60);
        check(lies() && qAbs(rect(pin()).width() - 1.1 * QuickCards::cardWidth()) < 1.0, "and grows with it");
        stage.view()->setZoomLevel(0.8);
        stage.view()->setPanOffset({stage.view()->panOffset().x(), -50});
        Q::pump(300);

        // Fingers move the page there, too
        const QPointF on = middle(pin());
        shot(stage, "card-pinned");
        const qreal y = stage.view()->panOffset().y(), x = stage.view()->panOffset().x();
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, on}});
        for (int i = 1; i <= 8; ++i) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, on - QPointF(0, 15 * i)}});
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, on - QPointF(4, 120)}});
        wait([&] { return stage.view()->panOffset().y() > y + 80; });  // it coasts on
        printf("       (from %g to %g)\n", y, stage.view()->panOffset().y());
        check(qAbs(stage.view()->panOffset().x() - x) < 0.5, "only up and down");
        check(stage.view()->panOffset().y() > y + 80 && !cards.isOpen(), "a finger on the card moves the page");
        stage.view()->setPanOffset({stage.view()->panOffset().x(), -50});
        Q::pump(300);
        Q::touch(stage, middle(pin()));
        Q::pump(300);
        check(cards.isOpen() && pin()->opacity() == 0.0, "a tap opens it in its place");
        const QRectF live = rect(Q::Stage::find(stage.app.root(), QLatin1String("card")));
        check(live.contains(rect(pin()).center()) && qAbs(live.top() - rect(pin()).top()) < 4, "right there");
        Q::touch(stage, middle(stage.in("card", "noteText")));
        Q::pump(200);
        check(cards.writing() == 0, "and another one writes");
        combine(stage, Qt::Key_End);
        type(stage, QStringLiteral(", and more"));
        Q::click(stage, at(stage, {100, 700}));
        Q::pump(300);
        stage.view()->undo();
        stage.view()->redo();
        check(!cards.isOpen() && pin() && pin()->property("card").toMap().value(QStringLiteral("things")).toList().first().toMap().value(QStringLiteral("text")).toString().contains(QLatin1String("more")),
              "what was written is in the pinned one");

        // Several at the same height make room for each other
        for (int i = 0; i < 4; ++i) {
            putSign(stage, 0, {300, 300.0 + i}, {QStringLiteral("card %1").arg(i)}, true, QStringLiteral("number %1").arg(i));
        }
        tellCards(stage);
        Q::pump(400);
        QList<QRectF> all;
        for (int i = 0; i < 5; ++i) {
            check(pin(i) != nullptr, "one of five");
            all += pin(i) ? rect(pin(i)) : QRectF();
        }
        std::sort(all.begin(), all.end(), [](const QRectF& a, const QRectF& b) { return a.top() < b.top(); });
        bool apart = true;
        for (int i = 1; i < all.size(); ++i) {
            apart &= all.at(i).top() >= all.at(i - 1).bottom();
        }
        check(apart, "none lies on another");
        for (int i = 0; i < 45; ++i) {
            putSign(stage, 0, {300, 20.0 * i}, {QStringLiteral("card %1").arg(i)}, true, QStringLiteral("number %1").arg(i));
        }
        tellCards(stage);
        Q::pump(500);
        check(pin(49) && pin(49)->property("folded").toBool() && pin(49)->height() < 40, "fifty: each is one line");
        const QRectF last = rect(pin(49));
        check(last.bottom() <= at(stage, {0, qreal(stage.notebook()->pageSizeAt(0).height())}).y() + 1, "all of them beside their page");

        // One writes on such a page, and nothing is looked at again for that
        const qsizetype strokes = Q::strokes(*stage.notebook());
        const QPointF from = at(stage, {120, 400});
        Q::pen(stage, QEvent::TabletPress, from);
        for (int i = 1; i <= 6; ++i) {
            Q::pen(stage, QEvent::TabletMove, from + QPointF(8 * i, 5 * i));
        }
        Q::pen(stage, QEvent::TabletRelease, from + QPointF(48, 30));
        check(Q::strokes(*stage.notebook()) == strokes + 1, "one can write there");
        check(cards.m_stale.isEmpty() && !cards.m_lookSoon.isActive(), "which costs nothing for the cards");

        // Only pages in view, and nothing is left when they are gone
        stage.app.goToPage(8);
        Q::pump(400);
        check(!pin(), "none beside another page");
        stage.app.goToPage(1);
        check(wait([&] { return pin(49) != nullptr; }), "there again");
        for (LinkObject* one : links(stage)) {
            cards.unpin(one->id);
        }
        Q::pump(300);
        stage.view()->undo();
        Q::pump(300);
        check(cards.pinned()->rowCount() == 1 && stage.view()->hasBeside(), "undo brings one back, and the space");
        stage.view()->redo();
        Q::pump(300);
        check(!pin() && !stage.notebook()->hasPinnedCards(), "all taken off");
        check(!stage.view()->hasBeside(), "the space beside the page is gone");
    }

    static void pinnedOnCanvas()
    {
        Stage stage;
        open(stage, make(QStringLiteral("Free"), 0, true));
        QuickCards& cards = cardsOf(stage);
        part<QuickTools>(stage).pick(QStringLiteral("note"));
        Q::click(stage, at(stage, {200, 200}));
        Q::pump(300);
        type(stage, QStringLiteral("floats"));
        Q::key(stage, Qt::Key_Escape);
        Q::pump(150);
        check(links(stage).size() == 1, "a note on a canvas without edges");
        cards.pin(true);
        Q::pump(300);
        const auto pin = [&] { return stage.in("desk", "pinned"); };
        check(pin() != nullptr, "pinned it lies on the canvas");
        if (!pin()) {
            return;
        }
        const QPointF was = pin()->mapToScene(QPointF());
        const QPointF grip = middle(stage.in("pinned", "grip"));
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, grip}});
        for (int i = 1; i <= 10; ++i) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, grip + QPointF(10 * i, 5 * i)}});
            Q::pump(10);
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, grip + QPointF(100, 50)}});
        Q::pump(200);
        const QPointF by = pin()->mapToScene(QPointF()) - was;
        check((by - QPointF(100, 50)).manhattanLength() < 14, "and can be moved by its head");
        printf("       (by %g, %g)\n", by.x(), by.y());
        stage.view()->undo();
        Q::pump(200);
        check((pin()->mapToScene(QPointF()) - was).manhattanLength() < 2, "one step");
        const QPointF before = links(stage).first()->position;
        stage.view()->setPanOffset(stage.view()->panOffset() + QPointF(-3000, 5000));
        Q::pump(300);
        check(!pin() || !QRectF(0, 0, 1200, 800).contains(pin()->mapToScene(QPointF())), "elsewhere it isn't seen");
        check(links(stage).isEmpty() || links(stage).first()->position == before, "and stays where it was");
    }

    static void notesPhone()
    {
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Stage stage({360, 760});
        open(stage, make(QStringLiteral("Phone"), 2));
        QuickCards& cards = cardsOf(stage);
        const qreal zoom = stage.view()->zoomLevel();
        part<QuickTools>(stage).pick(QStringLiteral("note"));
        Q::touch(stage, {180, 300});
        stage.app.form().setKeyboard(300);
        Q::pump(500);
        check(cards.isOpen() && cards.writing() == 0, "one can write");
        if (!cards.isOpen()) {
            return;  // the system made the window as large as the screen
        }
        QQuickItem* card = Q::Stage::find(stage.app.root(), QLatin1String("card"));
        const QQuickItem* bar = Q::Stage::find(stage.app.root(), QLatin1String("textBar"));
        for (int i = 0; i < 12; ++i) {
            type(stage, QStringLiteral("line %1\n").arg(i));
        }
        Q::pump(200);
        const QRectF caret = editorOf(stage).caret();
        check(caret.top() > card->mapToScene(QPointF()).y() && caret.bottom() <= bar->mapToScene(QPointF()).y(), "above the keyboard and the bar");
        printf("       (card from %g, cursor %g to %g, bar %g)\n", card->mapToScene(QPointF()).y(), caret.top(), caret.bottom(), bar->mapToScene(QPointF()).y());
        check(card->mapToScene(QPointF()).y() > 40, "and not above the window");
        check(qFuzzyCompare(stage.view()->zoomLevel(), zoom), "the page stays as it is");
        stage.click("textBar", "textDone");
        stage.app.form().setKeyboard(0);
        Q::pump(500);
        check(cards.isOpen() && cards.writing() < 0 && card->mapToScene(QPointF()).y() >= 760 * 0.4 - 1, "done: it is at the lower edge");
        const QPointF head = stage.in("card", "cardHead")->mapToScene(QPointF(180, 10));
        Q::fingers(stage, QEvent::TouchBegin, {{1, QEventPoint::Pressed, head}});
        for (int i = 1; i <= 10; ++i) {
            Q::fingers(stage, QEvent::TouchUpdate, {{1, QEventPoint::Updated, head + QPointF(0, 12 * i)}});
            Q::pump(10);
        }
        Q::fingers(stage, QEvent::TouchEnd, {{1, QEventPoint::Released, head + QPointF(0, 120)}});
        Q::pump(400);
        check(!cards.isOpen(), "pulled down it closes");
        links(stage).first()->pinned = true;
        stage.notebook()->markPageDirty(0);
        tellCards(stage);
        Q::pump(300);
        check(!stage.in("desk", "pinned"), "pinned ones have no room here");
        Q::touch(stage, at(stage, links(stage).first()->iconRect().center()));
        Q::pump(400);
        check(cards.isOpen(), "their sign opens them");
    }

    static void textLinesPdf()
    {
        Stage stage;
        const QString path = makeLined(QStringLiteral("Lined"), Page::BackgroundType::Lines, 32);
        open(stage, path);
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        Q::click(stage, stage.view()->documentToViewport({200, 400}) + Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF()));
        Q::pump(150);
        type(stage, QStringLiteral("HHH\n# HH\n$$\\frac{1}{2}$$\n- HHH\nHHH"));
        Q::key(stage, Qt::Key_Escape);
        Q::pump(200);
        const TextBoxObject* box = boxes(stage).value(0);
        if (check(box != nullptr, "a text"); !box) return;
        const QRectF at(box->position, box->size);
        const QTextDocument& text = *box->ensureLayout()->document;
        QList<qreal> bases;
        for (QTextBlock block = text.begin(); block.isValid(); block = block.next()) {
            const QTextLine line = block.layout()->lineAt(0);
            bases.append(at.top() + box->ensureLayout()->contentRect.top() + block.layout()->position().y() + line.y() + line.ascent());
        }
        bases.removeAt(2);  // the formula
        stage.app.run(QStringLiteral("file.save"));
        Q::pump(500);
        const QString file = s_folder + QStringLiteral("/Lined.pdf");
        part<Shelf>(stage).write({path}, {{QStringLiteral("kind"), QStringLiteral("pdf")}}, file);
        check(wait([&] { return QFileInfo::exists(file) && stage.app.talk().work().isEmpty(); }), "exported");
        const auto pdf = Document::createForPdf(QStringLiteral("Lined"), file);
        const QImage there = pdf ? pdf->renderPdfPageToImage(0, 384.0) : QImage();
        if (check(!there.isNull(), "as a PDF"); there.isNull()) return;
        const qreal scale = there.width() / stage.notebook()->pageSizeAt(0).width();
        const auto inked = [&](int y) {
            int count = 0;
            for (int x = int(at.left() * scale); x < int((at.left() + 160) * scale); ++x) {
                count += qGray(there.pixel(x, y)) < 100;
            }
            return count > 0;
        };
        for (const qreal base : std::as_const(bases)) {
            int y = qRound((base - 6) * scale);
            while (y < there.height() && inked(y)) {
                ++y;
            }
            const qreal line = 32 * std::round(base / 32);
            const bool on = qAbs(y / scale - line) < 1.0 && qAbs(base + 0.5 - line) < 0.1;
            check(on, "in the PDF the letters stand on the line");
            if (!on) printf("       %.2f instead of %.2f\n", y / scale, line);
        }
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
            stage.click("selection", "others");
            const QVariantList others = Q::Stage::find(stage.app.root(), QLatin1String("selectionMore"))->property("entries").value<QJSValue>().toVariant().toList();
            const auto layer = std::find_if(others.cbegin(), others.cend(), [](const QVariant& e) { return e.toMap().value(QStringLiteral("key")).toString().startsWith(QLatin1String("layer ")); });
            check(layer != others.cend() && stage.click("selectionMore", qPrintable(QStringLiteral("entry%1").arg(layer - others.cbegin()))), "to the other layer");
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
        // Also out of a text
        tools->pick(QStringLiteral("text"));
        Q::click(stage, {560, 300});
        Q::pump(150);
        type(stage, QStringLiteral("Look:"));
        combine(stage, Qt::Key_V);
        Q::pump(300);
        check(objects(stage) == 3 && stage.app.selected().value(QStringLiteral("type")) == QLatin1String("image"), "beside the text that is written");
        QGuiApplication::clipboard()->clear();
    }

    /// Lets go of it there, as another app would. Is it taken?
    static bool drop(Stage& stage, const QMimeData& data, const QPointF& at)
    {
        QDragEnterEvent enter(at.toPoint(), Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(stage.content(), &enter);
        QDragMoveEvent move(at.toPoint(), Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(stage.content(), &move);
        const bool takes = move.isAccepted();
        QDropEvent let(at, Qt::CopyAction | Qt::MoveAction, &data, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(stage.content(), &let);
        Q::pump(300);
        return takes && let.isAccepted() && let.dropAction() == Qt::CopyAction;
    }

    static void dropping()
    {
        const QTemporaryDir folder;
        QImage picture(60, 40, QImage::Format_RGB32);
        QList<QUrl> urls;
        for (int i = 0; i < 25; ++i) {
            picture.fill(QColor::fromHsv(i * 14, 200, 200));
            const QString file = folder.filePath(QStringLiteral("%1.png").arg(i));
            picture.save(file);
            urls += QUrl::fromLocalFile(file);
        }
        Stage stage;
        open(stage, make(QStringLiteral("Three"), 3));
        Shell::tools(stage)->pick(QStringLiteral("pen"));
        DocumentViewport* view = stage.view();
        view->setZoomLevel(0.5);
        view->scrollToPage(1);
        Q::pump(200);
        const QPointF canvas = Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
        const auto place = [&](int page, const QPointF& at) { return canvas + view->documentToViewport(view->pageRect(page).topLeft() + at); };
        QMimeData one;
        one.setUrls({urls.first()});
        check(drop(stage, one, place(1, {300, 400})), "a picture is taken with the pen in hand");
        const auto on = [&](int page) -> const auto& { return stage.notebook()->page(page)->objects; };
        check(on(1).size() == 1 && (on(1).back()->boundingRect().center() - QPointF(300, 400)).manhattanLength() < 2.0, "it is where it was let go");
        check(stage.app.selected().value(QStringLiteral("type")) == QLatin1String("image"), "and selected");
        QMimeData raw;
        raw.setImageData(picture);
        check(drop(stage, raw, place(2, {300, 60})) && on(2).size() == 1, "one without a file, on the page that is under it");
        QMimeData other;
        other.setText(QStringLiteral("words"));
        check(!drop(stage, other, place(1, {300, 400})), "nothing else is");
        QMimeData script;
        script.setUrls({QUrl::fromLocalFile(folder.filePath(QStringLiteral("gone.txt")))});
        check(!drop(stage, script, place(1, {300, 400})) && on(1).size() == 1, "nor other files");
        QMimeData many;
        many.setUrls(urls);
        check(drop(stage, many, place(1, {100, 100})) && on(1).size() == 21, "not more than 20 at once");
        const QPointF first = on(1)[1]->position, second = on(1)[2]->position;
        check((second - first).x() > 10 && (second - first).y() > 10 && view->selectedObjects().size() == 20, "none hides another one, and all are selected");
        stage.app.run(QStringLiteral("edit.undo"));
        Q::pump(100);
        check(on(1).size() == 20, "undone one after the other");
    }

    // ===== A canvas from far away =====

    /// A line of 100 x 40 in the middle of some tiles
    static QString makeWide(const QString& name, const QVector<QPoint>& tiles)
    {
        const QString path = make(name, 1, true);
        const std::unique_ptr<Document> doc = Document::loadBundle(path);
        for (const QPoint& at : tiles) {
            VectorStroke stroke;
            stroke.id = NewId::make();
            stroke.color = Qt::black;
            stroke.baseThickness = 60;
            for (int i = 0; i <= 20; ++i) {
                stroke.points.append({QPointF(312 + i * 20, 412 + i * 10), 1.0});
            }
            stroke.updateBoundingBox();
            Page* tile = doc->getOrCreateTile(at.x(), at.y());
            tile->activeLayer()->addStroke(stroke);
            doc->markTileDirty({at.x(), at.y()});
        }
        check(doc->saveBundle(path), "a wide canvas");
        return path;
    }

    /// Light paper while the app is dark: only shown so, and pens look like their ink.
    static void darkness()
    {
        ThemeManager& theme = ThemeManager::instance();
        const auto look = [&theme](bool dark) {
            theme.setLook(dark ? ThemeManager::Look::Dark : ThemeManager::Look::Light);
            Q::pump(400);
        };
        look(false);
        ToolState::instance().load();
        Stage stage;
        open(stage, make(QStringLiteral("Night"), 1));
        Page& page = *stage.notebook()->page(0);
        page.backgroundType = Page::BackgroundType::None;
        QuickTools& tools = *Shell::tools(stage);
        tools.pick(QStringLiteral("pen"));
        tools.pickColor(1);
        tools.setColor(1, QColor(0x00, 0x44, 0xaa));
        tools.pickWidth(int(tools.widths().size()) - 1);
        const auto pixel = [&](const QPointF& at) {
            const QImage all = stage.grab();
            return all.pixelColor((at * all.devicePixelRatio()).toPoint());
        };
        const auto same = [](const QColor& a, const QColor& b) {
            return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue()) < 9;
        };
        const auto last = [&] { return page.activeLayer()->strokes().last().color; };
        const QColor blue(0x00, 0x44, 0xaa), onDark = DarkPaper::turned(blue);
        stage.write({620, 400}, {760, 400});
        check(last() == blue && same(pixel({700, 400}), blue) && tools.colorOf(QStringLiteral("pen")) == blue, "in the light: the pen, its ink and the file");
        shot(stage, "night-day");
        look(true);
        shot(stage, "night");
        check(last() == blue && same(pixel({700, 400}), onDark) && tools.colorOf(QStringLiteral("pen")) == onDark, "in the dark ink and pen are another colour, both");
        check(same(pixel({700, 460}), DarkPaper::paper(Qt::white)) && page.backgroundColor == QColor(Qt::white), "on dark paper, which is white in the file");
        stage.write({620, 500}, {760, 500});
        check(last() == blue && same(pixel({700, 500}), onDark), "written now it is the same ink");
        const QColor yellow(0xee, 0xee, 0x00);
        tools.setColor(1, yellow);
        check(tools.colors().value(1).value<QColor>() == yellow && tools.colorOf(QStringLiteral("pen")) == yellow, "the colour that is mixed is the one in the tray");
        stage.write({620, 600}, {760, 600});
        check(same(pixel({700, 600}), yellow) && last() == QColor(0xff, 0xff, 0x11) && tools.onPaper(yellow) == last(), "and on the page. On paper it is its partner");
        stage.app.talk().open(QStringLiteral("color"), {{QStringLiteral("index"), 1}});
        Q::pump(400);
        QQuickItem* onPaper = stage.in("sheet", "onPaper");
        check(onPaper && onPaper->isVisible(), "which is shown where colours are mixed");
        shot(stage, "night-mix");
        stage.app.talk().close();
        Q::pump(300);
        tools.pick(QStringLiteral("marker"));
        stage.write({560, 400}, {680, 400});
        shot(stage, "night-marker");

        // Text, while it is typed and afterwards
        tools.pick(QStringLiteral("text"));
        Q::click(stage, {620, 700});
        Q::pump(150);
        type(stage, QStringLiteral("MMMM"));
        const auto brightest = [&](const QRectF& in) {
            const QImage all = stage.grab();
            int most = 0;
            for (qreal x = in.left(); x < in.right(); x += 1) {
                for (qreal y = in.top(); y < in.bottom(); y += 1) {
                    most = std::max(most, all.pixelColor((QPointF(x, y) * all.devicePixelRatio()).toPoint()).lightness());
                }
            }
            return most;
        };
        const QRectF there(600, 670, 160, 60);
        check(brightest(there) > 170, "words are light while they are typed");
        Q::key(stage, Qt::Key_Escape);
        Q::pump(300);
        check(brightest(there) > 170 && boxes(stage).size() == 1 && boxes(stage).first()->fontColor.lightness() < 80, "and afterwards, while they are dark in the file");
        shot(stage, "night-text");

        check(NotebookPageTests::part<QuickOptions>(stage).value(QStringLiteral("book/asOnPaper")) == false, "a notebook is darkened");
        part<QuickOptions>(stage).set(QStringLiteral("book/asOnPaper"), true);
        Q::pump(300);
        tools.pick(QStringLiteral("pen"));
        check(same(pixel({700, 500}), blue) && same(pixel({700, 460}), Qt::white) && tools.colorOf(QStringLiteral("pen")) == DarkPaper::turned(yellow),
              "unless it is to be as on paper");
        shot(stage, "night-paper");
        look(false);
        check(!tools.onPaper(yellow).isValid(), "in the light there is nothing to say about paper");
        look(true);
        look(false);
    }

    static void map()
    {
        QVector<QPoint> tiles;
        for (int x = -12; x <= 12; x += 4) {
            for (int y = -8; y <= 8; y += 4) {
                tiles += QPoint(x, y);
            }
        }
        Stage stage;
        open(stage, makeWide(QStringLiteral("Wide"), tiles));
        DocumentViewport* view = stage.view();
        Pane* pane = stage.app.findChildren<Pane*>().value(0);
        const QPointF canvas = Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
        const auto dark = [&](const QPoint& tile) {
            const QPointF at = canvas + view->documentToViewport(QPointF(tile * Document::EDGELESS_TILE_SIZE) + QPointF(512, 512));
            const QImage all = stage.grab();
            const QPoint px = (at * all.devicePixelRatio()).toPoint();
            return all.rect().contains(px) ? qRed(all.pixel(px)) : -1;
        };
        const auto done = [&] {
            QElapsedTimer t;
            t.start();
            do {
                Q::pump(50);
            } while (view->m_map && (view->m_map->m_running > 0 || !view->m_map->m_wanted.isEmpty()) && t.elapsed() < 5000);
            Q::pump(100);
        };
        Shell::tools(stage)->pick(QStringLiteral("pen"));
        view->setZoomLevel(1.0);
        view->setPanOffset({100, 100});
        Q::pump(400);
        check(!view->isMap() && pane && pane->zoom() == 100, "near");
        const QRectF bounds = view->contentBounds();
        check(bounds.contains(QPointF(-12 * 1024 + 400, -8 * 1024 + 500)) && bounds.width() < 24 * 1024 + 700, "around the ink, not the tiles");
        stage.app.run(QStringLiteral("zoom.fit"));
        Q::pump(400);
        done();
        shot(stage, "map");
        check(view->isMap() && view->visibleRect().contains(bounds), "everything can be seen, from far away");
        check(view->document()->tileCount() <= ContentResidency::kMostTiles, "without having it all in memory");
        bool all = true;
        for (const QPoint& tile : std::as_const(tiles)) {
            all = all && (tile.y() == -8 || (dark(tile) >= 0 && dark(tile) < 120));  // the tray is above those
        }
        check(all && dark({2, 2}) > 200, "with all that is on it, where it is");
        printf("       (zoom %.3f, %d pictures of %d tiles)\n", view->zoomLevel(), view->m_map->kept(), view->m_map->tilesDrawn());
        const auto strokes = [&] { return view->document()->getTile(0, 0)->activeLayer()->strokeCount(); };
        const auto before = strokes();
        const QPointF pan = view->panOffset();
        stage.write({500, 400}, {600, 430});
        Q::pump(700);
        check(strokes() == before && !view->canUndo() && (view->panOffset() - pan).manhattanLength() * view->zoomLevel() > 60, "the pen moves it, and writes nothing");
        view->setPanOffset(pan);
        Q::pump(300);
        // The same undone from elsewhere, as with sync or a second view
        view->document()->getTile(4, 4)->activeLayer()->clear();
        view->document()->markTileDirty({4, 4});
        Q::pump(100);
        done();
        check(dark({4, 4}) > 200 && dark({0, 0}) < 120, "what changes meanwhile is new on it");
        // Back where it was
        stage.app.run(QStringLiteral("zoom.fit"));
        Q::pump(500);
        check(!view->isMap() && qAbs(view->zoomLevel() - 1.0) < 0.01 && (view->panOffset() - QPointF(100, 100)).manhattanLength() < 2.0, "the next time back to where one was");
        stage.app.run(QStringLiteral("zoom.fit"));
        Q::pump(500);
        const QPointF there = canvas + view->documentToViewport({8 * 1024 + 512, 4 * 1024 + 512});
        Q::touch(stage, there);
        int near = 0, bare = 0;
        for (QElapsedTimer t = [] { QElapsedTimer e; e.start(); return e; }(); t.elapsed() < 900; Q::pump(3)) {
            const QPointF at(8 * 1024 + 512, 4 * 1024 + 512);
            if (!view->visibleRect().contains(at) || view->zoomLevel() < 0.05) {
                continue;
            }
            ++near;
            const int ink = dark({8, 4});
            if (ink >= 120 && bare == 0) {
                shot(stage, "bare");
            }
            bare += ink < 120 ? 0 : 1;
        }
        printf("       (%d of %d frames without ink after the tap)\n", bare, near);
        check(near > 5 && bare == 0, "the ink stays when one goes near");
        check(!view->isMap() && view->visibleRect().contains(QPointF(8 * 1024 + 512, 4 * 1024 + 512)), "a tap goes there");
        check(view->selectedObjects().isEmpty() && strokes() == before, "and does nothing else");
        // Lost
        view->setPanOffset({40 * 1024, 4 * 1024});
        Q::pump(500);
        check(pane->way() > 170 && pane->way() < 200, "which way the notes are");
        shot(stage, "lost");
        check(stage.click("wayBack"), "a button leads there");
        Q::pump(700);
        check(pane->way() < 0 && view->visibleRect().intersects(QRectF(12 * 1024, 4 * 1024, 1024, 1024)), "to the nearest ones");
        view->setZoomLevel(0.0001);
        Q::pump(300);
        check(view->visibleRect().width() < 3 * bounds.width(), "it doesn't go out further than needed");
        // On the way out the ink is there in every frame, also what was written just now
        tiles.clear();
        for (int x = 0; x < 9; ++x) {
            for (int y = 0; y < 7; ++y) {
                tiles += QPoint(x, y);
            }
        }
        open(stage, makeWide(QStringLiteral("Out"), tiles));
        view = stage.view();
        for (const bool again : {false, true}) {
            const QPointF middle(4.5 * 1024, 3.5 * 1024);
            const auto zoom = [&](qreal to) {
                view->setZoomLevel(to);
                view->setPanOffset(middle - QPointF(view->width(), view->height()) / 2.0 / to);
            };
            zoom(view->nearZoom() * 1.05);
            Q::pump(900);
            if (again) {  // where the picture from before has none
                VectorStroke stroke = view->document()->getTile(4, 3)->activeLayer()->strokes().first();
                stroke.id = NewId::make();
                for (StrokePoint& point : stroke.points) {
                    point.pos.ry() += 300;
                }
                stroke.updateBoundingBox();
                view->document()->getTile(4, 3)->activeLayer()->addStroke(stroke);
                view->document()->markTileDirty({4, 3});
                Q::pump(50);
            }
            const auto shows = [&](qreal y) {
                const QPoint px = ((canvas + view->documentToViewport(QPointF(4 * 1024 + 512, 3 * 1024 + 512 + y))) * stage.grab().devicePixelRatio()).toPoint();
                return qRed(stage.grab().pixel(px)) < 120;
            };
            check(!view->isMap() && shows(0), "near, with its ink");
            int frames = 0, gone = 0;
            for (qreal to = 0.95; to > 0.75; to -= 0.02) {
                zoom(view->nearZoom() * to);
                for (int i = 0; i < 4; ++i) {
                    ++frames;
                    gone += shows(0) && (!again || shows(300)) ? 0 : 1;
                    Q::pump(5);
                }
            }
            printf("       (%d of %d frames without ink)\n", gone, frames);
            check(view->isMap() && gone == 0, again ? "nor is what is new" : "the ink is never gone on the way out");
            done();
            Q::pump(1500);
            check(view->isMap() && view->m_map->m_wanted.isEmpty() && shows(0) && (!again || shows(300)), "and then there are pictures");
        }
        // One that is small
        open(stage, makeWide(QStringLiteral("Small"), {{0, 0}}));
        Q::pump(300);
        stage.app.run(QStringLiteral("zoom.fit"));
        Q::pump(500);
        check(!stage.view()->isMap() && stage.view()->visibleRect().contains(stage.view()->contentBounds()), "a small one just fits, and can be written on");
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

    // ===== Styles =====

    static inline int s_warnings = 0;
    static inline QtMessageHandler s_before = nullptr;

    /// Everything is there in every style, light, dark and with strong contrast, and changes while the app runs.
    /// SN_TEST_STYLE=<id>: only that one. With SN_TEST_SHOT, pictures.
    static void styles()
    {
        const QString out = qEnvironmentVariable("SN_TEST_SHOT"), only = qEnvironmentVariable("SN_TEST_STYLE");
        QDir(s_folder).mkpath(QStringLiteral("Physics"));
        make(QStringLiteral("Physics/Optics"), 3);
        for (const char* name : {"Analysis", "Ideas", "Lecture 4", "Letters", "Shopping"}) {
            make(QLatin1String(name), 2);
        }
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        Settings::set(Option::sidebarOpen, false);
        Stage stage;
        open(stage, make(QStringLiteral("Linear algebra"), 5));
        QuickTools& tools = part<QuickTools>(stage);
        s_warnings = 0;
        s_before = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& context, const QString& text) {
            s_warnings += text.contains(QLatin1String("No icon")) || text.contains(QLatin1String("Failed to get image"));
            s_before(type, context, text);
        });
        int pictures = 0;
        const auto look = [&](const QString& name) {
            Q::pump(450);
            const QImage seen = stage.grab();
            pictures += !seen.isNull();
            if (!out.isEmpty()) {
                seen.save(QStringLiteral("%1/%2.png").arg(out, name));
            }
        };
        for (const QString& id : allStyles()) {
            if (!only.isEmpty() && id != only) {
                continue;
            }
            Settings::set(Option::style, id);
            for (const bool dark : {false, true}) {
                const QString name = id + (dark ? QStringLiteral("-dark-") : QStringLiteral("-light-"));
                Settings::set(Option::look, dark ? QStringLiteral("dark") : QStringLiteral("light"));
                stage.app.window().frame()->resize(1200, 800);
                tools.pick(QStringLiteral("pen"));
                stage.click("moreButton");
                look(name + QStringLiteral("menu"));
                stage.app.back();
                stage.click("pen");  // a second time: its colours
                stage.app.setSidebarOpen(true);
                look(name + QStringLiteral("notebook"));
                stage.app.setSidebarOpen(false);
                stage.app.talk().open(QStringLiteral("pages"));
                look(name + QStringLiteral("overview"));
                stage.app.back();
                stage.click("pen");
                stage.app.openSettings(QStringLiteral("look"));
                look(name + QStringLiteral("settings"));
                stage.app.closeCover();
                stage.app.showLauncher();
                look(name + QStringLiteral("launcher"));
                stage.app.showNotebook();
                Q::pump(400);
                stage.app.window().frame()->resize(390, 780);
                look(name + QStringLiteral("phone"));
                stage.app.talk().open(QStringLiteral("pen"));
                look(name + QStringLiteral("phone-pen"));
                stage.app.back();
                for (const char* sheet : {"handwriting", "reading", "thorough"}) {
                    stage.app.talk().open(QLatin1String(sheet), {{QStringLiteral("book"), true}});
                    look(name + QLatin1String(sheet));
                    stage.app.talk().close();
                    Q::pump(200);
                }
            }
        }
        qInstallMessageHandler(s_before);
        check(pictures > 0 && pictures % 20 == 0, "every style can be seen");
        check(s_warnings == 0, "and has all its icons");
        Settings::set(Option::look, QStringLiteral("light"));
    }
    static QStringList allStyles()
    {
        QStringList all = Style::available();
        if (!all.contains(QLatin1String("apple"))) {
            all += QStringLiteral("apple");
        }
        return all;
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

    static void viewLocks()
    {
        Settings::set(Option::sidebarOpen, false);
        Stage stage({800, 1100});
        open(stage, make(QStringLiteral("Reading"), 3));
        DocumentViewport& view = *stage.view();
        const auto centered = [&] {
            return qAbs(view.shownView().map(view.pageRect(0).center()).x() - view.width() / 2.0) < 1;
        };
        const auto layout = [&] {
            stage.app.run(QStringLiteral("view.page_layout"));
            Q::pump(400);
        };
        const auto done = [&] { stage.app.talk().close(); Q::pump(300); };
        check(!view.zoomLocked() && !view.centerLocked(), "new notebooks start with both locks off");
        view.zoomToWidth();
        const qreal zoom = view.zoomLevel();
        view.setPanOffset(view.panOffset() + QPointF(100, 0));
        check(!centered(), "the page starts off centre");
        layout();
        check(stage.click("sheet", "option book/zoomLocked") && view.zoomLocked(), "lock the current zoom");
        const QQuickItem* fit = stage.in("sheet", "option book/fit");
        check(fit && !fit->isVisible() && !centered(), "no auto-fit or change of position when locking zoom");
        check(stage.click("sheet", "option book/centerLocked") && view.centerLocked() && centered(), "centre immediately");
        done();

        // Spread the fingers while moving diagonally. Check the preview as well as the final position.
        const auto pinch = [&] {
            using P = QEventPoint;
            const QPointF one(290, 450), two(440, 450);
            Q::fingers(stage, QEvent::TouchBegin, {{1, P::Pressed, one}});
            Q::fingers(stage, QEvent::TouchUpdate, {{1, P::Stationary, one}, {2, P::Pressed, two}});
            for (int i = 1; i <= 10; ++i) {
                Q::fingers(stage, QEvent::TouchUpdate, {{1, P::Updated, one + QPointF(-3, -9) * i}, {2, P::Updated, two + QPointF(15, -9) * i}});
            }
            const qreal shown = view.shownView().zoom;
            check(centered(), "the page stays centred during the pinch");
            Q::fingers(stage, QEvent::TouchEnd, {{1, P::Released, one + QPointF(-30, -90)}, {2, P::Released, two + QPointF(150, -90)}});
            Q::pump(300);
            return shown;
        };
        const qreal top = view.panOffset().y();
        check(qFuzzyCompare(pinch(), zoom) && qFuzzyCompare(view.zoomLevel(), zoom) && centered(), "a pinch cannot change the locked scale");
        check((view.panOffset().y() - top) * zoom > 50, "two fingers can still scroll down");
        const QPointF at(320, 400);
        QWheelEvent wheel(at, stage.content()->mapToGlobal(at), QPoint(), QPoint(0, 120),
                          Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(stage.content(), &wheel);
        Q::pump(400);
        view.zoomIn();
        check(qFuzzyCompare(view.zoomLevel(), zoom) && centered(), "Ctrl-wheel and zoom in respect the locks");
        check(!stage.app.talk().told().isEmpty() && stage.app.talk().canUndo(), "and one is told why");
        stage.app.talk().undo();
        check(!view.zoomLocked(), "with a button that unlocks it");
        stage.app.run(QStringLiteral("view.lock_zoom"));
        check(view.zoomLocked() && qFuzzyCompare(view.zoomLevel(), zoom), "locked by name");
        stage.app.window().frame()->resize(1100, 800);
        Q::pump(500);
        check(view.width() > view.height() && qFuzzyCompare(view.zoomLevel(), zoom) && centered(), "turning to landscape keeps both locks");

        layout();
        check(stage.click("sheet", "option book/zoomLocked") && !view.zoomLocked() && view.centerLocked(), "unlock just the scale");
        done();
        check(pinch() > zoom * 1.2 && view.zoomLevel() > zoom * 1.2 && centered(), "zooming is back, still centred");
        layout();
        check(stage.click("sheet", "option book/centerLocked") && !view.centerLocked(), "unlock the page centre");
        done();
        view.setPanOffset(view.panOffset() + QPointF(50, 0));
        check(!centered(), "the page can move sideways again");
    }

    static void handwriting()
    {
        Stage stage;
        open(stage, make(QStringLiteral("One"), 1));
        Q::pump(1200);  // an engine tells a little after the start that it is there, and then the sheet has more rows
        stage.app.run(QStringLiteral("ocr.show_sheet"));
        Q::pump(400);
        shot(stage, "handwriting");
        check(sheet(stage) == QLatin1String("handwriting"), "a sheet for the handwriting");
        check(part<Ocr>(stage).isAvailable() && Ocr::isAutomatic(), "it reads by itself, and nobody has to choose anything");
        check(stage.click("sheet", "option handwriting/byItself") && !Ocr::isAutomatic(), "one switch for all notebooks");
        check(stage.click("sheet", "option handwriting/byItself") && Ocr::isAutomatic(), "and on again");
        check(stage.click("sheet", "option reading") && sheet(stage) == QLatin1String("reading"), "the languages");
    }

    /// Ticks for further languages, their files, and trouble with those
    static void readLanguages()
    {
        const QVector<ReaderFiles::File> before = ReaderFiles::all();
        const QByteArray content(900000, 'k');
        const QByteArray sum = QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex();
        ReaderFiles::replace({{QStringLiteral("korean"), QStringLiteral("test-korean.bin"), content.size(), sum},
                              {QStringLiteral("greek"), QStringLiteral("test-greek.bin"), content.size(), sum}});
        for (const QSize& size : {QSize(1200, 800), QSize(400, 800), QSize(800, 380)}) {
            QDir(ReaderFiles::folder()).removeRecursively();
            Settings::remove(Option::alsoRead);
            DownloadTests::Server server(content);
            server.isSlow = true;
            qputenv("SPEEDYNOTE_MODELS", QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()).toUtf8());
            Stage stage(size);
            open(stage, make(QStringLiteral("Languages"), 1));
            Q::pump(300);
            const QString name = QStringLiteral("languages_%1").arg(size.width());
            const auto ticked = [] { return Settings::get(Option::alsoRead); };
            const auto state = [&](bool book) { return part<AlsoRead>(stage).rows(book).first().toMap().value(QStringLiteral("state")).toString(); };
            const auto seen = [&](const char* row, const char* what) {
                QQuickItem* const item = stage.in(row, what);
                return item && item->isVisible();
            };
            stage.app.talk().open(QStringLiteral("reading"));
            Q::pump(500);
            check(!seen("script korean", "ring") && !seen("script korean", "fetch"), "nothing is fetched by itself");
            const auto show = [&](const char* row) {  // on a low screen they are further down
                QQuickItem* const list = stage.in("sheet", "languages");
                QQuickItem* const item = stage.in("sheet", row);
                if (list && item) {
                    const double most = qMax(0.0, list->property("contentHeight").toDouble() - list->height());
                    list->setProperty("contentY", qBound(0.0, item->mapToItem(list, QPointF()).y() + list->property("contentY").toDouble() - 40, most));
                    Q::pump(100);
                }
                return item;
            };
            QQuickItem* const korean = show("script korean");
            check(korean && korean->height() >= 44 && korean->width() <= size.width(), "a row for Korean");
            shot(stage, qPrintable(name));
            check(stage.click(korean) && ticked() == QStringList{QStringLiteral("korean")}, "ticked");
            check(wait([&] { return seen("script korean", "ring"); }) && state(false) == QLatin1String("coming"), "it comes");
            shot(stage, qPrintable(name + QStringLiteral("_coming")));
            check(stage.click(korean) && ticked().isEmpty() && state(false) == QLatin1String("away"), "unticked, it stops");
            server.isSlow = false;
            check(stage.click(korean) && wait([&] { return state(false) == QLatin1String("here"); }), "ticked again, it goes on");
            check(server.from.size() == 2 && server.from.last() > 0, "from where it was");
            check(stage.notebook()->alsoRead() == QStringList{QStringLiteral("korean")}, "and is used at once");

            server.status = 404;
            check(stage.click(show("script greek")) && wait([&] { return seen("script greek", "trouble"); }), "a file that isn't there: said at its place");
            shot(stage, qPrintable(name + QStringLiteral("_trouble")));
            server.status = 200;
            check(stage.click("script greek", "fetch") && wait([&] { return stage.notebook()->alsoRead().size() == 2; }), "once more");
            stage.app.talk().close();
            Q::pump(300);

            // For one notebook
            stage.app.talk().open(QStringLiteral("reading"), {{QStringLiteral("book"), true}});
            Q::pump(500);
            check(stage.click(show("script greek")) && ticked().size() == 1 && stage.click(show("script greek")) && ticked().size() == 2, "first, its ticks are those of all notebooks");
            check(wait([&] { return stage.notebook()->alsoRead().size() == 2; }), "both are there again");
            check(stage.click(stage.in("sheet", "choice1")) && part<AlsoRead>(stage).hasOwnTicks(), "ticks of its own");
            check(stage.click(show("script greek")) && stage.notebook()->alsoRead() == QStringList{QStringLiteral("korean")} && ticked().size() == 2, "only here");
            shot(stage, qPrintable(name + QStringLiteral("_own")));
            stage.app.talk().close();
            Q::pump(300);
            stage.app.talk().open(QStringLiteral("reading"));
            Q::pump(500);
            check(stage.click(show("script korean")) && state(false) == QLatin1String("here"), "still used by the open notebook");
            check(stage.click(show("script greek")) && !QFile::exists(ReaderFiles::folder() + QStringLiteral("/test-greek.bin")), "nobody uses it: its space is free");
        }
        qunsetenv("SPEEDYNOTE_MODELS");
        Settings::remove(Option::alsoRead);
        QDir(ReaderFiles::folder()).removeRecursively();
        ReaderFiles::replace(before);
    }

    /// Who wrote Korean with an older version is told once that there is something to tick
    static void readOffer()
    {
        Settings::set(Option::ocrLanguage, QStringLiteral("ko-KR"));
        Settings::remove(Option::alsoRead);
        Settings::remove(Option::offeredScript);
        {
            Stage stage;
            open(stage, make(QStringLiteral("Offer"), 1));
            check(wait([&] { return stage.app.talk().told().contains(QLatin1String("Korean")); }, 30000), "told");
            shot(stage, "languages_offer");
            stage.app.talk().undo();
            Q::pump(400);
            check(sheet(stage) == QLatin1String("reading"), "its button leads to the languages");
        }
        check(AlsoRead::toOffer({QStringLiteral("ko-KR")}).isEmpty(), "only once");
        Settings::remove(Option::ocrLanguage);
        Settings::remove(Option::offeredScript);
    }

    /// The gate of OCR2 Phase 4: somebody who never opens a setting
    static void readAlone()
    {
        OcrBench::Page written;
        check(OcrBench::loadPage(QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/ocr/pages/en-usual.json"), written), "a page that somebody wrote");
        Stage stage;
        open(stage, make(QStringLiteral("Alone"), 1));
        part<QuickTools>(stage).pick(QStringLiteral("pen"));
        Q::pump(300);
        QRectF box;
        for (const VectorStroke& stroke : written.strokes) {
            box = box.united(stroke.boundingBox);
        }
        const QSizeF page = stage.notebook()->page(0)->size;
        const double k = qMin(1.0, (page.width() - 80) / box.width());
        qsizetype strokes = Q::strokes(*stage.notebook());
        for (const VectorStroke& stroke : written.strokes) {
            if (written.lineOf.value(stroke.id) > 1) {
                continue;
            }
            ++strokes;
            for (qsizetype i = 0; i < stroke.points.size(); ++i) {
                const QPointF to = at(stage, (stroke.points[i].pos - box.topLeft()) * k + QPointF(40, 60));
                Q::pen(stage, i == 0 ? QEvent::TabletPress : QEvent::TabletMove, to);
                if (i == stroke.points.size() - 1) {
                    Q::pen(stage, QEvent::TabletRelease, to);
                }
            }
            Q::pump(4);
        }
        check(Q::strokes(*stage.notebook()) == strokes, "written with the pen");
        check(wait([&] { return stage.notebook()->page(0)->inkText.lines.size() >= 2; }, 30000), "it is read, without being asked");
        check(stage.app.talk().told().isEmpty(), "and without a word");
        FindModel& find = part<FindModel>(stage);
        find.setOpen(true);
        find.setText(QStringLiteral("catalyst"));
        check(wait([&] { return find.count() == 1 && !find.isBusy(); }), "searched and found");
        shot(stage, "alone_found");
        find.setOpen(false);
        part<QuickTools>(stage).pick(QStringLiteral("highlighter"));
        Q::pump(300);
        const QVector<InkLine>& lines = stage.notebook()->page(0)->inkText.lines;
        for (int n = 0; n < lines.size(); ++n) {
            if (lines[n].text().contains(QLatin1String("catalyst"))) {
                drag(stage, onWord(stage, n, 0), onWord(stage, n, int(lines[n].words.size()) - 1));
                break;
            }
        }
        Q::pump(300);
        check(stage.click("selection", "copy"), "a sentence selected and copied");
        check(QGuiApplication::clipboard()->text() == QLatin1String("A catalyst does not change the balance"), qPrintable(QGuiApplication::clipboard()->text()));
        shot(stage, "alone_copied");
    }

    /// The large model, played by another program: see ThoroughTests::fake()
    struct Large {
        const QVector<ReaderFiles::File> before = ReaderFiles::large();
        const QByteArray content = QByteArray(900000, 'k');
        const QString answers = s_folder + QStringLiteral("/answers.txt");
        const QString sample = QStringLiteral("Reading 12 and 34"), formula = QStringLiteral(" $x^{2}$");
        QString first, second;       ///< Two lines that the quick way can read
        OcrBench::Page written;

        Large()
        {
            const QByteArray sum = QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex();
            ReaderFiles::replaceLarge({{QStringLiteral("text"), QStringLiteral("test-text.gguf"), content.size(), sum, true},
                                       {QStringLiteral("pictures"), QStringLiteral("test-pictures.gguf"), content.size(), sum, true}});
            qputenv("SPEEDYNOTE_THOROUGH_PROGRAM", QCoreApplication::applicationFilePath().toLocal8Bit());
            qputenv("SN_FAKE_THOROUGH", ReaderFiles::path(ReaderFiles::large().first()).toLocal8Bit());
            qputenv("SN_FAKE_ANSWERS", answers.toLocal8Bit());
            qputenv("SN_FAKE_DEVICES", "Fake0\t0\t8000000000\tFake Graphics 9\nFake1\t0\t1000000\tToo small\nCPU\t1\t8000000000\tA processor\n");
            check(OcrBench::loadPage(QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/ocr/pages/en-usual.json"), written) && written.lines.size() > 2, "a page that somebody wrote");
            first = written.lines[0].text;
            second = written.lines[1].text;
            forget();
        }
        ~Large()
        {
            forget();
            for (const char* name : {"SPEEDYNOTE_MODELS", "SPEEDYNOTE_THOROUGH_PROGRAM", "SN_FAKE_THOROUGH", "SN_FAKE_ANSWERS", "SN_FAKE_DEVICES"}) {
                qunsetenv(name);
            }
            ReaderFiles::replaceLarge(before);
        }
        static void forget()
        {
            QDir(ReaderFiles::folder(true)).removeRecursively();
            Settings::remove(Option::thoroughChip);
            Settings::remove(Option::thoroughSeconds);
            Settings::remove(Option::thoroughLater);
            Settings::remove(Option::thoroughComing);
            Settings::remove(Option::thoroughOn);
        }
        void say(const QStringList& lines) const
        {
            QFile file(answers);
            check(file.open(QIODevice::WriteOnly) && file.write(lines.join(QLatin1Char('\n')).toUtf8()) > 0, "answers");
        }
        void place() const
        {
            check(QDir().mkpath(ReaderFiles::folder(true)), "a folder");
            for (const ReaderFiles::File& file : ReaderFiles::large()) {
                QFile out(ReaderFiles::path(file));
                check(out.open(QIODevice::WriteOnly) && out.write(content) == content.size(), "its files");
            }
        }
        QString page(const QString& name) const
        {
            const QString path = s_folder + QLatin1Char('/') + name + QStringLiteral(".snb");
            const std::unique_ptr<Document> doc = Document::createNew(name, Document::Mode::Paged);
            QRectF box;
            for (const VectorStroke& stroke : std::as_const(written.strokes)) {
                box = box.united(stroke.boundingBox);
            }
            for (VectorStroke stroke : std::as_const(written.strokes)) {
                if (const int line = written.lineOf.value(stroke.id); line == 0 || line == 1) {
                    for (StrokePoint& point : stroke.points) {
                        point.pos += QPointF(40, 120) - box.topLeft();
                    }
                    stroke.updateBoundingBox();
                    stroke.id = NewId::make();
                    doc->page(0)->layer(0)->addStroke(stroke);
                }
            }
            check(doc->saveBundle(path), "a notebook");
            return path;
        }
    };

    /// Fetched once, when it is wanted for the first time, and then the page is read
    static void fetchThoroughly() { fetchThoroughlyAt({QSize(1200, 800), QSize(730, 1100)}); }
    static void fetchThoroughlySmall() { fetchThoroughlyAt({QSize(400, 800), QSize(800, 380)}); }
    static void fetchThoroughlyAt(const QList<QSize>& sizes)
    {
        const Large large;
        for (const QSize& size : sizes) {
            large.forget();
            const QString name = QStringLiteral("thorough_%1").arg(size.width());
            DownloadTests::Server server(large.content);
            server.isSlow = true;
            qputenv("SPEEDYNOTE_MODELS", QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()).toUtf8());
            Stage stage(size);
            const QString path = large.page(QStringLiteral("Thorough %1").arg(size.width()));
            open(stage, path);
            Thorough& thorough = part<Thorough>(stage);
            check(wait([&] { return thorough.isPossible(); }, 15000), "this device can do it");
            check(thorough.state() == QLatin1String("away"), "nothing is here");
            const auto text = [&](int line) {
                const auto& lines = stage.notebook()->page(0)->inkText.lines;
                return line < lines.size() ? lines[line].text() : QString();
            };
            check(wait([&] { return !text(1).isEmpty(); }, 30000) && !text(0).contains(QLatin1Char('$')), "read the quick way");

            stage.app.run(QStringLiteral("ocr.thorough_page"));
            Q::pump(500);
            check(sheet(stage) == QLatin1String("thorough"), "it says what is needed first");
            shot(stage, qPrintable(name));
            check(stage.click("sheet", "less") && sheet(stage).isEmpty() && thorough.state() == QLatin1String("away"), "not now");
            Q::pump(300);
            large.say({large.sample, large.sample, large.first + large.formula + QLatin1Char('|') + large.second});
            stage.app.run(QStringLiteral("ocr.thorough_page"));
            Q::pump(500);
            check(stage.click("sheet", "more") && wait([&] { return thorough.state() == QLatin1String("coming"); }), "it comes");
            shot(stage, qPrintable(name + QStringLiteral("_coming")));
            check(stage.click("sheet", "less") && wait([&] { return thorough.state() == QLatin1String("paused"); }), "paused");
            shot(stage, qPrintable(name + QStringLiteral("_paused")));
            check(stage.click("sheet", "more") && wait([&] { return thorough.state() == QLatin1String("coming"); }), "it goes on");
            check(stage.click("sheet", "more") && sheet(stage).isEmpty(), "back to writing");
            const auto ringOf = [](Stage& of) {
                QQuickItem* const item = Q::Stage::find(of.app.root(), QLatin1String("thoroughRing"));
                return item && item->isVisible() ? item : nullptr;
            };
            check(wait([&] { return ringOf(stage) != nullptr; }), "a small ring is left");
            Q::pump(300);
            shot(stage, qPrintable(name + QStringLiteral("_ring")));
            QQuickItem* const ring = ringOf(stage);
            QQuickItem* const tools = Q::Stage::find(stage.app.root(), QLatin1String("tray"));
            const auto placeOf = [](QQuickItem* item) { return item->mapRectToScene(QRectF(0, 0, item->width(), item->height())); };
            check(ring && (!tools || !tools->isVisible() || !placeOf(tools).intersects(placeOf(ring))), "not on the tools");
            check(ring && stage.click(ring) && sheet(stage) == QLatin1String("thorough"), "it leads back");
            server.isSlow = false;
            check(wait([&] { return thorough.state() == QLatin1String("here"); }, 20000) && wait([&] { return sheet(stage).isEmpty(); }), "all of it is here");
            check(server.from.size() >= 3 && server.from[1] > 0, "from where it was");

            check(wait([&] { return text(0).endsWith(QLatin1String("$x^{2}$")); }, 20000), qPrintable(QStringLiteral("the page that was wanted is read: ") + text(0)));
            check(text(1) == large.second, qPrintable(text(1)));
            check(Settings::get(Option::thoroughChip).value(1) == QLatin1String("Fake0") && thorough.chip() == QLatin1String("Fake Graphics 9"), "on the graphics chip");
            check(wait([&] { return !thorough.isReading(); }), "done");
            Q::pump(300);
            check(stage.app.talk().told().contains(QLatin1Char('2')), qPrintable(stage.app.talk().told()));
            stage.app.run(QStringLiteral("ocr.thorough_page"));
            check(wait([&] { return stage.app.talk().told().contains(QLatin1String("already")); }), "once is enough");
            shot(stage, qPrintable(name + QStringLiteral("_read")));

            // Whatever was learned is in the file
            check(stage.notebook()->page(0)->inkText.lines[0].thorough.size() == 1, "and it is kept");
            stage.app.talk().open(QStringLiteral("thorough"));
            Q::pump(500);
            shot(stage, qPrintable(name + QStringLiteral("_here")));
            check(stage.click("option remove", "push") && wait([&] { return thorough.state() == QLatin1String("away"); }), "deleted, its space is free");
            check(text(0).contains(QLatin1Char('$')), "what was read stays");
        }
    }

    static void chipThoroughly()
    {
        const Large large;
        // A graphics chip that calculates nonsense, then one that dies later
        struct Case { const char* name; QStringList answers; QString chip; };
        for (const Case& one : {Case{"nonsense", {QStringLiteral("@@@@"), QStringLiteral("@@@@"), large.sample, large.sample, large.first + large.formula + QLatin1Char('|') + large.second}, QString()},
                                Case{"dies", {large.sample, large.sample, QStringLiteral("!die"), QStringLiteral("!die"), large.first + large.formula + QLatin1Char('|') + large.second}, QString()}}) {
            large.forget();
            large.place();
            large.say(one.answers);
            Stage stage;
            open(stage, large.page(QString::fromLatin1(one.name)));
            Thorough& thorough = part<Thorough>(stage);
            check(wait([&] { return thorough.isPossible() && stage.notebook()->page(0)->inkText.lines.size() >= 2; }, 30000), "ready");
            stage.app.run(QStringLiteral("ocr.thorough_page"));
            check(wait([&] { return stage.notebook()->page(0)->inkText.lines[0].text().endsWith(QLatin1Char('$')); }, 40000), qPrintable(QLatin1String(one.name) + QStringLiteral(": then the processor does it")));
            check(Settings::get(Option::thoroughChip).value(1) == one.chip, "and is kept");
        }
    }

    static void readThoroughly()
    {
        const Large large;
        // A selection, and the whole notebook that is stopped and goes on
        {
            large.forget();
            large.place();
            Settings::set(Option::thoroughOn, QStringLiteral("processor"));
            large.say({large.first + large.formula});
            Stage stage;
            open(stage, large.page(QStringLiteral("Selection")));
            Thorough& thorough = part<Thorough>(stage);
            const auto text = [&](int line) { return stage.notebook()->page(0)->inkText.lines.value(line).text(); };
            check(wait([&] { return thorough.isPossible() && !text(1).isEmpty(); }, 30000), "ready");
            part<QuickTools>(stage).pick(QStringLiteral("highlighter"));
            Q::pump(300);
            drag(stage, onWord(stage, 0, 0), onWord(stage, 0, 1));
            Q::pump(300);
            check(stage.click("selection", "others"), "more");
            Q::pump(300);
            shot(stage, "thorough_selection");
            stage.app.run(QStringLiteral("ocr.thorough_selection"));
            check(wait([&] { return text(0).endsWith(QLatin1Char('$')) && !thorough.isReading(); }, 20000), "the selected line");
            check(stage.notebook()->page(0)->inkText.lines[1].thorough.isEmpty(), "and only that one");

            large.say({QStringLiteral("!slow"), large.second});
            stage.app.run(QStringLiteral("ocr.thorough_all"));
            check(wait([&] { return thorough.isReading(); }) && Settings::get(Option::thoroughLater).size() == 1, "the notebook is begun");
            check(wait([&] { return Q::Stage::find(stage.app.root(), QLatin1String("thoroughRing")) != nullptr; }, 500), "the ring shows how far it is");
            shot(stage, "thorough_reads");
            thorough.stop();
            check(!thorough.isReading() && Settings::get(Option::thoroughLater).isEmpty(), "stopped");
            large.say({large.second});
            stage.app.run(QStringLiteral("ocr.thorough_all"));
            check(wait([&] { return !thorough.isReading() && !stage.notebook()->page(0)->inkText.lines[1].thorough.isEmpty(); }, 20000), "and it goes on");

            // What took so long isn't read again because the ink was tidied, or went back. And now
            // the formula can become text
            const auto isRead = [&] {
                const InkText& read = stage.notebook()->page(0)->inkText;
                return read.ink == InkText::inkOf(*stage.notebook()->page(0)) && text(0).endsWith(QLatin1Char('$')) && !read.lines[0].thorough.isEmpty();
            };
            const QJsonArray ink = inkOf(stage);
            stage.app.run(QStringLiteral("ink.tidy_page"));
            check(wait([&] { return inkOf(stage) != ink; }) && stage.click("remakeDone"), "tidied");
            check(wait(isRead, 20000) && !thorough.isReading(), qPrintable(QStringLiteral("the formula is still known: ") + text(0)));
            stage.app.run(QStringLiteral("ink.back_page"));
            check(wait(isRead, 20000) && inkOf(stage) == ink, qPrintable(QStringLiteral("and back again: ") + text(0)));
            stage.app.run(QStringLiteral("ink.text_page"));
            check(wait([&] { return !textsOf(stage).isEmpty() && !part<Remake>(stage).waits(); }, 20000), "it becomes text");
            Q::pump(300);
            shot(stage, "remake_formula");
            bool hasFormula = false;
            for (const TextBoxObject* box : textsOf(stage)) {
                for (const TextParagraph& p : box->styled.paragraphs()) {
                    for (const TextPiece& piece : p.pieces) hasFormula = hasFormula || piece.formula != TextPiece::Formula::No;
                }
            }
            check(hasFormula, "with the formula");
            check(stage.click("remakeDone") && stage.app.talk().told().contains(QLatin1String("text")), "done");
        }
    }

    /// By itself: on a fast device if one wants that, and a notebook that was begun
    static void aloneThoroughly()
    {
        const Large large;
        large.place();
        Settings::set(Option::thoroughOn, QStringLiteral("processor"));
        Settings::set(Option::thoroughSeconds, 0.1);
        large.say({large.first + large.formula + QLatin1Char('|') + large.second + QStringLiteral("|~")});
        const QString path = large.page(QStringLiteral("Alone"));
        const auto line = [](Stage& stage) { return stage.notebook()->page(0)->inkText.lines.value(0).text(); };
        for (const bool wanted : {false, true}) {
            Settings::set(Option::thoroughByItself, wanted);
            Stage stage;
            open(stage, wanted ? large.page(QStringLiteral("Alone too")) : path);
            check(wait([&] { return !line(stage).isEmpty(); }, 30000), "read the quick way");
            part<QuickTools>(stage).pick(QStringLiteral("pen"));
            Q::pump(300);
            for (int i = 0; i <= 20; ++i) {  // something is written below it
                const QPointF to = at(stage, {100 + 3.0 * i, 420 + 12 * std::sin(i / 2.0)});
                Q::pen(stage, i == 0 ? QEvent::TabletPress : QEvent::TabletMove, to);
                if (i == 20) {
                    Q::pen(stage, QEvent::TabletRelease, to);
                }
            }
            check(wait([&] { return line(stage).endsWith(QLatin1Char('$')); }, wanted ? 20000 : 2500) == wanted, wanted ? "and thoroughly, by itself" : "not without being asked");
        }
        Settings::remove(Option::thoroughByItself);
        {
            Stage stage;
            open(stage, path);
            const QString id = stage.notebook()->id;
            check(!line(stage).endsWith(QLatin1Char('$')), "still the quick way");
            large.say({large.first + large.formula + QLatin1Char('|') + large.second + QStringLiteral("|~")});
            Settings::set(Option::thoroughLater, QStringList{id});
            stage.app.run(QStringLiteral("file.close_tab"));
            Q::pump(300);
            open(stage, path);
            check(wait([&] { return line(stage).endsWith(QLatin1Char('$')); }, 30000), "a notebook that was begun goes on");
            check(wait([&] { return Settings::get(Option::thoroughLater).isEmpty(); }), "until it is done");
        }
    }

    /// A page with lines of handwriting that were read: each word is a wave of ink
    static QString makeWritten(const QString& name, const QList<QStringList>& lines, double slope = 0, bool canvas = false)
    {
        const QString path = s_folder + QLatin1Char('/') + name + QStringLiteral(".snb");
        const std::unique_ptr<Document> doc = Document::createNew(name, canvas ? Document::Mode::Edgeless : Document::Mode::Paged);
        Page* page = canvas ? doc->getOrCreateTile(0, 0) : doc->page(0);
        for (qsizetype n = 0; n < lines.size(); ++n) {
            InkLine line;
            line.at = {80, 200 + 90.0 * double(n)};
            line.slope = slope;
            line.top = -24;
            line.bottom = 24;
            double x = 0;
            const double k = 1 / std::sqrt(1 + slope * slope);
            for (const QString& text : lines[n]) {
                InkWord word;
                word.text = text;
                word.from = x;
                word.to = x + 22.0 * double(text.size());
                VectorStroke stroke;
                stroke.color = QColor(30, 40, 90);
                stroke.baseThickness = 3;
                for (double at = word.from; at <= word.to; at += 2) {
                    const double y = 15 * std::sin(at / 4.2) * std::cos(at / 23);
                    stroke.points.append({line.at + QPointF(at - slope * y, slope * at + y) * k, 0.7});
                }
                stroke.updateBoundingBox();
                stroke.id = NewId::make();
                line.strokes.append(stroke.id);
                page->layer(0)->addStroke(stroke);
                line.words.append(word);
                x = word.to + 26;
            }
            page->inkText.lines.append(line);
        }
        page->inkText.engine = QString::number(InkText::kGeneration) + QStringLiteral(" test");
        page->inkText.ink = InkText::inkOf(*page);
        canvas ? doc->markTileDirty({0, 0}) : doc->markPageDirty(0);
        check(doc->saveBundle(path), "a notebook with handwriting");
        return path;
    }
    /// The middle of a word, in the window
    static QPointF onWord(Stage& stage, int line, int word)
    {
        const InkLine& own = stage.notebook()->page(0)->inkText.lines[line];
        const double x = (own.words[word].from + own.words[word].to) / 2, k = 1 / std::sqrt(1 + own.slope * own.slope);
        return at(stage, own.at + QPointF(x, own.slope * x) * k);
    }
    static QString chosen(Stage& stage) { return stage.view()->selectedText(); }
    static void drag(Stage& stage, const QPointF& from, const QPointF& to)
    {
        Q::mouse(stage, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 10; ++i) {
            Q::mouse(stage, QEvent::MouseMove, from + (to - from) * i / 10.0, Qt::NoButton, Qt::LeftButton);
            Q::pump(10);
        }
        Q::mouse(stage, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        Q::pump(200);
    }

    struct NoReader {
        NoReader() { qputenv("SPEEDYNOTE_OCR", "none"); }
        ~NoReader() { qunsetenv("SPEEDYNOTE_OCR"); }
    };
    static void inkWords()
    {
        NoReader noReader;  // it would read what these waves look like
        Stage stage;
        open(stage, makeWritten(QStringLiteral("Written"), {{QStringLiteral("The"), QStringLiteral("quick"), QStringLiteral("brawn"), QStringLiteral("fox")},
                                                          {QStringLiteral("jumps"), QStringLiteral("over"), QStringLiteral("the"), QStringLiteral("dog")}}, 0.06));
        QuickTools& tools = part<QuickTools>(stage);
        QuickInk& ink = part<QuickInk>(stage);
        check(stage.notebook()->page(0)->inkText.lines.size() == 2, "what was read is there");
        tools.pick(QStringLiteral("highlighter"));
        Q::pump(300);
        check(stage.notebook()->page(0)->inkText.lines.size() == 2, "and stays");
        const qsizetype strokes = Q::strokes(*stage.notebook());

        // With the pen, and then with the handles
        stage.write(onWord(stage, 0, 1), onWord(stage, 0, 2));
        Q::pump(300);
        check(chosen(stage) == QLatin1String("quick brawn"), "two words with the pen");
        check(stage.app.selected().value(QStringLiteral("ink")).toBool() && objects(stage) == 0, "they stay selected, and nothing is marked");
        const QQuickItem* const copy = stage.in("selection", "copy");
        const QQuickItem* const mark = stage.in("selection", "highlight");
        check(copy && copy->isVisible() && stage.in("selection", "find")->isVisible() && stage.in("selection", "correct")->isVisible() && mark && !mark->isVisible(), "Copy, Search and Correct");
        shot(stage, "ink_selected");
        QQuickItem* const last = Q::Stage::find(stage.app.root(), QLatin1String("inkLast"));
        check(last && last->isVisible() && last->width() >= 44 && ink.ends().size() == 2, "a handle at each end");
        if (!last) {
            return;
        }
        const QPointF grip = last->mapToScene(QPointF(23, 15));
        // The line is a little above the handle
        const auto pullTo = [&](int end, const QPointF& word) { return word - ink.ends().value(end).toPointF() + QPointF(0, 12); };
        drag(stage, grip, grip + pullTo(1, onWord(stage, 1, 1)));
        check(chosen(stage) == QLatin1String("quick brawn fox\njumps over"), qPrintable(QStringLiteral("pulled into the next line: ") + chosen(stage)));
        QQuickItem* const first = Q::Stage::find(stage.app.root(), QLatin1String("inkFirst"));
        const QPointF other = first->mapToScene(QPointF(25, 15));
        drag(stage, other, other + pullTo(0, onWord(stage, 0, 3)));
        check(chosen(stage) == QLatin1String("fox\njumps over"), qPrintable(QStringLiteral("and from the other side: ") + chosen(stage)));
        check(Q::strokes(*stage.notebook()) == strokes, "which writes nothing");

        // What works in a PDF works here
        Q::key(stage, Qt::Key_C, {}, Qt::ControlModifier);
        check(QGuiApplication::clipboard()->text() == QLatin1String("fox\njumps over"), "Ctrl+C");
        Q::key(stage, Qt::Key_Escape);
        Q::pump(100);
        check(chosen(stage).isEmpty() && ink.ends().isEmpty(), "Escape");
        drag(stage, onWord(stage, 1, 0), onWord(stage, 1, 3));
        check(chosen(stage) == QLatin1String("jumps over the dog"), "with the mouse");

        // Search
        Q::click(stage, onWord(stage, 1, 3));
        Q::pump(300);
        FindModel& find = part<FindModel>(stage);
        stage.view()->putDownSelection();
        stage.write(onWord(stage, 0, 3), onWord(stage, 0, 3) + QPointF(8, 0));
        Q::pump(200);
        check(stage.click("selection", "find") && find.isOpen(), "the word is searched for");
        check(wait([&] { return find.count() == 1 && !find.isBusy(); }), "and found in the ink");
        find.setText(QStringLiteral("brown"));
        check(wait([&] { return find.count() == 0 && !find.isBusy(); }), "what was read wrong isn't found");

        // Correct
        stage.write(onWord(stage, 0, 2), onWord(stage, 0, 2) + QPointF(8, 0));
        Q::pump(200);
        check(stage.click("selection", "correct") && ink.isOpen() && ink.text() == QLatin1String("The quick brawn fox"), "the card has the whole line");
        QQuickItem* const field = Q::Stage::find(stage.app.root(), QLatin1String("inkText"));
        check(field && field->hasActiveFocus(), "one can type at once");
        shot(stage, "ink_correct");
        field->setProperty("text", QStringLiteral("The quick brown fox"));
        Q::key(stage, Qt::Key_Return);
        Q::pump(200);
        const auto saysNow = [&] { return stage.notebook()->page(0)->inkText.lines[0].text(); };
        check(!ink.isOpen() && saysNow() == QLatin1String("The quick brown fox"), "Enter takes it");
        check(Says::of(stage.notebook()->page(0)->layer(0)->strokes()[2]).text == QLatin1String("brown"), "the ink has it");
        check(Q::strokes(*stage.notebook()) == strokes && objects(stage) == 0, "and is as it was");
        check(wait([&] { return find.count() == 1 && !find.isBusy(); }), "the search finds it, without being asked again");
        shot(stage, "ink_found");
        stage.app.run(QStringLiteral("edit.undo"));
        Q::pump(100);
        check(!Says::isOn(stage.notebook()->page(0)->layer(0)->strokes()[2]), "one step back");
        stage.app.run(QStringLiteral("edit.redo"));
        Q::pump(100);
        check(Says::of(stage.notebook()->page(0)->layer(0)->strokes()[2]).text == QLatin1String("brown"), "and forward");

        // Changed one's mind, and not writing at all
        stage.view()->putDownSelection();
        stage.write(onWord(stage, 1, 1), onWord(stage, 1, 1) + QPointF(8, 0));
        Q::pump(200);
        stage.app.run(QStringLiteral("ink.correct"));
        Q::pump(200);
        Q::type(stage, QStringLiteral("xyz"));
        Q::key(stage, Qt::Key_Escape);
        Q::pump(200);
        check(!ink.isOpen() && stage.notebook()->page(0)->inkText.lines[1].text() == QLatin1String("jumps over the dog"), "Escape forgets what was typed");

        // The ink of the words, for the lasso
        stage.view()->putDownSelection();
        stage.write(onWord(stage, 1, 1), onWord(stage, 1, 2));
        Q::pump(200);
        stage.app.run(QStringLiteral("ink.select"));
        Q::pump(300);
        check(stage.app.selected().value(QStringLiteral("kind")) == QLatin1String("strokes") || stage.view()->hasLassoSelection(), "their ink is selected");
        shot(stage, "ink_lasso");
        stage.app.clearSelection();

        // Saved and opened again
        stage.app.run(QStringLiteral("file.save"));
        Q::pump(500);
        const auto again = Document::loadBundle(s_folder + QStringLiteral("/Written.snb"));
        check(again && again->page(0)->inkText.lines.value(0).text() == QLatin1String("The quick brown fox")
                  && Says::of(again->page(0)->layer(0)->strokes()[2]).text == QLatin1String("brown"), "it is in the notebook");
    }

    static void inkWordsPhone()
    {
        NoReader noReader;  // it would read what these waves look like
        Stage stage({400, 800});
        open(stage, makeWritten(QStringLiteral("Small"), {{QStringLiteral("Small"), QStringLiteral("windo")}, {QStringLiteral("next"), QStringLiteral("line")}}));
        part<QuickTools>(stage).pick(QStringLiteral("highlighter"));
        Q::pump(300);
        QuickInk& ink = part<QuickInk>(stage);
        // A finger selects as well, if it is the one that writes
        stage.write(onWord(stage, 0, 1), onWord(stage, 0, 1) + QPointF(6, 0));
        Q::pump(300);
        check(chosen(stage) == QLatin1String("windo"), "a word on a phone");
        shot(stage, "ink_phone_selected");
        QQuickItem* const correct = stage.in("selection", "correct");
        const QPointF right = correct ? correct->mapToScene(QPointF(correct->width(), 0)) : QPointF(1e6, 0);
        check(right.x() <= 400, "the menu has room");
        check(stage.click("selection", "correct") && ink.isOpen(), "the card");
        shot(stage, "ink_phone_correct");
        QQuickItem* const card = Q::Stage::find(stage.app.root(), QLatin1String("inkCard"));
        const QRectF place(card->mapToScene({0, 0}), QSizeF(card->width(), card->height()));
        check(QRectF(0, 0, 400, 800).contains(place) && !place.intersects(ink.line()), "beside the line, and all of it can be seen");
        check(stage.click("inkDone") && !ink.isOpen(), "Done");
        check(!Says::isOn(stage.notebook()->page(0)->layer(0)->strokes()[1]), "nothing was changed");
    }

    // ===== Tidy up, Make text, Back to my ink =====

    /// A notebook with pages that somebody wrote (tests/ocr/pages), not read yet
    static QString makeInk(const QString& name, const QStringList& pages)
    {
        const QString path = s_folder + QLatin1Char('/') + name + QStringLiteral(".snb");
        const std::unique_ptr<Document> doc = Document::createNew(name);
        for (qsizetype n = 0; n < pages.size(); ++n) {
            OcrBench::Page written;
            check(OcrBench::loadPage(QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/ocr/pages/%1.json").arg(pages[n]), written), "a page that somebody wrote");
            if (n > 0) {
                doc->addPage();
            }
            Page* page = doc->page(int(n));
            QRectF box;
            for (const VectorStroke& stroke : std::as_const(written.strokes)) {
                box = box.united(stroke.boundingBox);
            }
            const double k = qMin(1.0, (page->size.width() - 120) / box.width());
            for (VectorStroke stroke : std::as_const(written.strokes)) {
                stroke.id = NewId::make();
                stroke.baseThickness *= k;
                for (StrokePoint& point : stroke.points) {
                    point.pos = (point.pos - box.topLeft()) * k + QPointF(60, 90);
                }
                stroke.updateBoundingBox();
                page->layer(0)->addStroke(stroke);
            }
            doc->markPageDirty(int(n));
        }
        check(doc->saveBundle(path), "a notebook with handwriting");
        return path;
    }
    /// All of a page's ink, as it is in the file
    static QJsonArray inkOf(Stage& stage, int page = 0)
    {
        QJsonArray all;
        for (const VectorStroke& stroke : stage.notebook()->page(page)->layer(0)->strokes()) {
            all.append(stroke.toJson());
        }
        return all;
    }
    static QList<TextBoxObject*> textsOf(Stage& stage, int page = 0)
    {
        QList<TextBoxObject*> all;
        for (const auto& object : stage.notebook()->page(page)->objects) {
            if (auto* text = dynamic_cast<TextBoxObject*>(object.get())) {
                all.append(text);
            }
        }
        return all;
    }
    static bool isSeen(Stage& stage, const char* name)
    {
        const QQuickItem* item = Q::Stage::find(stage.app.root(), QLatin1String(name));
        return item && item->isVisible();
    }

    static void remake()
    {
        Stage stage;
        open(stage, makeInk(QStringLiteral("Remade"), {QStringLiteral("en-usual")}));
        Remake& remade = part<Remake>(stage);
        const QJsonArray before = inkOf(stage);
        const auto isTidy = [&] { return !remade.waits() && inkOf(stage) != before; };
        check(!remade.isRemade(Remake::Page), "nothing was made of it yet");
        shot(stage, "remake_before");

        // The page itself shows what each strength does
        stage.app.run(QStringLiteral("ink.tidy_page"));
        check(wait(isTidy) && isSeen(stage, "remakeBar") && !isSeen(stage, "remakeBack"), "the page is tidied at once, with a bar");
        Q::pump(300);
        shot(stage, "remake_even");
        // (each time the strokes get new ids: those stay with the ink as it was written)
        const auto placesOf = [&] {
            QVector<QPointF> places;
            for (const VectorStroke& stroke : stage.notebook()->page(0)->layer(0)->strokes()) {
                for (const StrokePoint& point : stroke.points) {
                    places.append(point.pos);
                }
            }
            return places;
        };
        const QVector<QPointF> even = placesOf();
        check(stage.click("remakeBar", "choice3") && wait([&] { return isTidy() && placesOf() != even; }) && remade.strength() == 3, "smoother");
        Q::pump(300);
        shot(stage, "remake_smooth");
        check(stage.click("remakeBar", "choice0") && wait([&] { return !remade.waits() && inkOf(stage) == before; }), "as written: the same strokes");
        check(stage.click("remakeBar", "choice2") && wait([&] { return placesOf() == even; }), "and even again: the same as before");
        check(stage.click("remakeCancel") && inkOf(stage) == before && !isSeen(stage, "remakeBar") && !isSeen(stage, "remakeBack"), "Cancel");

        stage.app.run(QStringLiteral("ink.tidy_page"));
        check(wait(isTidy) && stage.click("remakeDone"), "kept");
        Q::pump(100);
        check(isSeen(stage, "remakeBack") && !isSeen(stage, "remakeBar") && remade.isRemade(Remake::Page), "the way back is there");
        shot(stage, "remake_done");
        stage.app.run(QStringLiteral("edit.undo"));
        Q::pump(100);
        check(inkOf(stage) == before, "one step to undo, however much was tried");
        stage.app.run(QStringLiteral("edit.redo"));
        Q::pump(100);
        check(placesOf() == even, "and to do again");

        // Something else ends the trying
        stage.app.run(QStringLiteral("ink.tidy_page"));
        check(wait([&] { return !remade.waits(); }), "tried again");
        part<QuickTools>(stage).pick(QStringLiteral("pen"));
        const qsizetype strokes = Q::strokes(*stage.notebook());
        stage.write(at(stage, {200, 500}), at(stage, {300, 520}));
        Q::pump(200);
        check(Q::strokes(*stage.notebook()) == strokes + 1 && !isSeen(stage, "remakeBar") && !isSeen(stage, "remakeBack"), "who writes on has decided");
        stage.app.run(QStringLiteral("edit.undo"));
        Q::pump(100);

        // Text, from the tidied ink
        stage.app.run(QStringLiteral("ink.text_page"));
        check(wait([&] { return !remade.waits() && !textsOf(stage).isEmpty(); }, 30000) && isSeen(stage, "remakeBar"), "it is read and becomes text");
        Q::pump(300);
        shot(stage, "remake_text");
        QString all;
        for (const TextBoxObject* text : textsOf(stage)) {
            all += text->styled.toPlain() + QLatin1Char('\n');
        }
        check(all.contains(QLatin1String("catalyst")), qPrintable(QStringLiteral("it says what was written: ") + all));
        // Whoever looks at it for a while: the page is read again, and has no ink any more
        stage.notebook()->page(0)->inkText = InkText();
        check(stage.click("remakeBar", "choice1") && remade.letters() == QLatin1String("print") && !textsOf(stage).isEmpty(), "in print");
        Q::pump(300);
        shot(stage, "remake_print");
        check(stage.click("remakeBar", "choice0") && stage.click("remakeDone"), "and by hand");

        // A font of one's own in the place of ours
        {
            const QTemporaryDir fonts;
            QFile ours(QStringLiteral(":/fonts/Caveat.ttf")), mine(fonts.filePath(QStringLiteral("mine.ttf")));
            check(ours.open(QIODevice::ReadOnly) && mine.open(QIODevice::WriteOnly), "a font file");
            mine.write(ours.readAll().replace(QByteArray("\0C\0a\0v\0e\0a\0t", 12), QByteArray("\0K\0a\0v\0e\0e\0t", 12)));
            mine.close();
            HandFonts::setUserFolder(fonts.path());
            stage.app.openSettings(QStringLiteral("language"));
            Q::pump(500);
            shot(stage, "remake_own_font");
            check(Remake::handFont() == HandFonts::family(), "ours, unless somebody chooses");
            Settings::set(Option::handFont, QStringLiteral("Kaveet"));
            check(Remake::handFont() == QLatin1String("Kaveet"), "one's own");
            HandFonts::setUserFolder(QString());
            check(Remake::handFont() == HandFonts::family(), "ours, if that one is gone");
            Settings::remove(Option::handFont);
            while (!stage.app.cover().isEmpty() && stage.app.back()) {
                Q::pump(50);
            }
            Q::pump(300);
        }

        // After closing, and after moving it
        check(!textsOf(stage).isEmpty(), "it stays");
        stage.app.run(QStringLiteral("file.save"));
        Q::pump(500);
        const auto again = Document::loadBundle(s_folder + QStringLiteral("/Remade.snb"));
        check(again && again->page(0)->objects.size() == stage.notebook()->page(0)->objects.size(), "it is in the notebook");
        stage.app.run(QStringLiteral("ink.back_page"));
        Q::pump(200);
        check(!isSeen(stage, "remakeBack"), "no way back any more");
        check(textsOf(stage).isEmpty() && inkOf(stage) == before, "Back to my ink: the same strokes");
        shot(stage, "remake_back");
        check(!remade.isRemade(Remake::Page), "nothing is left to go back from");
        if (!wait([&] { return !stage.notebook()->page(0)->inkText.lines.isEmpty(); }, 30000)) {
            check(false, "it is read again");
            return;
        }

        // The sheet and the menu
        stage.app.talk().open(QStringLiteral("remake"));
        Q::pump(500);
        shot(stage, "remake_sheet");
        stage.app.talk().close();
        Q::pump(300);
        part<QuickTools>(stage).pick(QStringLiteral("highlighter"));
        Q::pump(300);
        const InkLine& line = stage.notebook()->page(0)->inkText.lines[0];
        drag(stage, onWord(stage, 0, 0), onWord(stage, 0, int(line.words.size()) - 1));
        stage.app.run(QStringLiteral("ink.select"));
        Q::pump(300);
        check(stage.in("selection", "others") && stage.in("selection", "others")->isVisible(), "the menu of a selection");
        shot(stage, "remake_selection");
        stage.app.run(QStringLiteral("ink.tidy_selection"));
        check(wait(isTidy) && stage.click("remakeDone"), "only the selection");
        int tidied = 0;
        for (const VectorStroke& stroke : stage.notebook()->page(0)->layer(0)->strokes()) {
            tidied += stroke.isTidied() ? 1 : 0;
        }
        check(tidied > 0 && tidied < before.size() / 2, "the rest stays as it was");
    }

    static void remakeWhole()
    {
        // SN_TEST_NOTEBOOK: pictures of another one, which is copied before
        if (const QString other = qEnvironmentVariable("SN_TEST_NOTEBOOK"); !other.isEmpty()) {
            const QString path = s_folder + QStringLiteral("/Other.snb");
            check(BundleSave::copyFolder(other, path), "copied");
            Stage stage;
            open(stage, path);
            stage.app.run(QStringLiteral("ink.text_all"));
            check(wait([&] { return part<Remake>(stage).progress() < 0; }, 120000), "all of it became text");
            for (int i = 0; i < stage.notebook()->pageCount(); ++i) {
                stage.view()->scrollToPage(i);
                Q::pump(800);
                shot(stage, qPrintable(QStringLiteral("other%1").arg(i + 1)));
            }
            return;
        }
        Stage stage;
        open(stage, makeInk(QStringLiteral("Whole"), {QStringLiteral("en-usual"), QStringLiteral("zh-neat"), QStringLiteral("math-neat"), QStringLiteral("de-usual")}));
        Remake& remade = part<Remake>(stage);
        QList<QJsonArray> before;
        for (int i = 0; i < 4; ++i) {
            before.append(inkOf(stage, i));
        }
        const auto isOver = [&] { return remade.progress() < 0; };
        const auto same = [&] {
            for (int i = 0; i < 4; ++i) {
                if (inkOf(stage, i) != before[i] || !textsOf(stage, i).isEmpty()) {
                    return false;
                }
            }
            return true;
        };
        stage.app.run(QStringLiteral("ink.tidy_all"));
        check(wait(isOver, 30000), "all pages");
        bool all = true;
        for (int i = 0; i < 4; ++i) {
            all = all && inkOf(stage, i) != before[i];
        }
        check(all, "are tidied");
        stage.app.run(QStringLiteral("edit.undo"));
        check(wait([&] { return isOver() && same(); }), "one step to undo");
        stage.app.run(QStringLiteral("ink.text_all"));
        Q::pump(300);
        shot(stage, "remake_work");
        check(wait(isOver, 60000), "all pages become text");
        for (int i = 0; i < 4; ++i) {
            // (the third has nothing but formulas, which nobody has read thoroughly)
            check(textsOf(stage, i).isEmpty() == (i == 2) && (i != 2 || inkOf(stage, i) == before[i]), qPrintable(QStringLiteral("page %1").arg(i + 1)));
        }
        for (int i = 0; i < 4; ++i) {
            stage.view()->scrollToPage(i);
            Q::pump(600);
            shot(stage, qPrintable(QStringLiteral("remake_text%1").arg(i + 1)));
        }
        stage.app.run(QStringLiteral("ink.back_all"));
        check(wait([&] { return isOver() && same(); }), "and ink again");
    }

    static void remakePhone()
    {
        Stage stage({400, 800});
        open(stage, makeInk(QStringLiteral("Pocket"), {QStringLiteral("en-usual")}));
        Remake& remade = part<Remake>(stage);
        for (const char* style : {"material", "winui", "adwaita", "plasma"}) {
            Settings::set(Option::style, QLatin1String(style));
            Q::pump(200);
            stage.app.run(QStringLiteral("ink.tidy_page"));
            check(wait([&] { return !remade.waits() && isSeen(stage, "remakeBar"); }), style);
            Q::pump(300);
            const QQuickItem* const bar = Q::Stage::find(stage.app.root(), QLatin1String("remakeBar"));
            check(QRectF(0, 0, 400, 800).contains(QRectF(bar->mapToScene({0, 0}), QSizeF(bar->width(), bar->height()))), "all of it can be seen");
            QSet<QString> found;
            AppWindowTests::lookOver(stage.app.root(), QRectF(QPointF(), stage.app.root()->size()), true, found);
            for (const QString& one : std::as_const(found)) {
                printf("  look: %s: %s\n", style, qPrintable(one));
            }
            shot(stage, qPrintable(QStringLiteral("remake_phone_") + QLatin1String(style)));
            check(stage.click("remakeDone"), "Done");
            Q::pump(200);
            shot(stage, qPrintable(QStringLiteral("remake_pill_") + QLatin1String(style)));
            check(stage.click("remakeBack"), "back");
            Q::pump(100);
            check(!remade.isRemade(Remake::Page), "as it was");
        }
        Settings::remove(Option::style);
        stage.app.talk().open(QStringLiteral("remake"));
        Q::pump(500);
        shot(stage, "remake_phone_sheet");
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

    /// The card of an annotation, with one thing and with several, and cards beside the page
    static void cardScenes(Stage& stage, bool touch, const std::function<void(const char*)>& all)
    {
        open(stage, make(QStringLiteral("Cards"), 4));
        QuickCards& cards = cardsOf(stage);
        part<QuickTools>(stage).pick(QStringLiteral("pen"));
        LinkObject* one = putSign(stage, 0, {330, 170}, {QStringLiteral("Only true if the **columns are independent**. This comes up in the exam.")});
        LinkObject* several = putSign(stage, 0, {180, 330}, {QStringLiteral("For $n > 2$ use\n\n$$\\det A = \\sum_{i=1}^{n} a_{ij} C_{ij}$$"), QStringLiteral("- [x] read chapter 3\n- [ ] exercise 4")}, false, QStringLiteral("determinant of a matrix"));
        several->iconColor = QColor(29, 153, 243);
        LinkSlot thing;
        thing.type = LinkSlot::Type::Position;
        thing.targetPageUuid = stage.notebook()->pageUuidAt(2);
        several->attach(thing);
        thing = LinkSlot();
        thing.type = LinkSlot::Type::Url;
        thing.url = QStringLiteral("https://en.wikipedia.org/wiki/Determinant");
        several->attach(thing);
        LinkObject* third = putSign(stage, 0, {120, 560}, {QStringLiteral("Ask about this on Monday")}, false, QStringLiteral("rank"));
        third->iconColor = QColor(39, 174, 96);
        const QString ids[] = {one->id, several->id, third->id};
        const Annotations::Where first{stage.notebook()->pageUuidAt(0), {0, 0}, ids[0]}, second{first.page, {0, 0}, ids[1]};
        Q::pump(300);
        const auto press = [&](const char* where, const char* name) {
            stage.click(where, name);
            Q::pump(300);
        };
        const auto shoot = [&](const char* what) { all(qPrintable(QStringLiteral("cards-") + QLatin1String(what))); };
        cards.openAt(0, QRectF(334, 174, 10, 10));
        Q::pump(400);
        check(cards.isOpen(), "one thing");
        shoot("one");
        press("card", "cardMore");
        shoot("menu");
        press("card", "cardMore");
        if (touch) {
            stage.app.form().setKeyboard(int(stage.content()->height() * 0.38));
        }
        stage.click(stage.in("card", "noteText"));
        Q::pump(400);
        check(cards.writing() == 0, "one can write");
        if (const QString out = qEnvironmentVariable("SN_TEST_PICTURES"); !out.isEmpty()) {
            // Another style would end it
            stage.grab().save(QStringLiteral("%1/%2x%3~cards-writing~%4.png").arg(out).arg(stage.content()->width()).arg(stage.content()->height())
                                  .arg(qEnvironmentVariable("SN_TEST_WORDS")));
        }
        stage.app.form().setKeyboard(0);
        cards.close();
        Q::pump(300);
        cards.openAt(0, QRectF(184, 334, 10, 10));
        Q::pump(400);
        shoot("several");
        cards.close();
        for (const QString& id : ids) {
            Annotations::change(*stage.view()->session(), nullptr, {first.page, {0, 0}, id}, [](LinkObject& l) { l.pinned = true; });
        }
        stage.app.setSidebarOpen(false);
        Q::pump(500);
        const qreal zoom = stage.view()->zoomLevel();
        stage.view()->setZoomLevel(qMin(zoom, stage.view()->width() / 1130.0));
        Q::pump(400);
        check(cards.pinned()->rowCount() == 3 || stage.app.form().isNarrow(), "three cards beside the page");
        shoot("pinned");
        cards.openAt(0, QRectF(184, 334, 10, 10));
        Q::pump(400);
        shoot("pinned-open");
        cards.close();
        for (const QString& id : ids) {
            cards.unpin(id);
        }
        stage.view()->setZoomLevel(zoom);
        stage.app.setSidebarOpen(true);
        Q::pump(300);
        cards.newNote();
        Q::pump(200);
        all("cards-where");
        cards.stopWaiting();
        stage.view()->selectOnly(Annotations::find(*stage.notebook(), second));
        Q::pump(300);
        all("cards-selected");
        stage.view()->putDownSelection();
        stage.app.setSidebarOpen(true);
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

        if (const QString part = qEnvironmentVariable("SN_TEST_PART"); part.isEmpty() || part == QLatin1String("cards")) {
            cardScenes(stage, touch, all);
            if (!part.isEmpty()) {
                return;
            }
        }

        // Text that is written: the bar, its menus and sheets
        open(stage, make(QStringLiteral("Text"), 1));
        part<QuickTools>(stage).pick(QStringLiteral("text"));
        const QPointF on = stage.view()->documentToViewport(stage.view()->pagePosition(0) + QPointF(90, touch ? 130 : 520)) + Q::Stage::find(stage.app.root(), QLatin1String("canvases"))->mapToScene(QPointF());
        Q::pump(700);  // a hand that rests while it appears is no tap
        all("text-before");
        touch ? Q::touch(stage, on) : Q::click(stage, on);
        Q::pump(400);
        if (!wordsOf(stage).isOn()) {
            Q::touch(stage, on);  // the first one closed the sidebar that lay over the page
            Q::pump(200);
        }
        check(wordsOf(stage).isOn(), "one can write");
        if (touch) {
            stage.app.form().setKeyboard(int(size.height() * 0.38));
        }
        Q::pump(500);
        type(stage, QStringLiteral("# Shopping\nWhat we need for "));
        combine(stage, Qt::Key_B);
        type(stage, QStringLiteral("Sunday"));
        combine(stage, Qt::Key_B);
        type(stage, QStringLiteral(", and a line that is long enough to go on below the first one.\n[x] milk\n[] bread\n\n- a\n- b"));
        Q::pump(300);
        all("text-bar");
        for (const char* menu : {"textStyle", "textColor", "textList", "textMore"}) {
            stage.click("textBar", menu);
            Q::pump(300);
            all(menu);
            stage.app.setPanel({});
            Q::pump(200);
        }
        type(stage, QStringLiteral("\nso $\\frac{1}{n}$ and $x_n \\le \\sqrt{2}$, "));
        combine(stage, Qt::Key_M);
        type(stage, QStringLiteral("\\sum_{k=1}^n k = \\frac{n(n+1)}{2}"));
        Q::pump(300);
        all("text-formula");
        for (const char* menu : {"signGreek", "signMore"}) {
            stage.click("textBar", menu);
            Q::pump(300);
            all(menu);
            stage.app.setPanel({});
            Q::pump(200);
        }
        Q::key(stage, Qt::Key_Return);
        type(stage, QStringLiteral("\n$$\\int_0^1 \\begin{pmatrix}a&b\\\\c&d\\end{pmatrix} x^2 dx$$"));
        Q::pump(300);
        all("text-formulas");
        stage.app.form().setKeyboard(0);
        sheet("text-letters", QStringLiteral("letters"), {{QStringLiteral("of"), QStringLiteral("typing")}});
        sheet("text-font", QStringLiteral("font"), {{QStringLiteral("of"), QStringLiteral("typing")}});
        stage.app.back();
        Q::pump(200);
        if (!boxes(stage).isEmpty()) {
            stage.view()->putDownSelection();
            const QPointF at = middleOf(stage, boxes(stage).first());
            touch ? Q::touch(stage, at) : Q::click(stage, at);
            Q::pump(300);
            all("text-chosen");
            sheet("text-box", QStringLiteral("letters"), {{QStringLiteral("of"), QStringLiteral("box")}});
            stage.view()->putDownSelection();
        }
        sheet("text-tool", QStringLiteral("tool"));
        part<QuickTools>(stage).pick(QStringLiteral("pen"));
        if (qEnvironmentVariable("SN_TEST_PART") == QLatin1String("text")) {
            return;
        }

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

    /// 5000 notes on 500 pages, and so many pinned beside the first page and the second: how
    /// smoothly the pages move, on a real screen
    static void manyNotes(int pinned)
    {
        SettingsFile settings;
        const QTemporaryDir folder;
        s_folder = folder.path();
        Settings::set(Option::welcomed, true);
        Settings::set(Option::restoreTabs, false);
        Settings::set(Option::sidebarOpen, false);
        Settings::set(Option::notesFolders, QStringList{s_folder});
        setvbuf(stdout, nullptr, _IONBF, 0);
        const QString path = make(QStringLiteral("Many"), 500);
        {
            const auto doc = Document::loadBundle(path);
            for (int page = 0; page < 500; ++page) {
                for (int i = 0; i < (page < 2 ? qMax(10, pinned) : 10); ++i) {
                    auto link = std::make_unique<LinkObject>();
                    link->position = {30.0 + 60 * (i % 10), 60.0 + 20 * i};
                    link->description = QStringLiteral("thing %1").arg(i);
                    link->pinned = page < 2 && i < pinned;
                    MarkdownNote note = Annotations::newNote(link->description);
                    note.content = QStringLiteral("Note %1 with a **few** words and $x^%1$").arg(i);
                    doc->saveNote(note);
                    LinkSlot slot;
                    slot.type = LinkSlot::Type::Markdown;
                    slot.markdownNoteId = note.id;
                    link->attach(slot);
                    doc->page(page)->addObject(std::move(link));
                }
                doc->markPageDirty(page);
            }
            check(doc->saveBundle(path), "a notebook with many notes");
        }
        Stage stage({1200, 900});
        QElapsedTimer time;
        time.start();
        stage.app.openNotebook(path);
        wait([&] { return stage.view() != nullptr; });
        printf("  %8lld ms  open\n", time.elapsed());
        Q::pump(1500);
        const qreal fits = stage.view()->zoomLevel();
        const auto smooth = [&](const char* what, auto step) {
            constexpr int kMs = 2500;
            QQuickWindow* window = stage.content();
            int shown = 0;
            QList<double> gaps;
            QElapsedTimer clock;
            clock.start();
            double before = 0.0;
            const auto moving = std::make_unique<QObject>();
            QObject::connect(window, &QQuickWindow::frameSwapped, moving.get(), [&] {
                const double now = double(clock.nsecsElapsed()) / 1e6;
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
        const QPointF pan = stage.view()->panOffset();
        smooth("the first page moves", [&](int i) { stage.view()->setPanOffset({pan.x(), pan.y() + 400 * (1 - std::cos(i / 40.0))}); });
        smooth("it is zoomed", [&](int i) { stage.view()->setZoomLevel(fits * (1.0 + 0.3 * std::sin(i / 40.0))); });
        stage.view()->setZoomLevel(fits);
        smooth("through the pages", [&](int i) { stage.view()->setPanOffset({pan.x(), i * 25.0}); });
        stage.view()->setPanOffset(pan);
        Q::pump(500);
        double longest = 0.0;
        QuickCards& cards = cardsOf(stage);
        for (int i = 0; i < 10; ++i) {
            const LinkObject* link = links(stage).value(i);
            time.start();
            cards.openAt(0, link->boundingRect());
            Q::pump(1);
            longest = qMax(longest, double(time.nsecsElapsed()) / 1e6);
            Q::pump(200);
            cards.close();
            Q::pump(200);
        }
        printf("  %8.1f ms  to open a card, at most\n", longest);
        smooth("a card opens and closes", [&](int i) { if (i % 60 == 1) cards.openAt(0, links(stage).first()->boundingRect()); else if (i % 60 == 31) cards.close(); });
        cards.close();
        QQuickItem* desk = Q::Stage::find(stage.app.root(), QLatin1String("desk"));
        printf("  %8d cards beside the pages\n", int(desk->childItems().size()) - 1);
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
