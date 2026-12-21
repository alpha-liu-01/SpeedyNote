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
#include "../core/Page.h"
#include "../objects/TextBoxObject.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QSet>
#include <QTemporaryDir>
#include <QThread>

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
};

/// Run a whole-document scan and wait for scanComplete.
inline ScanResult scan(PdfSearchEngine& engine, const QString& text)
{
    ScanResult result;
    // The engine as context: the signals come from its scan thread, and this
    // queues the lambdas onto this (the engine's) thread, where result is read.
    QMetaObject::Connection c1 = QObject::connect(
        &engine, &PdfSearchEngine::pageScanned, &engine,
        [&result](int page, const QVector<PdfSearchMatch>&) { result.pages.insert(page); });
    QMetaObject::Connection c2 = QObject::connect(
        &engine, &PdfSearchEngine::scanComplete, &engine,
        [&result](int total) { result.total = total; result.completed = true; });
    engine.scanAllPages(text, false, false);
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

    qDebug() << "";
    qDebug() << (ok ? "✅ PdfSearchEngine tests passed" : "❌ PdfSearchEngine tests failed");
    qDebug() << "========================================";
    return ok;
}

} // namespace PdfSearchEngineTests
