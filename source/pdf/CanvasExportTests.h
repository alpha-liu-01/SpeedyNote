#pragma once

// ============================================================================
// CanvasExportTests - edgeless canvases as PDF
// ============================================================================
// Part of --test-pdfexporter. The pages of the PDF are compared with what the
// canvas would draw there, and the links, names and bookmarks with the sheets.
// ============================================================================

#include "CanvasSheets.h"
#include "ObjectExportTests.h"

#ifdef SPEEDYNOTE_MUPDF_EXPORT

#include "PdfStreams.h"
#include "../core/PageBackground.h"
#include "../viewport/tools/StrokeTiles.h"

#include <QElapsedTimer>
#include <QRandomGenerator>

namespace CanvasExportTests {

using ObjectExportTests::check;
using ObjectExportTests::difference;
using ObjectExportTests::keep;
using ObjectExportTests::stroke;
using ObjectExportTests::textBox;
using Sheets = CanvasSheets;

constexpr qreal kTile = Document::EDGELESS_TILE_SIZE;

// ----- The layout alone -----------------------------------------------------

inline void testNames()
{
    check(Sheets::nameOf(0, 0) == QStringLiteral("A1") && Sheets::nameOf(1, 0) == QStringLiteral("B1")
              && Sheets::nameOf(0, 1) == QStringLiteral("A2") && Sheets::nameOf(25, 9) == QStringLiteral("Z10")
              && Sheets::nameOf(26, 0) == QStringLiteral("AA1") && Sheets::nameOf(27, 0) == QStringLiteral("AB1")
              && Sheets::nameOf(701, 0) == QStringLiteral("ZZ1") && Sheets::nameOf(702, 0) == QStringLiteral("AAA1"),
          QStringLiteral("names of sheets"));
}

/// Random things, and everything the layout says about them looked up the slow way.
inline void testLayout()
{
    QRandomGenerator random(7);
    int wrong = 0, sheetsSeen = 0, cases = 0;
    for (int round = 0; round < 60; ++round) {
        const qreal extent = std::array<qreal, 4>{500, 5000, 30000, 80000}[size_t(round % 4)];
        const auto at = [&]() { return QPointF((random.generateDouble() - 0.5) * extent,
                                               (random.generateDouble() - 0.5) * extent); };
        Sheets sheets;
        QVector<QRectF> things;
        for (int i = 0; i < 1 + round % 12; ++i) {
            const bool large = random.bounded(8) == 0;
            const QSizeF size(random.bounded(large ? 12000 : 300), random.bounded(large ? 9000 : 300));
            things.append(QRectF(at(), size));
            sheets.add(things.last());
        }
        const std::optional<Sheets::Size> size = round % 3 == 0
            ? std::nullopt : std::optional(Sheets::kSizes[size_t(random.bounded(5))]);
        if (!sheets.arrange(size)) {
            ++wrong;
            continue;
        }
        ++cases;
        const auto& all = sheets.sheets();
        sheetsSeen += int(all.size());
        wrong += !size && all.size() > Sheets::kGoodCount && sheets.size() != Sheets::Size::A0;
        QSet<QString> names;
        for (int i = 0; i < all.size(); ++i) {
            const auto& s = all[i];
            names.insert(s.name());
            // The paper is the area and a margin around it
            wrong += std::abs(s.area.width() + 2 * sheets.margin() - sheets.paper().width()) > 0.01;
            wrong += std::abs(s.area.height() + 2 * sheets.margin() - sheets.paper().height()) > 0.01;
            // Something is on it, give or take a cell
            const QRectF around = s.ownArea.adjusted(-32, -32, 32, 32);
            wrong += std::none_of(things.begin(), things.end(), [&](const QRectF& r) {
                return around.intersects(r.adjusted(0, 0, 0.01, 0.01)); });
            // Row by row, and each neighbour is the nearest there is
            wrong += i > 0 && std::pair(all[i - 1].row, all[i - 1].column) >= std::pair(s.row, s.column);
            std::array<int, 4> next{-1, -1, -1, -1};
            for (int j = 0; j < all.size(); ++j) {
                const int right = all[j].column - s.column, down = all[j].row - s.row;
                const auto nearer = [&](Sheets::Side side, int distance) {
                    if (distance <= 0) return;
                    const int old = next[side];
                    const int far = old < 0 ? INT_MAX : std::abs(all[old].column - s.column)
                                                          + std::abs(all[old].row - s.row);
                    if (distance < far) next[side] = j;
                };
                if (down == 0) { nearer(Sheets::Right, right); nearer(Sheets::Left, -right); }
                if (right == 0) { nearer(Sheets::Down, down); nearer(Sheets::Up, -down); }
            }
            wrong += next != s.next;
        }
        wrong += names.size() != all.size();
        // Nothing is on no sheet
        for (const QRectF& r : std::as_const(things)) {
            for (const QPointF& corner : {r.topLeft(), r.center(), r.bottomRight()}) {
                wrong += std::none_of(all.begin(), all.end(), [&](const auto& s) {
                    return s.ownArea.adjusted(-0.01, -0.01, 0.01, 0.01).contains(corner); });
            }
        }
        for (int i = 0; i < 20; ++i) {
            const QRectF r(at(), QSizeF(random.bounded(3000), random.bounded(3000)));
            QVector<int> found = sheets.showing(r), wanted;
            std::sort(found.begin(), found.end());
            for (int j = 0; j < all.size(); ++j) {
                const QRectF& a = all[j].area;
                if (a.left() <= r.right() && r.left() <= a.right() && a.top() <= r.bottom()
                    && r.top() <= a.bottom()) {
                    wanted.append(j);
                }
            }
            wrong += found != wanted;
        }
    }
    check(wrong == 0 && cases == 60, QStringLiteral("layouts: %1 with %2 sheets, %3 wrong")
                                         .arg(cases).arg(sheetsSeen).arg(wrong));
}

inline void testLayoutExtremes()
{
    {
        Sheets s;
        check(!s.arrange(std::nullopt) && s.isEmpty() && s.sheets().isEmpty(), QStringLiteral("no sheets for nothing"));
        s.add(QRectF(5, 5, 0, 0));
        check(s.arrange(std::nullopt) && s.sheets().size() == 1 && s.size() == Sheets::Size::A4,
              QStringLiteral("a point is on one sheet"));
    }
    {
        // A diagonal line isn't on the sheets beside it
        Sheets s;
        VectorStroke line = stroke(QPointF(0, 0), QPointF(12000, 12000), Qt::black, 3);
        line.points = {line.points.first(), line.points.last()};
        s.add(line, QPointF(0, 0));
        s.arrange(Sheets::Size::A4);
        const qsizetype thin = s.sheets().size();
        Sheets full;
        full.add(QRectF(0, 0, 12000, 12000));
        full.arrange(Sheets::Size::A4);
        check(thin >= 12 && thin <= 45 && full.sheets().size() > 150,
              QStringLiteral("a diagonal line is on %1 of %2 sheets").arg(thin).arg(full.sheets().size()));
    }
    {
        // Two spots a very long way from each other
        Sheets s;
        s.add(QRectF(-900'000'000, 0, 50, 50));
        s.add(QRectF(900'000'000, 40, 50, 50));
        const bool ok = s.arrange(std::nullopt);
        check(ok && s.sheets().size() == 2 && s.sheets()[0].next[Sheets::Right] == 1
                  && s.sheets()[1].next[Sheets::Left] == 0,
              QStringLiteral("far apart: two sheets that lead to each other"));
        QElapsedTimer timer;
        timer.start();
        s.add(QRectF(-900'000'000, -900'000'000, 1'800'000'000, 1'800'000'000));
        check(!s.arrange(std::nullopt) && !s.arrange(Sheets::Size::A4) && timer.elapsed() < 1000,
              QStringLiteral("an object of that size: too many sheets, said at once"));
        s.add(QRectF(qQNaN(), 0, 10, 10));
        s.add(QRectF(0, 0, qInf(), 10));
        check(s.bounds().width() < 2e9, QStringLiteral("what is nowhere is left out"));
    }
    {
        // The smallest paper that gives no more than a hundred
        for (const auto& [tiles, wanted] : {std::pair(5, Sheets::Size::A4), {9, Sheets::Size::A3}, {60, Sheets::Size::A0}}) {
            Sheets s;
            s.add(QRectF(0, 0, tiles * kTile, tiles * kTile));
            s.arrange(std::nullopt);
            check(s.size() == wanted && (s.sheets().size() <= 100 || wanted == Sheets::Size::A0),
                  QStringLiteral("%1 x %1 tiles: A%2, %3 sheets").arg(tiles).arg(4 - int(s.size())).arg(s.sheets().size()));
        }
        // On its side if that is less
        Sheets wide;
        wide.add(QRectF(0, 0, 900, 500));
        wide.arrange(std::nullopt);
        check(wide.sheets().size() == 1 && wide.paper().width() > wide.paper().height(),
              QStringLiteral("a wide drawing: paper on its side"));
    }
}

// ----- PDFs -----------------------------------------------------------------

inline std::unique_ptr<Document> newCanvas(const QString& name)
{
    auto doc = Document::createNew(name, Document::Mode::Edgeless);
    doc->defaultBackgroundType = Page::BackgroundType::None;
    return doc;
}

/// As the pen does it: cut at the borders of tiles.
inline void addStroke(Document* doc, const VectorStroke& whole, int layer = 0)
{
    StrokeTiles::addToEdgelessTiles(doc, whole, layer);
}

inline void addObject(Document* doc, std::unique_ptr<InsertedObject> object, const QPointF& at, int affinity = -1)
{
    const auto coord = doc->tileCoordForPoint(at);
    object->position = at - QPointF(coord.first * kTile, coord.second * kTile);
    object->setLayerAffinity(affinity);
    doc->getOrCreateTile(coord.first, coord.second)->addObject(std::move(object));
    doc->markTileDirty(coord);
}

/// What the canvas draws in @p area, @p size pixels large.
inline QImage canvasPicture(Document* doc, const QRectF& area, const QSize& size)
{
    constexpr int over = 3;
    QImage big(size * over, QImage::Format_RGB32);
    big.fill(Qt::white);
    QPainter p(&big);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.scale(big.width() / area.width(), big.height() / area.height());
    p.translate(-area.topLeft());
    auto tiles = doc->allKnownTileCoords();
    std::sort(tiles.begin(), tiles.end(), Document::inDrawingOrder);
    p.fillRect(area, doc->defaultBackgroundColor);
    const auto each = [&](const std::function<void(const Page*)>& draw) {
        for (const auto& tile : tiles) {
            p.save();
            p.translate(tile.first * kTile, tile.second * kTile);
            draw(doc->getTile(tile.first, tile.second));
            p.restore();
        }
    };
    each([&](const Page* tile) {
        PageBackground::paintPaper(p, QRectF(0, 0, kTile, kTile), tile->backgroundColor,
                                   PageBackground::Style::of(*tile), 0.67);
    });
    const auto& layers = doc->edgelessLayers();
    const auto objects = [&](int affinity) {
        const bool shown = size_t(affinity + 1) >= layers.size() || layers[size_t(affinity + 1)].visible;
        each([&](const Page* tile) { tile->renderObjectsWithAffinity(p, 1.0, affinity, shown); });
    };
    objects(-1);
    for (int i = 0; i < int(layers.size()); ++i) {
        each([&](const Page* tile) {
            if (layers[size_t(i)].visible && i < tile->layerCount()) {
                tile->vectorLayers[size_t(i)]->render(p);
            }
        });
        objects(i);
    }
    p.end();
    return big.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
}

/// An exported canvas, opened with MuPDF.
class Pdf {
public:
    struct Jump { QRectF from; int page; };  ///< In points, y downwards

    explicit Pdf(Document* doc, PdfExportOptions options = {})
    {
        options.outputPath = m_dir.filePath(QStringLiteral("canvas.pdf"));
        MuPdfExporter exporter;
        exporter.setDocument(doc);
        result = exporter.exportPdf(options);
        if (!result.success) {
            return;
        }
        QFile file(options.outputPath);
        if (file.open(QIODevice::ReadOnly)) {
            bytes = file.readAll();
        }
        leftovers = QDir(m_dir.path()).entryList(QDir::Files | QDir::Hidden).size() - 1;
        m_ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
        fz_register_document_handlers(m_ctx);
        fz_try(m_ctx) {
            m_pdf = pdf_open_document(m_ctx, options.outputPath.toUtf8().constData());
            pages = pdf_count_pages(m_ctx, m_pdf);
            repaired = pdf_was_repaired(m_ctx, m_pdf);
        }
        fz_catch(m_ctx) {
            qDebug() << "the PDF can't be read:" << fz_caught_message(m_ctx);
        }
    }
    ~Pdf()
    {
        pdf_drop_document(m_ctx, m_pdf);
        fz_drop_context(m_ctx);
    }
    Q_DISABLE_COPY_MOVE(Pdf)

    template <typename F>
    void with(int number, F&& use)
    {
        fz_page* page = fz_load_page(m_ctx, &m_pdf->super, number);
        use(m_ctx, page);
        fz_drop_page(m_ctx, page);
    }
    QSizeF size(int number)
    {
        QSizeF out;
        with(number, [&](fz_context* ctx, fz_page* page) {
            const fz_rect r = fz_bound_page(ctx, page);
            out = QSizeF(r.x1 - r.x0, r.y1 - r.y0);
        });
        return out;
    }
    /// @param scale Pixels per point
    QImage picture(int number, qreal scale)
    {
        constexpr int over = 3;
        const float s = float(scale * over);
        fz_pixmap* pix = fz_new_pixmap_from_page_number(m_ctx, &m_pdf->super, number, fz_scale(s, s),
                                                        fz_device_rgb(m_ctx), 0);
        const QImage big(fz_pixmap_samples(m_ctx, pix), fz_pixmap_width(m_ctx, pix),
                         fz_pixmap_height(m_ctx, pix), fz_pixmap_stride(m_ctx, pix), QImage::Format_RGB888);
        const QImage out = big.scaled((size(number) * scale).toSize(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                               .convertToFormat(QImage::Format_RGB32);
        fz_drop_pixmap(m_ctx, pix);
        return out;
    }
    QString label(int number)
    {
        QString out;
        with(number, [&](fz_context* ctx, fz_page* page) {
            char text[64] = {0};
            out = QString::fromUtf8(fz_page_label(ctx, page, text, sizeof(text)));
        });
        return out;
    }
    QVector<Jump> jumps(int number, QStringList* web = nullptr)
    {
        QVector<Jump> out;
        with(number, [&](fz_context* ctx, fz_page* page) {
            fz_link* links = fz_load_links(ctx, page);
            for (const fz_link* l = links; l; l = l->next) {
                if (fz_is_external_link(ctx, l->uri)) {
                    if (web) web->append(QString::fromUtf8(l->uri));
                    continue;
                }
                const fz_location at = fz_resolve_link(ctx, &m_pdf->super, l->uri, nullptr, nullptr);
                out.append({QRectF(QPointF(l->rect.x0, l->rect.y0), QPointF(l->rect.x1, l->rect.y1)), at.page});
            }
            fz_drop_link(ctx, links);
        });
        return out;
    }
    QString text(int number)
    {
        fz_buffer* buffer = fz_new_buffer_from_page_number(m_ctx, &m_pdf->super, number, nullptr);
        const QString out = QString::fromUtf8(fz_string_from_buffer(m_ctx, buffer));
        fz_drop_buffer(m_ctx, buffer);
        return out;
    }
    QStringList bookmarks()
    {
        QStringList out;
        fz_outline* outline = fz_load_outline(m_ctx, &m_pdf->super);
        for (const fz_outline* o = outline; o; o = o->next) {
            out += QStringLiteral("%1>%2").arg(QString::fromUtf8(o->title)).arg(o->page.page);
        }
        fz_drop_outline(m_ctx, outline);
        return out;
    }
    int highlights(int number)
    {
        int count = 0;
        with(number, [&](fz_context* ctx, fz_page* page) {
            for (pdf_annot* a = pdf_first_annot(ctx, pdf_page_from_fz_page(ctx, page)); a; a = pdf_next_annot(ctx, a)) {
                ++count;
            }
        });
        return count;
    }

    PdfExportResult result;
    QByteArray bytes;
    int pages = 0;
    bool repaired = false;
    qsizetype leftovers = 0;  ///< Files other than the PDF

private:
    QTemporaryDir m_dir;
    fz_context* m_ctx = nullptr;
    pdf_document* m_pdf = nullptr;
};

/// Ink, pictures and text over the borders of tiles, on three layers of which
/// one is hidden, below and above each other.
inline std::unique_ptr<Document> mixedCanvas()
{
    auto doc = newCanvas(QStringLiteral("Mixed"));
    doc->addEdgelessLayer(QStringLiteral("two"));
    doc->addEdgelessLayer(QStringLiteral("hidden"));
    doc->addEdgelessLayer(QStringLiteral("four"));
    for (int i = 0; i < 4; ++i) {
        const qreal y = -900 + i * 450;
        addStroke(doc.get(), stroke(QPointF(-1300, y), QPointF(1500, y + 300), QColor(Qt::red).darker(100 + 20 * i), 24), i);
        addStroke(doc.get(), stroke(QPointF(-600 + 350 * i, -1100), QPointF(-300 + 350 * i, 1300), QColor(0, 90, 40 * i), 14), i);
    }
    QImage picture(60, 40, QImage::Format_RGB32);
    picture.fill(QColor(40, 90, 200));
    const auto image = [&](qreal width, qreal height, qreal turned) {
        auto o = std::make_unique<ImageObject>();
        o->setPixmap(QPixmap::fromImage(picture));
        o->size = QSizeF(width, height);
        o->rotation = turned;
        return o;
    };
    addObject(doc.get(), image(1500, 200, 0), QPointF(-1100, -620), -1);
    addObject(doc.get(), image(300, 500, 30), QPointF(850, 700), 0);
    addObject(doc.get(), image(400, 400, 0), QPointF(-900, 300), 1);  // tied to the hidden layer
    addObject(doc.get(), textBox(QStringLiteral("Over the border"), QPointF(), 300), QPointF(-150, -30), 2);
    addObject(doc.get(), textBox(QStringLiteral("Below the ink"), QPointF(), 300), QPointF(200, -300), -1);
    doc->setEdgelessLayerVisible(2, false);
    // A tile that was made when the paper was another one, and its neighbour
    doc->getOrCreateTile(1, 0)->backgroundColor = QColor(255, 240, 200);
    doc->getOrCreateTile(1, 1)->backgroundColor = QColor(255, 240, 200);
    return doc;
}

inline void testOnePage()
{
    auto doc = mixedCanvas();
    Pdf pdf(doc.get());
    if (!check(pdf.result.success && pdf.pages == 1 && !pdf.repaired && pdf.result.pagesExported == 1
                   && pdf.result.note().isEmpty(), QStringLiteral("a canvas of 4 x 4 tiles is one page"))) {
        return;
    }
    const QSizeF size = pdf.size(0) / 0.75;
    check(size.width() > 2800 && size.width() < 3100 && size.height() > 2400 && size.height() < 2700,
          QStringLiteral("as large as what is on it: %1 x %2").arg(size.width()).arg(size.height()));
    // Where it starts follows from the ink: found by its margin
    Sheets bounds;
    for (const auto& c : doc->allKnownTileCoords()) {
        const Page* tile = doc->getTile(c.first, c.second);
        const QPointF origin(c.first * kTile, c.second * kTile);
        for (int i = 0; i < tile->layerCount(); ++i) {
            for (const VectorStroke& s : tile->vectorLayers[size_t(i)]->strokes()) {
                if (doc->edgelessLayers()[size_t(i)].visible) bounds.add(s, origin);
            }
        }
        for (const auto& o : tile->objects) {
            if (o->getLayerAffinity() != 1) bounds.add(o->coveredRect().translated(origin));
        }
    }
    const QRectF area = bounds.bounds();
    const QImage got = pdf.picture(0, 0.5);
    const QImage wanted = canvasPicture(doc.get(), area, got.size());
    keep(QStringLiteral("canvas one page"), wanted, got);
    const qreal off = difference(wanted, got);
    check(off < 0.6, QStringLiteral("one page: %1 % different from the canvas").arg(off, 0, 'f', 2));
    check(pdf.text(0).contains(QStringLiteral("Over the border")) && pdf.text(0).contains(QStringLiteral("Below the ink")),
          QStringLiteral("one page: its text is text"));
    check(pdf.leftovers == 0 && pdf.bookmarks().isEmpty(), QStringLiteral("one page: no bookmarks, no files left"));
}

inline void testSheets()
{
    auto doc = mixedCanvas();
    // And something far to the right, with nothing in between
    addStroke(doc.get(), stroke(QPointF(6000, 100), QPointF(6200, 200), Qt::black, 8));
    PdfExportOptions options;
    options.canvasLayout = PdfExportOptions::CanvasLayout::Sheets;
    options.sheetSize = 4;
    Pdf pdf(doc.get(), options);
    if (!check(pdf.result.success && pdf.pages > 8 && !pdf.repaired && pdf.result.pagesExported == pdf.pages,
               QStringLiteral("sheets: %1 pages").arg(pdf.pages))) {
        return;
    }
    // The same layout, from the names
    QHash<QString, int> pageOf;
    QStringList bookmarks;
    for (int i = 0; i < pdf.pages; ++i) {
        pageOf[pdf.label(i)] = i;
        bookmarks += QStringLiteral("%1>%2").arg(pdf.label(i)).arg(i);
    }
    check(pdf.label(0) == QStringLiteral("Overview") && pageOf.size() == pdf.pages,
          QStringLiteral("each page has a name of its own"));
    check(pdf.bookmarks() == bookmarks, QStringLiteral("the same names as bookmarks"));

    // The overview leads to every sheet, and what it shows is the canvas
    const auto toSheets = pdf.jumps(0);
    QSet<int> reached;
    for (const auto& jump : toSheets) {
        reached.insert(jump.page);
    }
    check(toSheets.size() == pdf.pages - 1 && reached.size() == pdf.pages - 1 && !reached.contains(0),
          QStringLiteral("the overview leads to every sheet"));

    const QSizeF paper = pdf.size(1);
    const qreal margin = CanvasSheets::marginOf(paper);
    const QSizeF step = QSizeF(paper.width() - 3 * margin, paper.height() - 3 * margin) / 0.75;
    static const QRegularExpression parts(QStringLiteral("^([A-Z]+)(\\d+)$"));
    const auto place = [&](int page) {
        const auto m = parts.match(pdf.label(page));
        return QPoint(m.captured(1).at(0).unicode() - 'A', m.captured(2).toInt() - 1);
    };
    // Where on the canvas the first sheet starts: from the overview, whose
    // rectangles are the sheets, and the stroke that is alone at 6000, 100.
    int alone = 0;
    for (int i = 1; i < pdf.pages; ++i) {
        alone = place(i).x() > place(alone ? alone : 1).x() ? i : alone;
    }
    const auto jumpsOfAlone = pdf.jumps(alone);
    check(jumpsOfAlone.size() == 2 && place(alone).x() - place(jumpsOfAlone.last().page).x() > 2,
          QStringLiteral("over a gap: %1 leads to %2 and to the overview")
              .arg(pdf.label(alone), jumpsOfAlone.isEmpty() ? QString() : pdf.label(jumpsOfAlone.last().page)));

    // Arrows lead to the neighbour on that side, and the other way back
    int wrong = 0, arrows = 0;
    for (int i = 1; i < pdf.pages; ++i) {
        for (const auto& jump : pdf.jumps(i)) {
            if (jump.page == 0) {
                wrong += !(jump.from.top() < 1 && jump.from.left() < 1);
                continue;
            }
            ++arrows;
            const QPoint way = place(jump.page) - place(i);
            const QPointF at = jump.from.center() - QPointF(paper.width(), paper.height()) / 2;
            const bool across = std::abs(at.x()) > std::abs(at.y()) * paper.width() / paper.height();
            wrong += across ? !(way.y() == 0 && way.x() * at.x() > 0) : !(way.x() == 0 && way.y() * at.y() > 0);
            const auto back = pdf.jumps(jump.page);
            wrong += std::none_of(back.begin(), back.end(), [&](const Pdf::Jump& b) { return b.page == i; });
        }
    }
    check(wrong == 0 && arrows > pdf.pages, QStringLiteral("%1 arrows, %2 wrong").arg(arrows).arg(wrong));

    // What the sheets show. Their layout is computed as the exporter does it.
    Sheets layout;
    for (const auto& c : doc->allKnownTileCoords()) {
        const Page* tile = doc->getTile(c.first, c.second);
        const QPointF origin(c.first * kTile, c.second * kTile);
        for (int i = 0; i < tile->layerCount(); ++i) {
            for (const VectorStroke& s : tile->vectorLayers[size_t(i)]->strokes()) {
                if (doc->edgelessLayers()[size_t(i)].visible) layout.add(s, origin);
            }
        }
        for (const auto& o : tile->objects) {
            if (o->getLayerAffinity() != 1) layout.add(o->coveredRect().translated(origin));
        }
    }
    layout.arrange(Sheets::Size::A4);
    if (!check(layout.sheets().size() == pdf.pages - 1 && std::abs(layout.sheets()[0].ownArea.width() - step.width()) < 0.1,
               QStringLiteral("as many sheets as computed"))) {
        return;
    }
    qreal worst = 0;
    for (int i = 0; i < layout.sheets().size(); ++i) {
        const auto& sheet = layout.sheets()[i];
        wrong += sheet.name() != pdf.label(i + 1);
        const QImage page = pdf.picture(i + 1, 1.0);
        const QRect inside = QRectF(margin, margin, paper.width() - 2 * margin, paper.height() - 2 * margin).toAlignedRect();
        const QRectF shown(sheet.area.topLeft() + QPointF(inside.left() - margin, inside.top() - margin) / 0.75,
                           QSizeF(inside.size()) / 0.75);
        const QImage got = page.copy(inside);
        const QImage wanted = canvasPicture(doc.get(), shown, got.size());
        const qreal off = difference(wanted, got, got.rect().adjusted(3, 3, -3, -3));
        worst = qMax(worst, off);
        keep(QStringLiteral("canvas sheet ") + sheet.name().toLower(), wanted, got);
    }
    check(wrong == 0 && worst < 1.5, QStringLiteral("sheets: at most %1 % different from the canvas").arg(worst, 0, 'f', 2));
    keep(QStringLiteral("canvas overview"), pdf.picture(0, 1.5), pdf.picture(2, 1.5));

    // Each tile is in the file once, however many sheets show it
    PdfExportOptions one;
    one.canvasLayout = PdfExportOptions::CanvasLayout::OnePage;
    Pdf single(doc.get(), one);
    const auto forms = [](const Pdf& p) { return p.bytes.count("/Subtype/Form"); };
    check(forms(pdf) == forms(single) && forms(pdf) > 10,
          QStringLiteral("each tile is stored once (%1 forms)").arg(forms(pdf)));

    // One sheet alone needs no overview
    auto small = newCanvas(QStringLiteral("Small"));
    addStroke(small.get(), stroke(QPointF(100, 100), QPointF(300, 300), Qt::black, 5));
    Pdf only(small.get(), options);
    check(only.pages == 1 && only.label(0) == QStringLiteral("A1") && only.jumps(0).isEmpty() && only.bookmarks().isEmpty(),
          QStringLiteral("a single sheet: no overview"));
}

inline void testSizes()
{
    // 200 inches are the limit for one page
    const auto across = [](qreal length) {
        auto doc = newCanvas(QStringLiteral("Long"));
        addStroke(doc.get(), stroke(QPointF(0, 0), QPointF(length, 0), Qt::black, 4));
        return doc;
    };
    auto fits = across(19000), larger = across(19400), twice = across(38600);
    Pdf a(fits.get()), b(larger.get());
    PdfExportOptions one;
    one.canvasLayout = PdfExportOptions::CanvasLayout::OnePage;
    Pdf c(twice.get(), one);
    check(a.pages == 1 && a.result.note().isEmpty() && a.size(0).width() <= 14400 && a.size(0).width() > 14250,
          QStringLiteral("just fits: one page of %1 points").arg(a.pages == 1 ? a.size(0).width() : 0));
    check(b.pages > 2 && b.label(0) == QStringLiteral("Overview"), QStringLiteral("a little larger: %1 pages").arg(b.pages));
    check(c.pages == 1 && std::abs(c.size(0).width() - 14400) < 1 && c.result.canvasPercent == 49
              && c.result.note().contains(QString::number(c.result.canvasPercent)),
          QStringLiteral("one page by choice: made smaller, and said so (%1)").arg(c.result.note()));

    auto empty = newCanvas(QStringLiteral("Empty"));
    empty->defaultBackgroundType = Page::BackgroundType::Grid;
    Pdf d(empty.get());
    PdfExportOptions sheets;
    sheets.canvasLayout = PdfExportOptions::CanvasLayout::Sheets;
    Pdf e(empty.get(), sheets);
    check(d.result.success && d.pages == 1 && e.result.success && e.pages == 1, QStringLiteral("an empty canvas is an empty page"));
    check(difference(QImage(QSize(768, 768), QImage::Format_RGB32), d.picture(0, 1.0)) > 0
              && d.picture(0, 2.0).pixelColor(8, 8) == QColor(Qt::white), QStringLiteral("with its lines"));
}

/// Lines of the paper in every tile and where there is none, also seen small.
inline void testPaper()
{
    auto doc = newCanvas(QStringLiteral("Paper"));
    doc->defaultBackgroundType = Page::BackgroundType::Grid;
    doc->defaultBackgroundColor = QColor(250, 245, 230);
    doc->defaultGridColor = QColor(120, 120, 200);
    addStroke(doc.get(), stroke(QPointF(50, 50), QPointF(3300, 1500), Qt::black, 10));
    addStroke(doc.get(), stroke(QPointF(-30, -30), QPointF(900, 300), Qt::black, 10));
    Pdf pdf(doc.get());
    const QImage got = pdf.picture(0, 1.0);
    // Next to each other the tiles have no line between them, and each has its grid
    Sheets area;
    area.add(QRectF(QPointF(-35, -35), QPointF(3305, 1505)));
    const QImage wanted = canvasPicture(doc.get(), QRectF(area.bounds().topLeft(), pdf.size(0) / 0.75), got.size());
    int background = 0, lines = 0;
    for (int x = 0; x < got.width(); ++x) {
        const QRgb pixel = got.pixel(x, got.height() - 10);
        background += pixel == QColor(250, 245, 230).rgb();
        lines += qBlue(pixel) < 225;
    }
    keep(QStringLiteral("canvas paper"), wanted, got);
    check(background > got.width() * 0.8 && lines > got.width() / 40, QStringLiteral("paper and its lines, also without a tile"));

    PdfExportOptions options;
    options.annotationsOnly = true;
    Pdf bare(doc.get(), options);
    const QImage plain = bare.picture(0, 0.5);
    check(plain.pixelColor(plain.width() - 5, 5) == QColor(Qt::white) && bare.bytes.count("/Subtype/Form") == pdf.bytes.count("/Subtype/Form") - 1,
          QStringLiteral("only the ink, if wanted"));
}

inline void testMarks()
{
    auto doc = newCanvas(QStringLiteral("Marks"));
    addStroke(doc.get(), stroke(QPointF(0, 0), QPointF(2500, 40), Qt::black, 4));
    const auto mark = [&](const QPointF& at, const QString& url, qreal width) {
        auto link = std::make_unique<LinkObject>();
        link->position = QPointF(0, 0);
        link->size = QSizeF(width, 20);
        link->region.rects = {QRectF(0, 0, width, 20)};
        link->region.style = HighlightRegion::Style::Cover;
        link->region.color = QColor(255, 220, 0, 128);
        link->description = QStringLiteral("a mark");
        link->linkSlots[0].type = LinkSlot::Type::Url;
        link->linkSlots[0].url = url;
        addObject(doc.get(), std::move(link), at);
    };
    mark(QPointF(100, 300), QStringLiteral("https://example.com/one"), 200);
    mark(QPointF(500, 400), QStringLiteral("https://example.com/wide"), 1600);  // on more than one sheet
    addObject(doc.get(), textBox(QStringLiteral("see https://example.com/text here"), QPointF(), 400), QPointF(1500, 200));
    Pdf page(doc.get());
    QStringList web;
    page.jumps(0, &web);
    check(web.size() >= 3 && page.highlights(0) >= 2, QStringLiteral("one page: links %1").arg(web.join(QLatin1Char(' '))));

    PdfExportOptions options;
    options.canvasLayout = PdfExportOptions::CanvasLayout::Sheets;
    options.sheetSize = 4;
    Pdf sheets(doc.get(), options);
    int one = 0, wide = 0, text = 0;
    for (int i = 1; i < sheets.pages; ++i) {
        web.clear();
        sheets.jumps(i, &web);
        one += web.contains(QStringLiteral("https://example.com/one"));
        wide += web.contains(QStringLiteral("https://example.com/wide"));
        text += web.contains(QStringLiteral("https://example.com/text"));
    }
    web.clear();
    sheets.jumps(0, &web);
    check(one >= 1 && one <= 2 && wide >= 3 && text >= 1, QStringLiteral("sheets: on %1, %2 and %3 of %4").arg(one).arg(wide).arg(text).arg(sheets.pages - 1));
    check(web.isEmpty() && sheets.highlights(0) >= 2, QStringLiteral("the overview has the marks, but no links to the web"));
}

/// One tile at a time, in another thread, from a file; and what is in memory stays.
/// What was read, on one page and on sheets. A line may go over several tiles and sheets.
inline void testHandwriting()
{
    auto doc = newCanvas(QStringLiteral("Ink"));
    const auto write = [&](const QPointF& from, const QPointF& to, const QStringList& words) {
        const VectorStroke whole = stroke(from, to, Qt::black, 3);
        addStroke(doc.get(), whole);
        const auto coord = doc->tileCoordForPoint(from);
        Page* tile = doc->getTile(coord.first, coord.second);
        tile->inkText.lines.append(ObjectExportTests::writtenLine(words, from - QPointF(coord.first * kTile, coord.second * kTile), 0,
                                                                  {tile->vectorLayers[0]->strokes().last().id}));
    };
    write({-1900, -600}, {-1700, -600}, {QStringLiteral("first")});
    write({900, 100}, {1260, 100}, {QStringLiteral("over"), QStringLiteral("the"), QStringLiteral("border"), QStringLiteral("there")});
    write({4000, 3000}, {4200, 3000}, {QStringLiteral("last"), QStringLiteral("words")});
    PdfExportOptions options;
    options.canvasLayout = PdfExportOptions::CanvasLayout::OnePage;
    {
        Pdf one(doc.get(), options);
        const QString text = one.pages == 1 ? one.text(0).simplified() : QString();
        check(text.contains(QStringLiteral("over the border there")) && text.contains(QStringLiteral("first")) && text.contains(QStringLiteral("last words")),
              QStringLiteral("handwriting on one page: %1").arg(text));
        const auto at = ObjectExportTests::placesInPdf(one.bytes, 0, QStringLiteral("last"));
        const auto from = ObjectExportTests::placesInPdf(one.bytes, 0, QStringLiteral("first"));
        check(at.size() == 1 && from.size() == 1 && QLineF(at[0][0] - from[0][0], QPointF(5900, 3600)).length() < 3, QStringLiteral("where the ink is"));
    }
    options.canvasLayout = PdfExportOptions::CanvasLayout::Sheets;
    options.sheetSize = 4;
    Pdf sheets(doc.get(), options);
    QMap<QString, int> count;
    bool overview = false;
    for (int i = 0; i < sheets.pages; ++i) {
        const QString text = sheets.text(i);
        for (const char* word : {"first", "over", "the", "border", "there", "last", "words"}) {
            if (!text.contains(QRegularExpression(QStringLiteral("\\b%1\\b").arg(QLatin1String(word))))) {
                continue;
            }
            ++count[QLatin1String(word)];
            overview = overview || i == 0;
        }
    }
    check(sheets.pages > 3 && count.size() == 7 && !overview && !sheets.repaired, QStringLiteral("handwriting on %1 sheets").arg(sheets.pages));
}

inline void testTilesLeaveMemory()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("many.snb"));
    {
        auto doc = newCanvas(QStringLiteral("Many"));
        for (int i = 0; i < 60; ++i) {
            const QPointF at((i % 10) * kTile, (i / 10) * kTile);
            addStroke(doc.get(), stroke(at + QPointF(100, 100), at + QPointF(600, 700), Qt::black, 6));
            addObject(doc.get(), textBox(QStringLiteral("Tile number %1.").arg(i), QPointF(), 300), at + QPointF(300, 100));
        }
        if (!check(doc->saveBundle(path), QStringLiteral("many tiles: saved"))) {
            return;
        }
    }
    auto doc = Document::loadBundle(path);
    if (!check(bool(doc), QStringLiteral("many tiles: opened"))) {
        return;
    }
    doc->getTile(2, 2);
    addObject(doc.get(), textBox(QStringLiteral("new"), QPointF(), 100), QPointF(3 * kTile + 700, 800));
    auto before = doc->allLoadedTileCoords();
    std::unique_ptr<Pdf> pdf;
    std::unique_ptr<QThread> thread(QThread::create([&]() { pdf = std::make_unique<Pdf>(doc.get()); }));
    thread->start();
    thread->wait();
    auto after = doc->allLoadedTileCoords();
    std::sort(before.begin(), before.end());
    std::sort(after.begin(), after.end());
    check(before == after && doc->isTileDirty({3, 0}) && before.size() < 60,
          QStringLiteral("many tiles: the same %1 in memory as before").arg(after.size()));
    const QString text = pdf->pages == 1 ? pdf->text(0) : QString();
    int found = text.contains(QStringLiteral("new"));
    for (int i = 0; i < 60; ++i) {
        found += text.contains(QStringLiteral("Tile number %1.").arg(i));
    }
    check(found == 61, QStringLiteral("many tiles: %1 of 61 texts").arg(found));

    // One that can't be read is reported
    QDir tiles(path + QStringLiteral("/tiles"));
    const QStringList files = tiles.entryList(QDir::Files);
    auto broken = Document::loadBundle(path);
    int emptied = 0;
    for (const QString& name : files) {
        if (emptied < 2 && !doc->isTileLoaded({0, 0}) && (name.startsWith(QLatin1String("0,0")) || name.startsWith(QLatin1String("5,5")))) {
            QFile file(tiles.filePath(name));
            emptied += file.open(QIODevice::WriteOnly) && file.write("no tile") > 0;
        }
    }
    Pdf rest(broken.get());
    check(emptied == 2 && rest.result.success && rest.result.tilesLeftOut == 2 && !rest.result.note().isEmpty(),
          QStringLiteral("tiles that can't be read: %1").arg(rest.result.note()));
}

/// The same PDF, whether its contents wait in memory or in a file.
inline void testContentsInFile()
{
    auto doc = mixedCanvas();
    PdfExportOptions options;
    options.canvasLayout = PdfExportOptions::CanvasLayout::Sheets;
    Pdf memory(doc.get(), options);
    const size_t before = PdfStreams::inMemory;
    PdfStreams::inMemory = 2000;
    const int moves = PdfStreams::moves;
    Pdf file(doc.get(), options);
    PdfStreams::inMemory = before;
    bool same = memory.pages > 2 && memory.pages == file.pages && !file.repaired && file.leftovers == 0;
    for (int i = 0; same && i < memory.pages; ++i) {
        same = memory.picture(i, 0.5) == file.picture(i, 0.5) && memory.text(i) == file.text(i);
    }
    check(same && PdfStreams::moves - moves > 3,
          QStringLiteral("contents kept in a file: the same PDF, %1 times moved").arg(PdfStreams::moves - moves));
}

inline void testCancel()
{
    auto doc = mixedCanvas();
    QTemporaryDir dir;
    PdfExportOptions options;
    options.outputPath = dir.filePath(QStringLiteral("no.pdf"));
    options.canvasLayout = PdfExportOptions::CanvasLayout::Sheets;
    MuPdfExporter exporter;
    exporter.setDocument(doc.get());
    int cancelled = 0, failed = 0;
    QObject::connect(&exporter, &MuPdfExporter::exportCancelled, &exporter, [&]() { ++cancelled; });
    QObject::connect(&exporter, &MuPdfExporter::exportFailed, &exporter, [&]() { ++failed; });
    int step = 0;
    QObject::connect(&exporter, &MuPdfExporter::progressUpdated, &exporter, [&]() {
        if (++step == 3 || step == 30) exporter.cancel();
    });
    const PdfExportResult first = exporter.exportPdf(options);
    step = 13;  // now while the sheets are made
    const PdfExportResult second = exporter.exportPdf(options);
    check(!first.success && !second.success && cancelled == 2 && failed == 0
              && QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).isEmpty(),
          QStringLiteral("cancelled: nothing is written"));
    QObject::disconnect(&exporter, &MuPdfExporter::progressUpdated, nullptr, nullptr);
    check(exporter.exportPdf(options).success, QStringLiteral("and the next export works"));
}

inline bool runAllTests()
{
    qDebug() << "";
    qDebug() << "=== Edgeless canvases as PDF ===";
    ObjectExportTests::failures() = 0;
    testNames();
    testLayout();
    testLayoutExtremes();
    testOnePage();
    testSheets();
    testSizes();
    testPaper();
    testMarks();
    testHandwriting();
    testTilesLeaveMemory();
    testContentsInFile();
    testCancel();
    return ObjectExportTests::failures() == 0;
}

} // namespace CanvasExportTests

#endif // SPEEDYNOTE_MUPDF_EXPORT
