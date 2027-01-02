#pragma once

// ============================================================================
// ObjectExportTests - what is on the page is in the exported PDF
// ============================================================================
// Part of --test-pdfexporter. Each test exports a notebook, opens the PDF with
// MuPDF and compares it with what the canvas would draw, or looks for the text
// and the links in it.
// ============================================================================

#include "MuPdfExporter.h"

#ifdef SPEEDYNOTE_MUPDF_EXPORT

#include "MuPdfLocks.h"
#include "PdfTileTests.h"
#include "../core/Document.h"
#include "../core/MarkdownNote.h"
#include "../core/Page.h"
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"
#include "../objects/ObjectPictureTests.h"
#include "../objects/TextBoxObject.h"
#include "../objects/UnknownObject.h"

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <QDebug>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QThread>

#include <array>
#include <clocale>
#include <cmath>
#include <functional>
#include <memory>

namespace ObjectExportTests {

inline int& failures()
{
    static int count = 0;
    return count;
}

inline bool check(bool ok, const QString& what)
{
    failures() += ok ? 0 : 1;
    qDebug().noquote() << (ok ? "PASS:" : "FAIL:") << what;
    return ok;
}

struct Exported {
    struct Link { QRectF rect; QString address; };  ///< in page units
    struct OnePage {
        QImage picture;  ///< one pixel per page unit
        QString text;
        QVector<Link> links;
        QStringList comments;
    };
    bool ok = false;
    int leftOut = 0;
    QByteArray file;
    QVector<OnePage> pages;
};

/// Render at 3x and make it smaller, which evens out different antialiasing.
constexpr int kOver = 3;

inline Exported exportNotebook(Document* doc, PdfExportOptions options = {})
{
    Exported out;
    QTemporaryDir dir;
    options.outputPath = dir.filePath(QStringLiteral("out.pdf"));
    MuPdfExporter exporter;
    exporter.setDocument(doc);
    const PdfExportResult result = exporter.exportPdf(options);
    if (!result.success) {
        qDebug() << "export failed:" << result.errorMessage;
        return out;
    }
    out.leftOut = result.objectsLeftOut;
    QFile file(options.outputPath);
    if (file.open(QIODevice::ReadOnly)) {
        out.file = file.readAll();
    }

    fz_context* ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    fz_register_document_handlers(ctx);
    pdf_document* pdf = nullptr;
    fz_var(pdf);
    fz_try(ctx) {
        pdf = pdf_open_document(ctx, options.outputPath.toUtf8().constData());
        for (int i = 0; i < pdf_count_pages(ctx, pdf); ++i) {
            Exported::OnePage page;
            const float scale = kOver * 96 / 72.0f;
            fz_pixmap* pix = fz_new_pixmap_from_page_number(ctx, &pdf->super, i,
                                                            fz_scale(scale, scale),
                                                            fz_device_rgb(ctx), 0);
            const QImage big(fz_pixmap_samples(ctx, pix), fz_pixmap_width(ctx, pix),
                             fz_pixmap_height(ctx, pix), fz_pixmap_stride(ctx, pix),
                             QImage::Format_RGB888);
            page.picture = big.scaled(big.size() / kOver, Qt::IgnoreAspectRatio,
                                      Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
            fz_drop_pixmap(ctx, pix);

            fz_buffer* text = fz_new_buffer_from_page_number(ctx, &pdf->super, i, nullptr);
            page.text = QString::fromUtf8(fz_string_from_buffer(ctx, text));
            fz_drop_buffer(ctx, text);

            pdf_page* loaded = pdf_load_page(ctx, pdf, i);
            fz_link* links = pdf_load_links(ctx, loaded);
            for (const fz_link* l = links; l; l = l->next) {
                const qreal u = 96 / 72.0;
                page.links.append({QRectF(QPointF(l->rect.x0 * u, l->rect.y0 * u),
                                          QPointF(l->rect.x1 * u, l->rect.y1 * u)),
                                   QString::fromUtf8(l->uri)});
            }
            fz_drop_link(ctx, links);
            for (pdf_annot* a = pdf_first_annot(ctx, loaded); a; a = pdf_next_annot(ctx, a)) {
                page.comments.append(QString::fromUtf8(pdf_annot_contents(ctx, a)));
            }
            fz_drop_page(ctx, &loaded->super);
            out.pages.append(page);
        }
        out.ok = true;
    }
    fz_always(ctx) {
        pdf_drop_document(ctx, pdf);
    }
    fz_catch(ctx) {
        qDebug() << "the PDF can't be read:" << fz_caught_message(ctx);
        out.ok = false;
    }
    fz_drop_context(ctx);
    return out;
}

/// @p draw in page units, the way exportNotebook() makes its pictures.
inline QImage drawn(const QSizeF& size, const std::function<void(QPainter&)>& draw)
{
    QImage big((size * kOver).toSize(), QImage::Format_RGB32);
    big.fill(Qt::white);
    QPainter p(&big);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.scale(kOver, kOver);
    draw(p);
    p.end();
    return big.scaled(big.size() / kOver, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
        .convertToFormat(QImage::Format_RGB32);
}

/// How much of what @p wanted shows on white isn't the same in @p got, in per
/// cent. A pixel's neighbours count too: hinting moves glyphs a little.
inline qreal difference(const QImage& wanted, const QImage& got, const QRect& where = QRect())
{
    const QRect area = where.isNull() ? wanted.rect() : where.intersected(wanted.rect());
    qint64 ink = 0, off = 0;
    const auto distance = [](QRgb a, QRgb b) {
        return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                         std::abs(qBlue(a) - qBlue(b))});
    };
    const auto nearest = [&](const QImage& from, int x, int y, QRgb color) {
        int best = 255;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (from.valid(x + dx, y + dy)) {
                    best = std::min(best, distance(from.pixel(x + dx, y + dy), color));
                }
            }
        }
        return best;
    };
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
            const QRgb a = wanted.pixel(x, y);
            const QRgb b = got.valid(x, y) ? got.pixel(x, y) : qRgb(255, 0, 255);
            ink += distance(a, qRgb(255, 255, 255)) > 24 || distance(b, qRgb(255, 255, 255)) > 24;
            off += std::max(nearest(got, x, y, a), nearest(wanted, x, y, b)) > 72;
        }
    }
    return ink == 0 ? (off ? 100.0 : 0.0) : 100.0 * off / ink;
}

/// SN_EXPORT_SHOTS=dir: keep pictures of what was compared.
inline void keep(const QString& name, const QImage& wanted, const QImage& got)
{
    const QString dir = qEnvironmentVariable("SN_EXPORT_SHOTS");
    if (dir.isEmpty()) {
        return;
    }
    QImage both(wanted.width() + got.width() + 10, wanted.height(), QImage::Format_RGB32);
    both.fill(Qt::darkGray);
    QPainter p(&both);
    p.drawImage(0, 0, wanted);
    p.drawImage(wanted.width() + 10, 0, got);
    p.end();
    both.save(dir + '/' + QString(name).replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")),
                                               QStringLiteral("_")) + QStringLiteral(".png"));
}

inline std::unique_ptr<TextBoxObject> textBox(const QString& text, const QPointF& at, qreal width = 220)
{
    auto box = std::make_unique<TextBoxObject>();
    box->text = text;
    box->fontSize = 16;
    box->textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
    box->fontColor = Qt::black;
    box->backgroundColor = QColor(255, 250, 210);
    box->position = at;
    box->reflowToWidth(width);
    return box;
}

inline VectorStroke stroke(const QPointF& from, const QPointF& to, const QColor& color, qreal width)
{
    VectorStroke s;
    s.color = color;
    s.baseThickness = width;
    for (int i = 0; i <= 10; ++i) {
        StrokePoint p;
        p.pos = from + (to - from) * (i / 10.0);
        s.points.append(p);
    }
    s.updateBoundingBox();
    return s;
}

/// What the canvas draws, except link badges and marks that are for the app.
inline void paintLikeCanvas(QPainter& p, const Page* page)
{
    const auto objects = [&](int affinity) {
        const VectorLayer* tied = size_t(affinity + 1) < page->vectorLayers.size()
            ? page->vectorLayers[size_t(affinity + 1)].get() : nullptr;
        page->renderObjectsWithAffinity(p, 1.0, affinity, !tied || tied->visible);
    };
    objects(-1);
    for (int i = 0; i < int(page->vectorLayers.size()); ++i) {
        if (page->vectorLayers[size_t(i)]->visible) {
            page->vectorLayers[size_t(i)]->render(p);
        }
        objects(i);
    }
}

/// Every kind of object, upright and turned, next to the same on the canvas.
inline void testEveryKind()
{
    const auto samples = ObjectPictureTests::samples();
    auto doc = Document::createNew(QStringLiteral("EveryKind"));
    struct Wanted { QString name; int page; std::unique_ptr<InsertedObject> object; };
    std::vector<Wanted> wanted;
    int next = 0;
    const auto add = [&](const ObjectPictureTests::Sample& sample, qreal rotation, const QString& name) {
        std::unique_ptr<InsertedObject> object = sample.object->exportCopy(false);
        if (!object) {
            return;
        }
        while (doc->pageCount() <= next) {
            doc->addPage();
        }
        Page* page = doc->page(next);
        page->backgroundType = Page::BackgroundType::None;
        object->rotation = rotation;
        auto placed = sample.object->pictureCopy();
        placed->rotation = rotation;
        page->addObject(std::move(placed));
        wanted.push_back({name, next++, std::move(object)});
    };
    for (const auto& sample : samples) {
        add(sample, 0, QString::fromUtf8(sample.name));
        add(sample, 30, QString::fromUtf8(sample.name) + QStringLiteral(", turned"));
        add(sample, 90, QString::fromUtf8(sample.name) + QStringLiteral(", on its side"));
    }
    check(wanted.size() >= 15, QStringLiteral("%1 cases to compare").arg(wanted.size()));
    const Exported out = exportNotebook(doc.get());
    if (!check(out.ok && out.pages.size() == doc->pageCount(), QStringLiteral("exported"))) {
        return;
    }
    for (const Wanted& w : wanted) {
        const Page* page = doc->page(w.page);
        const QRect where(20, 20, 420, 320);
        const QImage canvas = drawn(page->size, [&](QPainter& p) { w.object->render(p, 1.0); });
        const qreal off = difference(canvas, out.pages[w.page].picture, where);
        keep(w.name, canvas.copy(where), out.pages[w.page].picture.copy(where));
        const bool empty = difference(canvas, drawn(page->size, [](QPainter&) {}), where) < 1;
        check(!empty && off < 3.0, QStringLiteral("%1: %2 % different").arg(w.name).arg(off, 0, 'f', 2));
    }
}

/// Text boxes, images and ink above and below each other, on three layers of
/// which one is hidden. On paper and on a PDF.
inline void testOrderAndLayers()
{
    QTemporaryDir dir;
    const QString source = dir.filePath(QStringLiteral("source.pdf"));
    PdfTileTests::writeSyntheticPdf(source);
    for (const bool onPdf : {false, true}) {
        auto doc = onPdf ? Document::createForPdf(QStringLiteral("Order"), source)
                         : Document::createNew(QStringLiteral("Order"));
        Page* page = doc->page(0);
        while (page->vectorLayers.size() < 3) {
            page->addLayer(QStringLiteral("more"));
        }
        const QColor colors[] = {Qt::red, QColor(0, 160, 0), Qt::blue};
        for (int i = 0; i < 3; ++i) {
            page->vectorLayers[size_t(i)]->addStroke(
                stroke(QPointF(60, 120 + 40 * i), QPointF(460, 160 + 40 * i), colors[i], 12));
        }
        page->vectorLayers[1]->visible = false;
        for (int affinity = -1; affinity <= 2; ++affinity) {
            auto box = textBox(QStringLiteral("On layer %1").arg(affinity),
                               QPointF(70 + 60 * (affinity + 1), 90 + 25 * (affinity + 1)), 130);
            box->layerAffinity = affinity;
            box->backgroundColor.setHsv(60 * (affinity + 1), 90, 255);
            page->addObject(std::move(box));

            auto image = std::make_unique<ImageObject>();
            QPixmap pixmap(40, 30);
            pixmap.fill(QColor::fromHsv(60 * (affinity + 1), 255, 200));
            image->setPixmap(pixmap);
            image->position = QPointF(100 + 60 * (affinity + 1), 80 + 25 * (affinity + 1));
            image->size = QSizeF(40, 30);
            image->layerAffinity = affinity;
            image->zOrder = affinity % 2 ? -1 : 1;  // under or over the text box
            page->addObject(std::move(image));
        }
        const Exported out = exportNotebook(doc.get());
        const QString name = onPdf ? QStringLiteral("order and layers on a PDF")
                                   : QStringLiteral("order and layers on paper");
        if (!check(out.ok, name + QStringLiteral(": exported"))) {
            continue;
        }
        const QImage behind = onPdf ? doc->renderPdfPageToImage(0, qreal(96 * kOver)) : QImage();
        const QImage canvas = drawn(page->size, [&](QPainter& p) {
            if (!behind.isNull()) {
                p.drawImage(QRectF(QPointF(0, 0), page->size), behind);
            } else {
                page->renderBackground(p, nullptr, 1.0);
            }
            paintLikeCanvas(p, page);
        });
        keep(name, canvas, out.pages[0].picture);
        const qreal off = difference(canvas, out.pages[0].picture);
        check(off < 1.5, QStringLiteral("%1: %2 % different").arg(name).arg(off, 0, 'f', 2));
        check(!out.pages[0].text.contains(QStringLiteral("layer 0"))
                  && out.pages[0].text.contains(QStringLiteral("layer 1")),
              name + QStringLiteral(": nothing of a hidden layer"));
    }
}

/// PDF pages with a /Rotate, a CropBox, a box that doesn't start at 0, or a
/// UserUnit look the same with something on them as without.
inline void testOddPdfPages()
{
    QTemporaryDir dir;
    const QString source = dir.filePath(QStringLiteral("odd.pdf"));
    PdfTileTests::writeOddBoxesPdf(source);
    auto doc = Document::createForPdf(QStringLiteral("Odd"), source);
    for (int i = 0; i < doc->pageCount(); ++i) {
        doc->page(i)->vectorLayers[0]->addStroke(
            stroke(QPointF(5, 5), QPointF(30, 5), QColor(0, 160, 0), 3));
    }
    for (const bool dark : {false, true}) {
        PdfExportOptions options;
        options.darkModeBackground = dark;
        const Exported out = exportNotebook(doc.get(), options);
        if (!check(out.ok && out.pages.size() == doc->pageCount(), QStringLiteral("odd pages: exported"))) {
            return;
        }
        for (int i = 0; i < doc->pageCount(); ++i) {
            const Page* page = doc->page(i);
            const QImage canvas = drawn(page->size, [&](QPainter& p) {
                QImage pdf = doc->renderPdfPageToImage(i, 96 * kOver);
                if (dark) {
                    pdf.invertPixels();  // the same for black on white
                }
                p.drawImage(QRectF(QPointF(0, 0), page->size), pdf);
                paintLikeCanvas(p, page);
            });
            keep(QStringLiteral("odd page %1 %2").arg(i).arg(dark), canvas, out.pages[i].picture);
            const qreal off = difference(canvas, out.pages[i].picture);
            check(off < 2.0, QStringLiteral("odd PDF page %1%2: %3 % different").arg(i)
                                 .arg(dark ? QStringLiteral(", dark") : QString()).arg(off, 0, 'f', 2));
        }
    }
}

/// Text stays text: it is found, in other scripts too, and its links work.
inline void testTextAndLinks()
{
    auto doc = Document::createNew(QStringLiteral("TextAndLinks"));
    Page* page = doc->page(0);
    page->addObject(textBox(QStringLiteral("# A Heading\n\nSome **bold** words and a "
                                           "[website](https://example.com/a_(b)?q=1)"),
                            QPointF(100, 100), 400));
    page->addObject(textBox(QString::fromUtf8("Zażółć gęślą – 中文文本框 – Привет, 日本語 – 人 one two, office file"), QPointF(100, 300), 400));
    page->addObject(textBox(QStringLiteral("[broken](https://example.com/open(paren) and more"),
                            QPointF(100, 400), 400));
    auto turned = textBox(QStringLiteral("[turned](https://turned.example)"), QPointF(400, 600), 200);
    turned->rotation = 90;
    const QPointF middle = turned->boundingRect().center();
    page->addObject(std::move(turned));

    const auto link = [&](const QVector<QRectF>& region, const QStringList& addresses) {
        auto l = std::make_unique<LinkObject>();
        l->position = QPointF(50, 700);
        if (!region.isEmpty()) {
            l->setRegionFromPageRects(region);
            l->region.style = HighlightRegion::Style::Cover;
            l->region.color = QColor(255, 255, 0, 128);
        }
        for (int i = 0; i < addresses.size(); ++i) {
            l->linkSlots[i].type = LinkSlot::Type::Url;
            l->linkSlots[i].url = addresses[i];
        }
        LinkObject* raw = l.get();
        page->addObject(std::move(l));
        return raw;
    };
    link({}, {QStringLiteral("www.icon.example")});
    link({QRectF(100, 800, 200, 20), QRectF(100, 824, 90, 20)}, {QStringLiteral("https://marked.example/ü")});
    link({}, {QStringLiteral("javascript:alert(1)")})->position = QPointF(50, 740);
    link({}, {QStringLiteral("https://hidden.example")})->visible = false;

    const Exported out = exportNotebook(doc.get());
    if (!check(out.ok, QStringLiteral("text and links: exported"))) {
        return;
    }
    const Exported::OnePage& got = out.pages[0];
    const QString text = got.text.simplified();  // where lines break depends on the fonts
    for (const QString& word : {QStringLiteral("A Heading"), QStringLiteral("bold"), QStringLiteral("website"),
                                QString::fromUtf8("Zażółć gęślą"), QString::fromUtf8("中文文本框"),
                                QString::fromUtf8("日本語 – 人 one two"), QStringLiteral("office file"),
                                QString::fromUtf8("Привет"), QStringLiteral("turned"),
                                QStringLiteral("and more")}) {
        check(text.contains(word), QStringLiteral("the text \"%1\" is found in \"%2\"").arg(word, text));
    }
    const auto places = [&](const QString& address) {
        QVector<QRectF> rects;
        for (const auto& l : got.links) {
            if (l.address.startsWith(address)) {
                rects.append(l.rect);
            }
        }
        return rects;
    };
    const auto website = places(QStringLiteral("https://example.com/a_(b)?q=1"));
    check(website.size() == 1 && QRectF(100, 100, 400, 120).contains(website.value(0)),
          QStringLiteral("a link in a text box"));
    const auto sideways = places(QStringLiteral("https://turned.example"));
    check(sideways.size() == 1 && sideways[0].height() > sideways[0].width()
              && std::abs(sideways[0].center().x() - middle.x()) < 20,
          QStringLiteral("a link in a text box that is turned"));
    const auto icon = places(QStringLiteral("http://www.icon.example"));
    check(icon.size() == 1 && QRectF(49, 699, 26, 26).contains(icon.value(0)),
          QStringLiteral("a link badge leaves its link behind"));
    check(got.picture.pixelColor(62, 712) == QColor(Qt::white), QStringLiteral("but not its picture"));
    const auto marked = places(QStringLiteral("https://marked.example/%C3%BC"));
    check(marked.size() == 2 && marked[0].top() < marked[1].top() && std::abs(marked[1].width() - 90) < 1,
          QStringLiteral("a highlight with a link, line by line"));
    check(places(QStringLiteral("javascript")).isEmpty() && places(QStringLiteral("https://hidden")).isEmpty(),
          QStringLiteral("no scripts, no hidden links"));
}

/// A linked note is the comment of its highlight.
inline void testNotes()
{
    QTemporaryDir dir;
    auto doc = Document::createNew(QStringLiteral("Notes"));
    const bool saved = doc->saveBundle(dir.filePath(QStringLiteral("notes.snb")));
    MarkdownNote note;
    note.id = QStringLiteral("0b1c");
    note.title = QStringLiteral("Titel ü");
    note.content = QStringLiteral("First line\nsecond line");
    check(saved && note.saveToFile(doc->notesPath() + QStringLiteral("/0b1c.md")),
          QStringLiteral("a notebook with a note"));
    auto link = std::make_unique<LinkObject>();
    link->setRegionFromPageRects({QRectF(100, 100, 200, 20)});
    link->region.style = HighlightRegion::Style::Cover;
    link->region.color = QColor(255, 255, 0, 128);
    link->description = QStringLiteral("marked words");
    link->linkSlots[1].type = LinkSlot::Type::Markdown;
    link->linkSlots[1].markdownNoteId = note.id;
    link->linkSlots[2].type = LinkSlot::Type::Markdown;
    link->linkSlots[2].markdownNoteId = QStringLiteral("lost");
    doc->page(0)->addObject(std::move(link));
    const Exported out = exportNotebook(doc.get());
    const QString comment = out.ok ? out.pages[0].comments.value(0) : QString();
    check(comment == QStringLiteral("marked words\n\nTitel ü\nFirst line\nsecond line"),
          QStringLiteral("a linked note is in the comment"));
}

/// Colour emoji are pictures in a PDF, and sharp ones.
inline void testEmoji()
{
    auto doc = Document::createNew(QStringLiteral("Emoji"));
    Page* page = doc->page(0);
    page->backgroundType = Page::BackgroundType::None;
    auto box = textBox(QString::fromUtf8("Smile \xF0\x9F\x98\x80 and \xE2\x9D\xA4\xEF\xB8\x8F here"),
                       QPointF(100, 100), 300);
    box->fontSize = 40;
    box->backgroundColor = Qt::white;
    box->rotation = 10;
    box->reflowToWidth(420);
    page->addObject(std::move(box));
    const QImage canvas = drawn(page->size, [&](QPainter& p) { paintLikeCanvas(p, page); });
    const auto colored = [](const QImage& image) {
        int n = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                n += image.pixelColor(x, y).hsvSaturation() > 120;
            }
        }
        return n;
    };
    const Exported out = exportNotebook(doc.get());
    if (!check(out.ok, QStringLiteral("emoji: exported"))) {
        return;
    }
    const int there = colored(canvas);
    if (there == 0) {
        qDebug() << "SKIP: no colour emoji on this system";
        return;
    }
    keep(QStringLiteral("emoji"), canvas, out.pages[0].picture);
    const qreal off = difference(canvas, out.pages[0].picture);
    check(off < 3.0 && std::abs(colored(out.pages[0].picture) - there) < there / 5,
          QStringLiteral("emoji as on the canvas: %1 % different").arg(off, 0, 'f', 2));
    check(out.pages[0].text.contains(QStringLiteral("Smile")), QStringLiteral("the text around them is text"));
}

/// The options that change colours or leave the background out.
inline void testOptions()
{
    {
        // Notes of a dark page, made printable
        auto doc = Document::createNew(QStringLiteral("Dark"));
        Page* page = doc->page(0);
        page->backgroundType = Page::BackgroundType::None;
        page->backgroundColor = QColor(30, 30, 30);
        auto box = textBox(QStringLiteral("White on dark"), QPointF(100, 100), 300);
        box->fontColor = Qt::white;
        box->backgroundColor = QColor(40, 40, 40);
        page->addObject(std::move(box));
        PdfExportOptions options;
        options.darkenStrokes = true;
        const Exported out = exportNotebook(doc.get(), options);
        int dark = 0, light = 0;
        for (int y = 104; out.ok && y < 122; ++y) {
            for (int x = 104; x < 220; ++x) {
                const int l = out.pages[0].picture.pixelColor(x, y).lightness();
                dark += l < 90;
                light += l > 200;
            }
        }
        check(dark > 50 && light > dark, QStringLiteral("darker ink: a text box is dark on light"));
        const auto* original = static_cast<TextBoxObject*>(page->objects[0].get());
        check(original->fontColor == QColor(Qt::white), QStringLiteral("the notebook keeps its colours"));
    }
    {
        QTemporaryDir dir;
        const QString source = dir.filePath(QStringLiteral("source.pdf"));
        PdfTileTests::writeSyntheticPdf(source);
        auto doc = Document::createForPdf(QStringLiteral("Notes only"), source);
        doc->page(0)->addObject(textBox(QStringLiteral("mine"), QPointF(100, 100)));
        PdfExportOptions options;
        options.annotationsOnly = true;
        const Exported out = exportNotebook(doc.get(), options);
        check(out.ok && out.pages.size() == 2 && out.pages[0].text.contains(QStringLiteral("mine"))
                  && !out.pages[0].text.contains(QStringLiteral("quick brown")),
              QStringLiteral("notes only: the text box without the PDF"));
        check(out.ok && out.pages.size() == 2 && out.pages[1].text.trimmed().isEmpty(),
              QStringLiteral("notes only: a page without notes is empty too"));
    }
}

/// #393: with a decimal comma in the numbers, other programs show an empty page.
inline void testDecimalComma()
{
    auto doc = Document::createNew(QStringLiteral("Comma"));
    Page* page = doc->page(0);
    page->backgroundColor = QColor(20, 30, 40);
    page->vectorLayers[0]->addStroke(
        stroke(QPointF(50.5, 60.25), QPointF(300.75, 90.1), QColor(255, 255, 0, 128), 5.5));
    page->addObject(textBox(QStringLiteral("Text"), QPointF(100.3, 200.7)));
    auto image = std::make_unique<ImageObject>();
    QPixmap pixmap(20, 20);
    pixmap.fill(Qt::red);
    image->setPixmap(pixmap);
    image->position = QPointF(300.5, 300.5);
    image->rotation = 12.5;
    page->addObject(std::move(image));
    auto link = std::make_unique<LinkObject>();
    link->setRegionFromPageRects({QRectF(100.5, 400.5, 200.5, 20.5)});
    link->region.style = HighlightRegion::Style::DottedUnderline;
    link->region.color = QColor(255, 0, 0, 128);
    page->addObject(std::move(link));

    const Exported plain = exportNotebook(doc.get());
    const QByteArray before = std::setlocale(LC_NUMERIC, nullptr);
    bool comma = false;
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "en_DK.utf8", "en_DK.UTF-8",
                             "German_Germany.1252", "de-DE"}) {
        comma = std::setlocale(LC_NUMERIC, name) && *std::localeconv()->decimal_point == ',';
        if (comma) {
            break;
        }
    }
    const Exported german = exportNotebook(doc.get());
    std::setlocale(LC_NUMERIC, before.constData());
    if (!comma) {
        qDebug() << "SKIP: this system knows no language with a decimal comma";
        return;
    }
    check(plain.ok && german.ok && plain.pages[0].picture == german.pages[0].picture,
          QStringLiteral("the same page in a language with a decimal comma"));
}

/// Pages are in memory one at a time, and those that were there stay.
inline void testPagesLeaveMemory()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("many.snb"));
    {
        auto doc = Document::createNew(QStringLiteral("Many"));
        while (doc->pageCount() < 40) {
            doc->addPage();
        }
        for (int i = 0; i < 40; ++i) {
            doc->page(i)->addObject(textBox(QStringLiteral("Page number %1.").arg(i), QPointF(100, 100)));
        }
        if (!check(doc->saveBundle(path), QStringLiteral("many pages: saved"))) {
            return;
        }
    }
    auto doc = Document::loadBundle(path);
    if (!check(doc && doc->pageCount() == 40, QStringLiteral("many pages: opened"))) {
        return;
    }
    doc->page(3);
    doc->page(7)->addObject(textBox(QStringLiteral("new"), QPointF(100, 300)));
    doc->markPageDirty(7);
    const int before = int(doc->loadedPageIndices().size());

    // As batch export does it: not on the GUI thread
    Exported out;
    std::unique_ptr<QThread> thread(QThread::create([&]() { out = exportNotebook(doc.get()); }));
    thread->start();
    thread->wait();
    bool all = out.ok && out.pages.size() == 40;
    for (int i = 0; all && i < 40; ++i) {
        all = out.pages[i].text.contains(QStringLiteral("Page number %1.").arg(i));
    }
    check(all && out.pages[7].text.contains(QStringLiteral("new")), QStringLiteral("many pages: each has its text"));
    check(int(doc->loadedPageIndices().size()) == before && doc->isPageLoaded(3) && doc->isPageLoaded(7)
              && doc->isPageDirty(7),
          QStringLiteral("many pages: the same ones in memory as before"));
    check(out.file.size() < 150'000,
          QStringLiteral("many pages share their font: %1 KB").arg(out.file.size() / 1024));
}

/// What only a newer version can show is counted, unless it brings a picture.
inline void testUnknownObjects()
{
    auto doc = Document::createNew(QStringLiteral("Unknown"));
    Page* page = doc->page(0);
    for (int i = 0; i < 4; ++i) {
        auto object = std::make_unique<UnknownObject>(QStringLiteral("shape"));
        object->position = QPointF(50, 50 + i * 100);
        object->size = QSizeF(80, 80);
        object->visible = i != 3;
        if (i == 0) {
            QImage red(8, 8, QImage::Format_RGB32);
            red.fill(Qt::red);
            object->setPreview(red);
        }
        page->addObject(std::move(object));
    }
    const Exported out = exportNotebook(doc.get());
    if (!check(out.ok && out.pages.size() == 1, QStringLiteral("exported"))) {
        return;
    }
    const QImage& picture = out.pages[0].picture;
    const QColor red = picture.pixelColor(90, 90);
    check(red.red() > 250 && red.green() < 5 && red.blue() < 5, QStringLiteral("the one with a picture shows it"));
    check(picture.pixelColor(90, 190) == QColor(Qt::white) && picture.pixelColor(52, 190) == QColor(Qt::white),
          QStringLiteral("the frame is not exported"));
    check(out.leftOut == 2, QStringLiteral("two visible ones are reported (%1)").arg(out.leftOut));
}

/// Where @p words are in a PDF, as the corners of each: top left, top right, bottom left
inline QVector<std::array<QPointF, 3>> placesInPdf(const QByteArray& file, int page, const QString& words)
{
    QVector<std::array<QPointF, 3>> places;
    fz_context* ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    fz_register_document_handlers(ctx);
    fz_try(ctx) {
        fz_stream* stream = fz_open_memory(ctx, reinterpret_cast<const unsigned char*>(file.constData()), size_t(file.size()));
        fz_document* pdf = fz_open_document_with_stream(ctx, "application/pdf", stream);
        fz_quad found[64];
        const int count = fz_search_page_number(ctx, pdf, page, words.toUtf8().constData(), nullptr, found, 64);
        for (int i = 0; i < count; ++i) {
            const auto at = [](const fz_point& p) { return QPointF(p.x, p.y) / (72 / 96.0); };
            places.append({at(found[i].ul), at(found[i].ur), at(found[i].ll)});
        }
        fz_drop_document(ctx, pdf);
        fz_drop_stream(ctx, stream);
    }
    fz_catch(ctx) {
        places.clear();
    }
    fz_drop_context(ctx);
    return places;
}

inline InkLine writtenLine(const QStringList& words, const QPointF& at, double slope, const QStringList& strokes)
{
    InkLine line;
    line.at = at;
    line.slope = slope;
    line.top = -15;
    line.bottom = 15;
    line.strokes = strokes;
    for (qsizetype i = 0; i < words.size(); ++i) {
        InkWord word;
        word.text = words[i];
        word.from = double(i) * 100;
        word.to = word.from + 80;
        line.words.append(word);
    }
    return line;
}

/// What was read is invisible on the ink
inline void testHandwriting()
{
    auto doc = Document::createNew(QStringLiteral("Ink"));
    Page* page = doc->page(0);
    page->vectorLayers[0]->addStroke(stroke({100, 100}, {380, 100}, Qt::black, 3));
    page->vectorLayers[0]->addStroke(stroke({100, 300}, {380, 440}, Qt::black, 3));
    page->vectorLayers[0]->addStroke(stroke({100, 600}, {380, 600}, Qt::black, 3));
    const Exported plain = exportNotebook(doc.get());
    const auto id = [&](int i) { return QStringList{page->vectorLayers[0]->strokes()[i].id}; };
    const QString rare = QString::fromUcs4(U"\U00020BB7\u91ce\U0001F600", 3);
    page->inkText.lines = {
        writtenLine({QStringLiteral("level"), QStringLiteral("writing"), QStringLiteral("here")}, {100, 100}, 0, id(0)),
        writtenLine({QStringLiteral("slanted"), QStringLiteral("gr\u00fc\u00dfe"), QStringLiteral("\u624b\u5199"), QStringLiteral("\u6587\u5b57")}, {100, 300}, 0.5, id(1)),
        writtenLine({rare}, {100, 600}, 0, id(2)),
        writtenLine({QStringLiteral("erased")}, {100, 800}, 0, {QStringLiteral("gone")}),
    };
    const Exported out = exportNotebook(doc.get());
    if (!check(out.ok && out.pages.size() == 1, QStringLiteral("a page with handwriting is exported"))) {
        return;
    }
    check(out.pages[0].picture == plain.pages[0].picture, QStringLiteral("its text can't be seen"));
    const QString text = out.pages[0].text.simplified();
    check(text.contains(QStringLiteral("level writing here")) && text.contains(QStringLiteral("gr\u00fc\u00dfe \u624b\u5199\u6587\u5b57"))
              && text.contains(rare) && !text.contains(QStringLiteral("erased")),
          QStringLiteral("it can be copied: %1").arg(text));
    const auto level = placesInPdf(out.file, 0, QStringLiteral("writing"));
    const auto slanted = placesInPdf(out.file, 0, QStringLiteral("gr\u00fc\u00dfe"));
    const auto isNear = [](const QPointF& a, const QPointF& b) { return QLineF(a, b).length() < 1.5; };
    check(level.size() == 1 && isNear(level[0][0], {200, 85}) && isNear(level[0][1], {280, 85}) && isNear(level[0][2], {200, 115}),
          QStringLiteral("it is found on the ink"));
    const double k = 1 / std::sqrt(1.25);
    const QPointF along(k, k / 2), down(-k / 2, k);
    check(slanted.size() == 1 && isNear(slanted[0][0], QPointF(100, 300) + along * 100 - down * 15)
              && isNear(slanted[0][1], QPointF(100, 300) + along * 180 - down * 15)
              && isNear(slanted[0][2], QPointF(100, 300) + along * 100 + down * 15),
          QStringLiteral("as slanted as it is"));
    check(out.file.size() - plain.file.size() < 6000 && !plain.file.contains("InkText"),
          QStringLiteral("%1 bytes more, and nothing without handwriting").arg(out.file.size() - plain.file.size()));
    if (const QString dir = qEnvironmentVariable("SN_EXPORT_SHOTS"); !dir.isEmpty()) {
        QFile copy(dir + QStringLiteral("/handwriting.pdf"));
        copy.open(QIODevice::WriteOnly) && copy.write(out.file);
    }

    page->vectorLayers[0]->visible = false;
    check(!exportNotebook(doc.get()).pages[0].text.contains(QStringLiteral("level")), QStringLiteral("not that of a hidden layer"));
}

inline bool runAllTests()
{
    qDebug() << "";
    qDebug() << "=== Objects in the exported PDF ===";
    failures() = 0;
    testEveryKind();
    testUnknownObjects();
    testHandwriting();
    testOrderAndLayers();
    testOddPdfPages();
    testTextAndLinks();
    testNotes();
    testEmoji();
    testOptions();
    testDecimalComma();
    testPagesLeaveMemory();
    return failures() == 0;
}

} // namespace ObjectExportTests

#endif // SPEEDYNOTE_MUPDF_EXPORT
