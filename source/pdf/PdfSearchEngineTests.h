#pragma once

// ============================================================================
// PdfSearchEngine tests
// ============================================================================
//
//   speedynote --test-pdfsearch
//
// Search runs on QtConcurrent workers that must never touch the Document
// (whose lazy page/tile loading and provider cache belong to the GUI thread).
// The GUI thread captures a snapshot; workers read pages that were not in
// memory straight from the bundle and read PDF text through their own
// providers. These tests check that every kind of match is still found that
// way, and that a search leaves the Document's pages unloaded.
// ============================================================================

#include "PdfSearchEngine.h"
#include "MuPdfProvider.h"
#include "MuPdfLocks.h"
#include "../core/Document.h"
#include "../core/MarkdownNote.h"
#include "../core/Page.h"
#include "../objects/LinkObject.h"
#include "../objects/TextBoxObject.h"
#include "../text/PlainLetters.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QSet>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <cmath>
#include <memory>

namespace PdfSearchEngineTests {

/// 3 pages of real (Helvetica) text: "needle" once on page 1, nothing on
/// page 2, "needle" twice on page 3.
inline bool writeTextPdf(const QString& path)
{
    fz_context* ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    bool ok = true;
    pdf_document* doc = nullptr;
    fz_font* font = nullptr;
    pdf_obj* fontRef = nullptr;
    fz_var(doc);
    fz_var(font);
    fz_var(fontRef);
    fz_try(ctx) {
        doc = pdf_create_document(ctx);
        font = fz_new_base14_font(ctx, "Helvetica");
        fontRef = pdf_add_simple_font(ctx, doc, font, PDF_SIMPLE_ENCODING_LATIN);
        const char* texts[] = {"(the needle is here) Tj",
                               "(nothing to find on this page) Tj",
                               "(needle one) Tj 0 -40 Td (needle two) Tj"};
        for (const char* text : texts) {
            pdf_obj* resources = pdf_new_dict(ctx, doc, 1);
            pdf_obj* fonts = pdf_dict_put_dict(ctx, resources, PDF_NAME(Font), 1);
            pdf_dict_puts(ctx, fonts, "F1", fontRef);
            fz_buffer* contents = fz_new_buffer(ctx, 128);
            fz_append_printf(ctx, contents, "BT /F1 24 Tf 72 700 Td %s ET\n", text);
            pdf_obj* page = pdf_add_page(ctx, doc, fz_make_rect(0, 0, 612, 792), 0, resources, contents);
            pdf_insert_page(ctx, doc, -1, page);
            pdf_drop_obj(ctx, page);
            pdf_drop_obj(ctx, resources);
            fz_drop_buffer(ctx, contents);
        }
        pdf_save_document(ctx, doc, path.toUtf8().constData(), nullptr);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, fontRef);
        fz_drop_font(ctx, font);
        pdf_drop_document(ctx, doc);
    }
    fz_catch(ctx) {
        ok = false;
    }
    fz_drop_context(ctx);
    return ok;
}

/// One page whose MediaBox does not start at (0,0) -- [100 200 712 992] -- with
/// "needle" drawn 72 pt from the left edge and its baseline 92 pt below the top.
/// (MuPDF folds the MediaBox offset into the page transform, so this checks the
/// coordinate contract end to end rather than the provider's own subtraction.)
inline bool writeOffsetOriginPdf(const QString& path)
{
    fz_context* ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    if (!ctx) {
        return false;
    }
    bool ok = true;
    pdf_document* doc = nullptr;
    fz_font* font = nullptr;
    pdf_obj* fontRef = nullptr;
    fz_var(doc);
    fz_var(font);
    fz_var(fontRef);
    fz_try(ctx) {
        doc = pdf_create_document(ctx);
        font = fz_new_base14_font(ctx, "Helvetica");
        fontRef = pdf_add_simple_font(ctx, doc, font, PDF_SIMPLE_ENCODING_LATIN);
        pdf_obj* resources = pdf_new_dict(ctx, doc, 1);
        pdf_obj* fonts = pdf_dict_put_dict(ctx, resources, PDF_NAME(Font), 1);
        pdf_dict_puts(ctx, fonts, "F1", fontRef);
        fz_buffer* contents = fz_new_buffer(ctx, 64);
        fz_append_string(ctx, contents, "BT /F1 24 Tf 172 900 Td (needle) Tj ET\n");
        pdf_obj* page = pdf_add_page(ctx, doc, fz_make_rect(100, 200, 712, 992), 0, resources, contents);
        pdf_insert_page(ctx, doc, -1, page);
        pdf_drop_obj(ctx, page);
        pdf_drop_obj(ctx, resources);
        fz_drop_buffer(ctx, contents);
        pdf_save_document(ctx, doc, path.toUtf8().constData(), nullptr);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, fontRef);
        fz_drop_font(ctx, font);
        pdf_drop_document(ctx, doc);
    }
    fz_catch(ctx) {
        ok = false;
    }
    fz_drop_context(ctx);
    return ok;
}

inline void addTextBox(Page* page, const QString& text)
{
    auto box = std::make_unique<TextBoxObject>();
    box->text = text;
    box->position = QPointF(80, 400);
    box->size = QSizeF(400, 80);
    page->addObject(std::move(box));
}

struct ScanResult {
    bool completed = false;
    int total = -1;
    QSet<int> pages;
    QList<int> order;
    QVector<PdfSearchMatch> all;
};

/// Run a whole-document scan and wait for scanComplete.
inline ScanResult scan(PdfSearchEngine& engine, const QString& text, int from = 0, bool wholeWord = false)
{
    ScanResult result;
    // The engine as context: the signals come from its scan thread, and this
    // queues the lambdas onto this (the engine's) thread, where result is read.
    QMetaObject::Connection c1 = QObject::connect(
        &engine, &PdfSearchEngine::pageScanned, &engine,
        [&result](int page, const QVector<PdfSearchMatch>& matches) {
            result.pages.insert(page);
            result.order.append(page);
            result.all += matches;
        });
    QMetaObject::Connection c2 = QObject::connect(
        &engine, &PdfSearchEngine::scanComplete, &engine,
        [&result](int total) { result.total = total; result.completed = true; });
    engine.scanAllPages(text, false, wholeWord, from);
    QElapsedTimer timer;
    timer.start();
    while (!result.completed && timer.elapsed() < 15000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    QObject::disconnect(c1);
    QObject::disconnect(c2);
    return result;
}

inline bool check(bool condition, const char* what)
{
    qDebug().noquote() << (condition ? "  PASS" : "  FAIL") << what;
    return condition;
}

/// An annotation with a note
inline bool addNote(Document* doc, Page* page, const QString& name, const QString& title, const QString& text)
{
    MarkdownNote note;
    note.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    note.title = title;
    note.content = text;
    auto link = std::make_unique<LinkObject>();
    link->description = name;
    link->position = QPointF(50, 60);
    link->linkSlots[0].type = LinkSlot::Type::Markdown;
    link->linkSlots[0].markdownNoteId = note.id;
    page->addObject(std::move(link));
    return doc->saveNote(note);
}

inline bool runNoteTests()
{
    bool ok = true;
    QTemporaryDir dir;
    const QString bundle = dir.filePath(QStringLiteral("notes.snb"));
    auto doc = Document::createNew(QStringLiteral("Notes"));
    while (doc->pageCount() < 5) {
        doc->addPage();
    }
    if (!check(doc->saveBundle(bundle), "notes: a notebook")) {
        return false;
    }
    ok &= addNote(doc.get(), doc->page(1), QStringLiteral("Tensor"), QStringLiteral("Tensor"), QStringLiteral("needle, and another needle"));
    ok &= addNote(doc.get(), doc->page(3), QStringLiteral("The needle"), QStringLiteral("Title"), QStringLiteral("nothing"));
    ok &= addNote(doc.get(), doc->page(4), QStringLiteral("Name"), QStringLiteral("Needles"), QStringLiteral("nothing"));
    addTextBox(doc->page(0), QStringLiteral("Here is a long sentence before it, so that it begins later, and then a needle in a text box"));
    for (const int page : {0, 1, 3, 4}) {
        doc->markPageDirty(page);
    }
    ok = check(ok, "notes: written");
    for (const bool fromDisk : {false, true}) {
        if (fromDisk) {
            ok &= check(doc->saveBundle(bundle), "notes: saved");
            doc = Document::loadBundle(bundle);
        }
        PdfSearchEngine engine;
        engine.setDocument(doc.get());
        ScanResult r = scan(engine, QStringLiteral("needle"));
        ok &= check(r.completed && r.total == 4 && r.pages == QSet<int>({0, 1, 3, 4}),
                    fromDisk ? "notes: in the text, a name and a title, from disk" : "notes: in the text, a name and a title");
        int inNotes = 0;
        for (const PdfSearchMatch& match : std::as_const(r.all)) {
            inNotes += match.source == PdfSearchMatch::Note && match.boundingRect.topLeft() == QPointF(50, 60) && !match.onTile();
            ok &= check(match.around.contains(QLatin1String("needle"), Qt::CaseInsensitive), "the text around it");
        }
        ok &= check(inNotes == 3, "notes: where their annotations are, each once");
        ok &= check(r.all.size() == 4 && r.all[0].around.startsWith(QChar(0x2026)) && r.all[0].around.size() < 130, "only some of a long text");
        r = scan(engine, QStringLiteral("needle"), 3);
        ok &= check(r.order == QList<int>({3, 4, 0, 1}), "beginning where the user is, then from the first page on");
        r = scan(engine, QStringLiteral("needle"), 99);
        ok &= check(r.total == 4, "beginning behind the last page");
        r = scan(engine, QStringLiteral("needle"), 0, true);
        ok &= check(r.total == 3 && !r.pages.contains(4), "whole words only");

        // The matches of one scan never come as those of the next
        for (int i = 0; i < 20; ++i) {
            engine.scanAllPages(QStringLiteral("needle"), false, false);
            QThread::msleep(i % 5);
            r = scan(engine, QStringLiteral("nothing"));
            if (r.total != 2 || r.pages != QSet<int>({3, 4})) {
                ok = check(false, "a scan that was replaced says nothing any more");
                break;
            }
        }
        engine.cancelAndWait();
        engine.setDocument(nullptr);
    }

    // A canvas: tiles that are not in memory, without recognized text
    const QString canvas = dir.filePath(QStringLiteral("canvas.snb"));
    doc = Document::createNew(QStringLiteral("Canvas"), Document::Mode::Edgeless);
    for (const int x : {0, 7}) {
        addTextBox(doc->getOrCreateTile(x, 0), QStringLiteral("needle on a tile"));
        doc->markTileDirty({x, 0});
    }
    ok &= check(doc->saveBundle(canvas), "canvas: saved");
    doc = Document::loadBundle(canvas);
    PdfSearchEngine engine;
    engine.setDocument(doc.get());
    const ScanResult r = scan(engine, QStringLiteral("needle"));
    ok &= check(r.total == 2 && r.all.size() == 2 && r.all[0].onTile() && r.all[0].tileX + r.all[1].tileX == 7,
                "canvas: text boxes on tiles that are not in memory");
    engine.cancelAndWait();
    engine.setDocument(nullptr);
    return ok;
}

/// Dots and accents don't matter, in what was typed and in what was written by hand
inline bool runAccentTests()
{
    qDebug() << "--- a and \u00e4 ---";
    bool ok = check(plainLetters(QStringLiteral("\u00c4rger \u00fcber caf\u00e9, \u01d6, \u00df \u304c \u0439 \u4e2d"))
                        == QStringLiteral("Arger uber cafe, u, \u00df \u304c \u0439 \u4e2d"), "only Latin letters lose their dots");
    auto doc = Document::createNew(QStringLiteral("Accents"));
    addTextBox(doc->page(0), QStringLiteral("Gr\u00fc\u00dfe aus dem Caf\u00e9"));
    VectorStroke stroke;
    stroke.id = QStringLiteral("ink");
    stroke.points = {{{100, 400}, 1}, {{300, 400}, 1}};
    stroke.updateBoundingBox();
    doc->page(0)->vectorLayers[0]->addStroke(stroke);
    InkLine line;
    line.at = {100, 400};
    line.top = -15;
    line.bottom = 15;
    line.strokes = {stroke.id};
    InkWord word;
    word.text = QStringLiteral("K\u00fcche");
    word.to = 100;
    line.words.append(word);
    word.text = QStringLiteral("Tur");  // without its dots
    word.from = 120;
    word.to = 200;
    line.words.append(word);
    doc->page(0)->inkText.lines = {line};
    PdfSearchEngine engine;
    engine.setDocument(doc.get());
    const auto count = [&](const QString& text, bool whole) { return scan(engine, text, 0, whole).total; };
    ok &= check(count(QStringLiteral("grusse"), false) == 0 && count(QStringLiteral("gru\u00dfe"), true) == 1, "typed: u finds \u00fc, as a whole word too");
    ok &= check(count(QStringLiteral("cafe"), true) == 1 && count(QStringLiteral("caf\u00e9"), false) == 1, "typed: caf\u00e9");
    ok &= check(count(QStringLiteral("kuche"), true) == 1 && count(QStringLiteral("k\u00fcche"), false) == 1, "written: u finds \u00fc");
    ok &= check(count(QStringLiteral("t\u00fcr"), true) == 1, "written: \u00fc finds the u whose dots weren't read");
    ok &= check(count(QStringLiteral("kuch"), true) == 0, "but not as a part, if it is to be a whole word");

    // Formulas, which the words have as LaTeX
    InkWord solve, formula;
    solve.text = QStringLiteral("Solve");
    solve.to = 60;
    formula.text = QStringLiteral("$x^2-\\frac{5}{y}=\\pi$");
    formula.from = 80;
    formula.to = 200;
    line.words = {solve, formula};
    doc->page(0)->inkText.lines = {line};
    engine.setDocument(nullptr);
    engine.setDocument(doc.get());
    ok &= check(count(QStringLiteral("x2"), false) == 1 && count(QStringLiteral("x^2 - \\frac{5}"), false) == 1 && count(QString(QChar(0x3C0)), false) == 1, "a formula: as one sees it, and as LaTeX");
    ok &= check(count(QStringLiteral("frac"), false) == 0 && count(QStringLiteral("a"), false) == count(QStringLiteral("a"), true) + 2, "but not by the names in it");
    ok &= check(count(QStringLiteral("solve x2"), false) == 1, "with the word before it");
    engine.cancelAndWait();
    engine.setDocument(nullptr);
    return ok;
}

inline bool runAllTests()
{
    qDebug() << "";
    qDebug() << "========================================";
    qDebug() << "   PdfSearchEngine Tests";
    qDebug() << "========================================";
    bool ok = true;

    QTemporaryDir dir;
    const QString pdfPath = dir.filePath(QStringLiteral("text.pdf"));
    if (!dir.isValid() || !writeTextPdf(pdfPath)) {
        qDebug() << "  FAIL could not write the text PDF";
        return false;
    }

    // ----- Paged, everything in memory (a fresh notebook) -----
    auto doc = Document::createForPdf(QStringLiteral("Search"), pdfPath);
    if (!doc || doc->pageCount() != 3) {
        qDebug() << "  FAIL the text PDF did not open as a 3-page notebook";
        return false;
    }
    addTextBox(doc->page(1), QStringLiteral("a needle in a text box"));
    {
        PdfSearchEngine engine;
        engine.setDocument(doc.get());
        const ScanResult r = scan(engine, QStringLiteral("needle"));
        ok &= check(r.completed && r.total == 4,
                    "in memory: PDF text (pages 1 and 3) + text box (page 2) = 4 matches");
        ok &= check(r.pages == QSet<int>({0, 1, 2}), "in memory: matches on all three pages");
        engine.setDocument(nullptr);
    }

    // ----- Paged, saved and reopened: nothing in memory -----
    const QString bundle = dir.filePath(QStringLiteral("search.snb"));
    if (!doc->saveBundle(bundle)) {
        qDebug() << "  FAIL could not save the bundle";
        return false;
    }
    doc.reset();
    auto reopened = Document::loadBundle(bundle);
    if (!reopened || reopened->pageCount() != 3) {
        qDebug() << "  FAIL the bundle did not reopen";
        return false;
    }
    {
        bool anyLoaded = false;
        for (int i = 0; i < 3; ++i) {
            anyLoaded |= reopened->isPageLoaded(i);
        }
        PdfSearchEngine engine;
        engine.setDocument(reopened.get());
        const ScanResult r = scan(engine, QStringLiteral("needle"));
        ok &= check(r.completed && r.total == 4,
                    "from disk: the same 4 matches (text box read from the page file)");
        bool loadedAfter = false;
        for (int i = 0; i < 3; ++i) {
            loadedAfter |= reopened->isPageLoaded(i);
        }
        ok &= check(anyLoaded || !loadedAfter,
                    "from disk: the search loaded no page into the Document");

        // Find Next walks pages through the same snapshot.
        bool found = false;
        int foundPage = -1;
        QMetaObject::Connection c = QObject::connect(
            &engine, &PdfSearchEngine::matchFound, &engine,
            [&](const PdfSearchMatch& m, const QVector<PdfSearchMatch>&) { found = true; foundPage = m.pageIndex; });
        engine.findNext(QStringLiteral("needle"), false, false, 1, -1);
        QElapsedTimer timer;
        timer.start();
        while (!found && timer.elapsed() < 15000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
        }
        QObject::disconnect(c);
        ok &= check(found && foundPage == 1, "Find Next from page 2 finds the text box on page 2");

        const ScanResult none = scan(engine, QStringLiteral("haystack"));
        ok &= check(none.completed && none.total == 0, "a word that is nowhere finds nothing");
        engine.cancelAndWait();
        engine.setDocument(nullptr);
    }

    // ----- Text boxes are relative to the page's top-left corner -----
    {
        const QString offsetPath = dir.filePath(QStringLiteral("offset.pdf"));
        if (!writeOffsetOriginPdf(offsetPath)) {
            qDebug() << "  FAIL could not write the offset-origin PDF";
            return false;
        }
        MuPdfProvider pdf(offsetPath);
        const QVector<PdfTextBox> boxes = pdf.textBoxes(0);
        const PdfTextBox* needle = nullptr;
        for (const PdfTextBox& box : boxes) {
            if (box.text == QStringLiteral("needle")) {
                needle = &box;
            }
        }
        const QRectF pageRect(QPointF(0, 0), pdf.pageSize(0));
        const bool placed = needle && std::abs(needle->boundingBox.left() - 72.0) < 2.0
                            && needle->boundingBox.top() > 60.0 && needle->boundingBox.bottom() < 100.0
                            && pageRect.contains(needle->boundingBox)
                            && needle->charBoundingBoxes.size() == needle->text.size()
                            && std::abs(needle->charBoundingBoxes.first().left() - 72.0) < 2.0;
        if (needle && !placed) {
            qDebug() << "     needle box" << needle->boundingBox << "page" << pageRect;
        }
        ok &= check(placed, "text boxes: relative to the page's top-left on a page whose MediaBox does not start at (0,0)");
    }

    // ----- Edgeless: a tile in memory -----
    {
        auto edgeless = Document::createNew(QStringLiteral("Edgeless"), Document::Mode::Edgeless);
        Page* tile = edgeless ? edgeless->getOrCreateTile(0, 0) : nullptr;
        if (!tile) {
            qDebug() << "  FAIL could not create an edgeless tile";
            return false;
        }
        addTextBox(tile, QStringLiteral("needle on a tile"));
        PdfSearchEngine engine;
        engine.setDocument(edgeless.get());
        const ScanResult r = scan(engine, QStringLiteral("needle"));
        ok &= check(r.completed && r.total == 1, "edgeless: the text box on a loaded tile is found");
        engine.setDocument(nullptr);
    }

    ok &= runNoteTests();
    ok &= runAccentTests();

    qDebug() << "";
    qDebug() << (ok ? "✅ PdfSearchEngine tests passed" : "❌ PdfSearchEngine tests failed");
    qDebug() << "========================================";
    return ok;
}

} // namespace PdfSearchEngineTests
