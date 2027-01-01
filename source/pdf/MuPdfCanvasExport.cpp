// ============================================================================
// MuPdfExporter - an edgeless canvas as a PDF
// ============================================================================
// First every tile is stored in the PDF, one after the other, so that only one is
// in memory. Then the pages are made, which only say where the tiles go: either
// one page with all of them, or an overview and sheets of paper that lead to each
// other. A tile that is on several pages is in the file once.
//
// The canvas is drawn layer by layer over all tiles, not tile by tile. So each
// layer of a tile is stored by itself, and so are the objects tied to it.
// ============================================================================

#include "MuPdfExporterParts.h"

#ifdef SPEEDYNOTE_MUPDF_EXPORT

#include "ObjectPdf.h"
#include "../core/DarkModeUtils.h"
#include "../core/Page.h"
#include "../layers/VectorLayer.h"
#include "../strokes/StrokeOutline.h"

#include <QDebug>

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

using namespace PdfParts;

namespace {

constexpr qreal kTile = Document::EDGELESS_TILE_SIZE;
constexpr qreal kLargestPagePt = 14'400;  ///< 200 inches: Acrobat opens nothing larger
constexpr int kSimpleFrom = 100;          ///< Tiles; with more, the overview gets simpler lines
constexpr qreal kPatternFrom = 0.25;      ///< Smaller, the lines of the paper are only grey

const QColor kMarkColor(70, 90, 120);
const QColor kFrameColor(170, 180, 195);

QPointF originOf(const Document::TileCoord& tile)
{
    return QPointF(tile.first * kTile, tile.second * kTile);
}

std::pair<int, int> tilesFrom(qreal from, qreal to)
{
    return {int(std::floor(from / kTile)), int(std::ceil(to / kTile)) - 1};
}

// ----- What is on the sheets apart from the canvas ---------------------------

/// Helvetica-Bold, which every viewer has. Only what is in the name of a sheet.
qreal textWidth(const QByteArray& text, qreal size)
{
    static constexpr int letters[26] = {722, 722, 722, 722, 667, 611, 778, 722, 278, 556, 722, 611, 833,
                                        722, 778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611};
    int sum = 0;
    for (const char c : text) {
        sum += c >= 'A' && c <= 'Z' ? letters[c - 'A'] : 556;
    }
    return sum * size / 1000;
}

/// @p at: middle of the text
QByteArray textOperators(const QByteArray& text, const QPointF& at, qreal size, const QColor& color)
{
    return "BT\n" + colorOperands(color) + "rg\n/Names " + operands({size}) + "Tf\n"
        + operands({at.x() - textWidth(text, size) / 2, at.y() - size * 0.36}) + "Td\n(" + text
        + ") Tj\nET\n";
}

QByteArray rectOperators(const QRectF& r)
{
    return operands({r.x(), r.y(), r.width(), r.height()}) + "re\n";
}

/// Nine little squares: to the overview.
QByteArray overviewSign(const QRectF& where)
{
    QByteArray out = colorOperands(kMarkColor) + "rg\n";
    const qreal step = where.width() / 3;
    for (int i = 0; i < 9; ++i) {
        out += rectOperators(QRectF(where.x() + (i % 3) * step, where.y() + (i / 3) * step,
                                    step * 0.7, step * 0.7));
    }
    return out + "f\n";
}

QByteArray arrow(CanvasSheets::Side side, const QPointF& at, qreal size)
{
    QTransform turn;
    turn.translate(at.x(), at.y());
    turn.rotate(side == CanvasSheets::Right ? 0 : side == CanvasSheets::Up ? 90
                    : side == CanvasSheets::Left ? 180 : 270);  // y is upwards
    const QPointF tip = turn.map(QPointF(size * 0.4, 0));
    const QPointF a = turn.map(QPointF(-size * 0.4, size * 0.5));
    const QPointF b = turn.map(QPointF(-size * 0.4, -size * 0.5));
    return colorOperands(kMarkColor) + "rg\n" + operands({tip.x(), tip.y()}) + "m\n"
        + operands({a.x(), a.y()}) + "l\n" + operands({b.x(), b.y()}) + "l\nh f\n";
}

} // namespace

// ----- What the handwriting says --------------------------------------------

void MuPdfExporter::Canvas::addWords(const QVector<InkTextPdf::Word>& more)
{
    for (const InkTextPdf::Word& word : more) {
        const QPointF at = word.middle();
        said[{int(std::floor(at.x() / kTile)), int(std::floor(at.y() / kTile))}].push_back({words++, word});
    }
}

/// Each word is on the sheet that shows its middle, line by line.
QVector<InkTextPdf::Word> MuPdfExporter::Canvas::wordsIn(const QRectF& area) const
{
    std::vector<const Said*> found;
    const auto look = [&](const std::vector<Said>& tile) {
        for (const Said& one : tile) {
            if (area.contains(one.word.middle())) {
                found.push_back(&one);
            }
        }
    };
    const auto [left, right] = tilesFrom(area.left(), area.right());
    const auto [top, bottom] = tilesFrom(area.top(), area.bottom());
    if ((qreal(right) - left + 1) * (qreal(bottom) - top + 1) < qreal(said.size())) {
        for (int tx = left; tx <= right; ++tx) {
            for (int ty = top; ty <= bottom; ++ty) {
                if (const auto it = said.find({tx, ty}); it != said.end()) {
                    look(it->second);
                }
            }
        }
    } else {
        for (const auto& [tile, all] : said) {
            look(all);
        }
    }
    std::sort(found.begin(), found.end(), [](const Said* a, const Said* b) { return a->order < b->order; });
    QVector<InkTextPdf::Word> result;
    result.reserve(qsizetype(found.size()));
    for (const Said* one : found) {
        result.append(one->word);
    }
    return result;
}

// ----- Storing the tiles ----------------------------------------------------

QString MuPdfExporter::addCanvas(PdfExportResult& result)
{
    m_canvas = std::make_unique<Canvas>();
    bool ok = true;
    fz_var(ok);
    fz_try(m_ctx) {
        paperFor(m_document->defaultBackgroundColor,
                 *PageBackground::of(PageBackground::Style::ofNewPages(*m_document), QSizeF(kTile, kTile)));
    }
    fz_catch(m_ctx) {
        ok = false;
    }

    QVector<Document::TileCoord> tiles = m_document->allKnownTileCoords();
    std::sort(tiles.begin(), tiles.end(), Document::inDrawingOrder);
    if (tiles.size() > kSimpleFrom && m_options.canvasLayout != PdfExportOptions::CanvasLayout::OnePage) {
        // In full detail it would have every line of the canvas on one page, and
        // take a viewer minutes. So: as exact as can be seen on a large sheet.
        auto [left, right] = std::minmax_element(tiles.begin(), tiles.end());
        const qreal across = right->first - left->first + 1;
        const qreal down = tiles.last().second - tiles.first().second + 1;
        m_canvas->simpleTolerance = qMax(across, down) * kTile / 3000;
    }
    for (qsizetype i = 0; ok && i < tiles.size(); ++i) {
        if (m_cancelled.load()) {
            return tr("Export cancelled");
        }
        emit progressUpdated(int(i) + 1, int(tiles.size()));
        const bool wasLoaded = m_document->isTileLoaded(tiles[i]);
        ok = storeTile(tiles[i].first, tiles[i].second, result);
        // However many tiles there are, only one more than before is in memory
        if (!wasLoaded && m_document->isLazyLoadEnabled() && !m_document->isTileDirty(tiles[i])) {
            m_document->evictTile(tiles[i]);
        }
    }
    if (!ok) {
        return tr("Failed to add the canvas to the PDF");
    }
    if (!placeObjects()) {
        return tr("Failed to add text boxes and other objects to the PDF");
    }

    CanvasSheets& sheets = m_canvas->sheets;
    for (const Marks::Highlight& mark : m_canvas->marks.highlights) {
        for (const QRectF& r : mark.rects) {
            sheets.add(r);
        }
    }
    const QSizeF size = sheets.bounds().size() * SN_TO_PDF_SCALE;
    const bool fits = qMax(size.width(), size.height()) <= kLargestPagePt;
    const auto layout = m_options.canvasLayout;
    if (layout == PdfExportOptions::CanvasLayout::OnePage || sheets.isEmpty()
        || (layout == PdfExportOptions::CanvasLayout::Automatic && fits)) {
        return addOnePage(result) ? QString() : tr("Failed to add the canvas to the PDF");
    }
    const bool chosen = m_options.sheetSize >= 0 && m_options.sheetSize < int(CanvasSheets::kSizes.size());
    // A4 is the first of them
    if (!sheets.arrange(chosen ? std::optional(CanvasSheets::kSizes[size_t(4 - m_options.sheetSize)])
                               : std::nullopt)) {
        return tr("The canvas is too large for sheets of this size. Choose a larger one, or one page.");
    }
    if (!addSheets(result)) {
        return m_cancelled.load() ? tr("Export cancelled") : tr("Failed to add the canvas to the PDF");
    }
    return QString();
}

bool MuPdfExporter::storeTile(int tx, int ty, PdfExportResult& result)
{
    const Page* tile = m_document->getTile(tx, ty);
    if (!tile) {
        qWarning() << "[MuPdfExporter] A tile can't be read:" << tx << ty;
        ++result.tilesLeftOut;
        return true;
    }
    // Which layers there are and which are shown is the same for all tiles
    QVector<bool> layersShown;
    for (const LayerDefinition& layer : m_document->edgelessLayers()) {
        layersShown.append(layer.visible);
    }
    const QPointF origin = originOf({tx, ty});
    const auto newContent = [&]() {
        PageContent content;
        content.page = tile;
        content.toPdf = toPdfSpace(kTile);
        content.layersShown = layersShown;
        content.firstObject = m_placedObjects.size();
        return content;
    };

    bool ok = true;
    fz_var(ok);
    fz_try(m_ctx) {
        const size_t paper = paperFor(tile->backgroundColor,
                                      *PageBackground::of(PageBackground::Style::of(*tile), QSizeF(kTile, kTile)));
        if (paper != 0) {
            m_canvas->paperOf[{tx, ty}] = paper;
        }
        for (const auto& [affinity, objects] : tile->objectsByAffinity) {
            if (objects.empty()) {
                continue;
            }
            PageContent content = newContent();
            content.resources = pdf_new_dict(m_ctx, m_outputDoc, 4);
            addObjects(content, affinity);
            for (const QRectF& area : std::as_const(content.areas)) {
                m_canvas->sheets.add(area.translated(origin));
                content.inkArea = content.inkArea.united(area);
            }
            for (size_t i = content.firstObject; i < m_placedObjects.size(); ++i) {
                m_placedObjects[i].tileOrigin = origin;
            }
            storePart(content, 2 * qMax(affinity, -1) + 1, tx, ty);
        }
        for (int i = 0; i < tile->layerCount(); ++i) {
            const VectorLayer* layer = tile->vectorLayers[size_t(i)].get();
            if (!layer || !layer->visible || layer->isEmpty()) {
                continue;
            }
            PageContent content = newContent();
            content.resources = pdf_new_dict(m_ctx, m_outputDoc, 4);
            addStrokes(content, layer);
            for (const VectorStroke& stroke : layer->strokes()) {
                m_canvas->sheets.add(stroke, origin);
            }
            if (m_canvas->simpleTolerance > 0) {
                PageContent simple = newContent();
                simple.resources = pdf_new_dict(m_ctx, m_outputDoc, 4);
                addSimpleStrokes(simple, layer, m_canvas->simpleTolerance);
                storePart(content, 2 * i, tx, ty, &simple);
            } else {
                storePart(content, 2 * i, tx, ty);
            }
        }
        m_canvas->addWords(InkTextPdf::wordsOf(tile->inkText.linesOn(*tile), origin));
        collectMarks(newContent(), origin, m_canvas->marks);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to store tile" << tx << ty << ":"
                   << fz_caught_message(m_ctx);
        ok = false;
    }
    return ok;
}

/// Store @p content, and note where on the canvas it is. Takes the resources.
/// @p simple: the same for the overview
void MuPdfExporter::storePart(PageContent& content, int step, int tx, int ty, PageContent* simple)
{
    if (content.ops.isEmpty()) {
        for (PageContent* unused : {&content, simple}) {
            if (unused) {
                pdf_drop_obj(m_ctx, unused->resources);
                unused->resources = nullptr;
            }
        }
        return;
    }
    const QRectF area = content.inkArea.adjusted(-2, -2, 2, 2);  // for soft edges
    Canvas::Part part;
    part.tile = {tx, ty};
    part.area = area.translated(originOf(part.tile));
    part.form = storeForm(content, area);
    if (simple) {
        const qreal more = m_canvas->simpleTolerance;
        part.simple = storeForm(*simple, area.adjusted(-more, -more, more, more));
    }
    m_canvas->steps[step].push_back(part);
}

/// Lines with one width each instead of shapes, for the overview.
void MuPdfExporter::addSimpleStrokes(PageContent& content, const VectorLayer* layer, qreal tolerance)
{
    QByteArray& ops = content.ops;
    QByteArray look;  // colour, opacity and width of the lines before
    ops += "q 1 J 1 j\n";
    QVector<InkPoint> line;
    for (const VectorStroke& stroke : layer->strokes()) {
        StrokeOutline::centreline(stroke, tolerance, line);
        if (line.isEmpty()) {
            continue;
        }
        qreal width = 0;
        for (const InkPoint& p : std::as_const(line)) {
            width += 2 * p.halfWidth / line.size();
        }
        width = qMax(0.25, std::round(width * 4) / 4);  // so that more of them are alike
        const QColor color = m_options.darkenStrokes ? DarkModeUtils::darkenColorForExport(stroke.color)
                                                     : stroke.color;
        const QByteArray own = colorOperands(color) + "RG\n/"
            + opacityState(content, stroke.color.alphaF() * layer->opacity) + " gs\n"
            + operands({width * content.toPdf.m11()}) + "w\n";
        // Translucent ones can't be drawn together: where they cross they add up
        if (own != look || stroke.color.alphaF() * layer->opacity < 0.999) {
            ops += (look.isEmpty() ? QByteArray() : QByteArray("S\n")) + own;
            look = own;
        }
        QPainterPath path(content.toPdf.map(line.first().pos));
        for (qsizetype i = 1; i < line.size(); ++i) {
            path.lineTo(content.toPdf.map(line[i].pos));
        }
        if (line.size() == 1) {
            path.lineTo(content.toPdf.map(line.first().pos) + QPointF(0.01, 0));
        }
        appendPath(ops, path);
    }
    ops += look.isEmpty() ? "Q\n" : "S\nQ\n";
}

/// @p box: in the units of the content. @return the number of the form
int MuPdfExporter::storeForm(PageContent& content, const QRectF& box)
{
    pdf_obj* form = pdf_add_object_drop(m_ctx, m_outputDoc, pdf_new_dict(m_ctx, m_outputDoc, 6));
    const int number = pdf_to_num(m_ctx, form);
    fz_try(m_ctx) {
        pdf_dict_put(m_ctx, form, PDF_NAME(Type), PDF_NAME(XObject));
        pdf_dict_put(m_ctx, form, PDF_NAME(Subtype), PDF_NAME(Form));
        pdf_dict_put_rect(m_ctx, form, PDF_NAME(BBox), fzRect(content.toPdf.mapRect(box)));
        pdf_dict_put(m_ctx, form, PDF_NAME(Resources), content.resources);
        m_streams->set(form, content.ops);
    }
    fz_always(m_ctx) {
        pdf_drop_obj(m_ctx, content.resources);
        content.resources = nullptr;
        pdf_drop_obj(m_ctx, form);
    }
    fz_catch(m_ctx) {
        fz_rethrow(m_ctx);
    }
    return number;
}

/// Which of the papers that is. A new one is stored.
size_t MuPdfExporter::paperFor(const QColor& color, const PageBackground& background)
{
    const QColor paper = exportedPaper(color);
    auto& papers = m_canvas->papers;
    for (size_t i = 0; i < papers.size(); ++i) {
        if (papers[i].color == paper && papers[i].background == background.id()) {
            return i;
        }
    }
    Canvas::Paper added{paper, background.id(), 0};
    if (!m_options.annotationsOnly && !background.items().isEmpty()) {
        PageContent content;
        content.toPdf = toPdfSpace(kTile);
        content.resources = pdf_new_dict(m_ctx, m_outputDoc, 4);
        content.ops = matrixOperator(content.toPdf);
        addBackgroundItems(content, background, paper);
        added.pattern = storeForm(content, QRectF(0, 0, kTile, kTile));
    }
    papers.push_back(added);
    return papers.size() - 1;
}

// ----- Making the pages -----------------------------------------------------

/// The content of a page that shows a part of the canvas.
class MuPdfExporter::CanvasView {
public:
    /// @param toPage From the canvas to the page: scaled and flipped
    CanvasView(const Canvas& canvas, const QRectF& area, const QTransform& toPage)
        : m_canvas(canvas), m_area(area), m_toPage(toPage)
    {
        m_ops = "q\n" + rectOperators(toPage.mapRect(area)) + "W n\n";
    }

    void addPaper()
    {
        const auto fill = [this](const QRectF& r, const QColor& color) {
            m_ops += colorOperands(color) + "rg\n"
                + rectOperators(m_toPage.mapRect(r.intersected(m_area))) + "f\n";
        };
        const auto& paperOf = m_canvas.paperOf;
        const auto colorAt = [&](int tx, int ty) {
            const auto it = paperOf.find({tx, ty});
            return it == paperOf.end() ? QColor() : m_canvas.papers[it->second].color;
        };
        if (m_canvas.papers[0].color != Qt::white) {
            fill(m_area, m_canvas.papers[0].color);
        }
        const auto [left, right] = tilesFrom(m_area.left(), m_area.right());
        const auto [top, bottom] = tilesFrom(m_area.top(), m_area.bottom());
        const qreal places = (qreal(right) - left + 1) * (qreal(bottom) - top + 1);
        const auto isInside = [&](const Document::TileCoord& t) {
            return t.first >= left && t.first <= right && t.second >= top && t.second <= bottom;
        };
        const auto paint = [&](const Document::TileCoord& tile, const QColor& color) {
            // Over the border to one of the same colour, or a line may show there
            const auto [tx, ty] = tile;
            const QRectF r(originOf(tile), QSizeF(kTile, kTile));
            fill(r.adjusted(0, 0, colorAt(tx + 1, ty) == color ? 1 : 0, 0), color);
            if (colorAt(tx, ty + 1) == color) {
                fill(r.adjusted(0, kTile - 1, 0, 1), color);
            }
        };
        const bool withPattern = m_toPage.m11() >= kPatternFrom * SN_TO_PDF_SCALE;
        if (places < qreal(paperOf.size())) {
            for (int ty = top; ty <= bottom; ++ty) {
                for (int tx = left; tx <= right; ++tx) {
                    if (const QColor color = colorAt(tx, ty); color.isValid()) {
                        paint({tx, ty}, color);
                    }
                }
            }
        } else {
            for (const auto& [tile, paper] : paperOf) {
                if (isInside(tile)) {
                    paint(tile, m_canvas.papers[paper].color);
                }
            }
        }
        if (!withPattern) {
            return;
        }
        for (int ty = top; ty <= bottom; ++ty) {
            for (int tx = left; tx <= right; ++tx) {
                const auto it = paperOf.find({tx, ty});
                if (const int pattern = m_canvas.papers[it == paperOf.end() ? 0 : it->second].pattern) {
                    draw(pattern, {tx, ty});
                }
            }
        }
    }

    void draw(int form, const Document::TileCoord& tile)
    {
        // A form has its tile's lower left corner at the origin
        const QPointF at = m_toPage.map(originOf(tile) + QPointF(0, kTile));
        const qreal scale = m_toPage.m11() / SN_TO_PDF_SCALE;
        m_ops += "q\n" + matrixOperator(QTransform(scale, 0, 0, scale, at.x(), at.y())) + '/'
            + nameOf(form) + " Do\nQ\n";
        m_forms.insert(form);
    }

    /// The content, after which something else can be added, and its resources (ours).
    QByteArray finished() const { return m_ops + "Q\n"; }
    pdf_obj* newResources(fz_context* ctx, pdf_document* doc, int font) const
    {
        pdf_obj* resources = pdf_new_dict(ctx, doc, 2);
        pdf_obj* forms = pdf_dict_put_dict(ctx, resources, PDF_NAME(XObject), int(m_forms.size()));
        for (const int form : m_forms) {  // in the order of their names, which is faster
            pdf_dict_puts_drop(ctx, forms, nameOf(form).constData(), pdf_new_indirect(ctx, doc, form, 0));
        }
        if (font > 0) {
            addResource(ctx, doc, resources, PDF_NAME(Font), "Names", pdf_new_indirect(ctx, doc, font, 0));
        }
        return resources;
    }

private:
    static QByteArray nameOf(int form) { return 'T' + QByteArray::number(form).rightJustified(8, '0'); }

    const Canvas& m_canvas;
    const QRectF m_area;
    const QTransform m_toPage;
    QByteArray m_ops;
    std::set<int> m_forms;
};

bool MuPdfExporter::addOnePage(PdfExportResult& result)
{
    const CanvasSheets& sheets = m_canvas->sheets;
    const QRectF area = sheets.isEmpty() ? QRectF(0, 0, kTile, kTile) : sheets.bounds();
    const qreal largest = qMax(area.width(), area.height()) * SN_TO_PDF_SCALE;
    const qreal scale = SN_TO_PDF_SCALE * qMin(1.0, kLargestPagePt / largest);
    result.canvasPercent = largest <= kLargestPagePt ? 100 : qMin(99, int(100.0 * kLargestPagePt / largest));
    const QTransform toPage(scale, 0, 0, -scale, -area.left() * scale, area.bottom() * scale);

    pdf_obj* resources = nullptr;
    pdf_obj* annots = nullptr;
    bool ok = true;
    fz_var(resources);
    fz_var(annots);
    fz_var(ok);
    fz_try(m_ctx) {
        CanvasView view(*m_canvas, area, toPage);
        if (!m_options.annotationsOnly) {
            view.addPaper();
        }
        for (const auto& [step, parts] : m_canvas->steps) {
            for (const Canvas::Part& part : parts) {
                view.draw(part.form, part.tile);
            }
        }
        resources = view.newResources(m_ctx, m_outputDoc, 0);
        const QByteArray text = m_inkText->operators(m_canvas->wordsIn(area), toPage);
        if (!text.isEmpty()) {
            m_inkText->addTo(m_ctx, m_outputDoc, resources);
        }
        m_canvas->pages.push_back(newPage(area.size() * scale, view.finished() + text, resources));
        annots = buildAnnots(m_canvas->marks, toPage);
        if (annots) {
            pdf_dict_put(m_ctx, m_canvas->pages.back(), PDF_NAME(Annots), annots);
        }
        result.pagesExported = 1;
    }
    fz_always(m_ctx) {
        pdf_drop_obj(m_ctx, annots);
        pdf_drop_obj(m_ctx, resources);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to make the page:" << fz_caught_message(m_ctx);
        ok = false;
    }
    return ok;
}

bool MuPdfExporter::addSheets(PdfExportResult& result)
{
    const CanvasSheets& sheets = m_canvas->sheets;
    const QVector<CanvasSheets::Sheet>& all = sheets.sheets();
    m_canvas->hasOverview = all.size() > 1;

    // What is on which sheet
    std::vector<std::vector<const Canvas::Part*>> partsOn(size_t(all.size()));
    for (const auto& [step, parts] : m_canvas->steps) {
        for (const Canvas::Part& part : parts) {
            for (const int sheet : sheets.showing(part.area)) {
                partsOn[size_t(sheet)].push_back(&part);
            }
        }
    }
    std::vector<Marks> marksOn(size_t(all.size()));
    for (const Marks::Highlight& mark : m_canvas->marks.highlights) {
        std::map<int, QVector<QRectF>> rects;
        for (const QRectF& r : mark.rects) {
            for (const int sheet : sheets.showing(r)) {
                const QRectF shown = r.intersected(all[sheet].area);
                // A line under the text that is on the next sheet isn't on this one
                if (shown.width() >= 0.1 && shown.height() >= 0.1
                    && (mark.style == HighlightRegion::Style::Cover || shown.bottom() == r.bottom())) {
                    rects[sheet].append(shown);
                }
            }
        }
        for (const auto& [sheet, shown] : rects) {
            Marks::Highlight part = mark;
            part.rects = shown;
            marksOn[size_t(sheet)].highlights.push_back(std::move(part));
        }
    }
    for (const Marks::WebLink& link : m_canvas->marks.webLinks) {
        for (const int sheet : sheets.showing(link.rect)) {
            const QRectF shown = link.rect.intersected(all[sheet].area);
            if (!shown.isEmpty()) {
                marksOn[size_t(sheet)].webLinks.push_back({shown, link.address});
            }
        }
    }

    const QSizeF paper = sheets.paper() * SN_TO_PDF_SCALE;
    const qreal margin = sheets.margin() * SN_TO_PDF_SCALE;
    struct Jump { QRectF from; int page; };
    std::vector<std::vector<Jump>> jumps;

    bool ok = true;
    pdf_obj* resources = nullptr;
    pdf_obj* annots = nullptr;
    fz_var(ok);
    fz_var(resources);
    fz_var(annots);
    fz_try(m_ctx) {
        pdf_obj* font = pdf_add_object_drop(m_ctx, m_outputDoc, pdf_new_dict(m_ctx, m_outputDoc, 4));
        m_canvas->font = pdf_to_num(m_ctx, font);
        pdf_dict_put(m_ctx, font, PDF_NAME(Type), PDF_NAME(Font));
        pdf_dict_put(m_ctx, font, PDF_NAME(Subtype), PDF_NAME(Type1));
        pdf_dict_put_name(m_ctx, font, PDF_NAME(BaseFont), "Helvetica-Bold");
        pdf_dict_put_name(m_ctx, font, PDF_NAME(Encoding), "WinAnsiEncoding");
        pdf_drop_obj(m_ctx, font);

        if (m_canvas->hasOverview) {
            QRectF area;
            for (const auto& sheet : all) {
                area = area.united(sheet.ownArea);
            }
            const QSizeF page = (area.width() > area.height()) == (paper.width() > paper.height())
                ? paper : paper.transposed();
            const qreal scale = qMin((page.width() - 2 * margin) / area.width(),
                                     (page.height() - 2 * margin) / area.height());
            const QSizeF shown = area.size() * scale;
            const QPointF corner((page.width() - shown.width()) / 2, (page.height() - shown.height()) / 2);
            const QTransform toPage(scale, 0, 0, -scale, corner.x() - area.left() * scale,
                                    corner.y() + area.bottom() * scale);
            CanvasView view(*m_canvas, area, toPage);
            if (!m_options.annotationsOnly) {
                view.addPaper();
            }
            for (const auto& [step, parts] : m_canvas->steps) {
                for (const Canvas::Part& part : parts) {
                    view.draw(part.simple ? part.simple : part.form, part.tile);
                }
            }
            QByteArray ops = view.finished();
            std::vector<Jump> toSheets;
            const QSizeF cell = all.first().ownArea.size() * scale;
            const qreal size = qMin(cell.width(), cell.height()) * 0.2;
            for (int i = 0; i < all.size(); ++i) {
                const QRectF r = toPage.mapRect(all[i].ownArea);
                const QByteArray name = all[i].name().toLatin1();
                const QSizeF tag(textWidth(name, size) + size * 0.6, size * 1.2);
                const QRectF label(QPointF(r.left(), r.bottom() - tag.height()), tag);  // y is upwards
                ops += colorOperands(kFrameColor) + "RG\n" + operands({qMin(1.0, size * 0.1)}) + "w\n"
                    + rectOperators(r) + "S\n" + colorOperands(kMarkColor) + "rg\n" + rectOperators(label)
                    + "f\n" + textOperators(name, label.center(), size, Qt::white);
                toSheets.push_back({r, i + 1});
            }
            resources = view.newResources(m_ctx, m_outputDoc, m_canvas->font);
            m_canvas->pages.push_back(newPage(page, ops, resources));
            pdf_drop_obj(m_ctx, resources);
            resources = nullptr;
            jumps.push_back(std::move(toSheets));
            // Only the marks: a tap leads to the sheet
            Marks marks;
            marks.highlights = m_canvas->marks.highlights;
            annots = buildAnnots(marks, toPage);
            if (annots) {
                pdf_dict_put(m_ctx, m_canvas->pages.back(), PDF_NAME(Annots), annots);
                pdf_drop_obj(m_ctx, annots);
                annots = nullptr;
            }
        }

        const int first = int(m_canvas->pages.size());
        for (int i = 0; i < all.size(); ++i) {
            if (m_cancelled.load()) {
                ok = false;
                break;
            }
            emit progressUpdated(i + 1, int(all.size()));
            const CanvasSheets::Sheet& sheet = all[i];
            const QTransform toPage(SN_TO_PDF_SCALE, 0, 0, -SN_TO_PDF_SCALE,
                                    margin - sheet.area.left() * SN_TO_PDF_SCALE,
                                    margin + sheet.area.bottom() * SN_TO_PDF_SCALE);
            CanvasView view(*m_canvas, sheet.area, toPage);
            if (!m_options.annotationsOnly) {
                view.addPaper();
            }
            for (const Canvas::Part* part : partsOn[size_t(i)]) {
                view.draw(part->form, part->tile);
            }
            const QRectF frame = toPage.mapRect(sheet.area);
            const qreal size = margin * 0.45;
            const QByteArray name = sheet.name().toLatin1();
            QByteArray ops = view.finished() + colorOperands(kFrameColor) + "RG\n"
                + operands({margin * 0.02}) + "w\n" + rectOperators(frame) + "S\n";
            std::vector<Jump> from;
            const qreal line = paper.height() - margin / 2;  // of the text at the top
            qreal nameAt = margin;
            if (m_canvas->hasOverview) {
                ops += overviewSign(QRectF(margin, line - size / 2, size, size));
                nameAt += size * 1.5;
                from.push_back({QRectF(0, paper.height() - margin,
                                       nameAt + textWidth(name, size) + size / 2, margin), 0});
            }
            ops += textOperators(name, QPointF(nameAt + textWidth(name, size) / 2, line), size, kMarkColor);
            const QSizeF half = paper / 2;
            const std::array<QPointF, 4> middle{
                QPointF(margin / 2, half.height()), QPointF(paper.width() - margin / 2, half.height()),
                QPointF(half.width(), paper.height() - margin / 2), QPointF(half.width(), margin / 2)};
            for (const CanvasSheets::Side side : {CanvasSheets::Left, CanvasSheets::Right,
                                                  CanvasSheets::Up, CanvasSheets::Down}) {
                const int next = sheet.next[side];
                if (next < 0) {
                    continue;
                }
                const bool upright = side == CanvasSheets::Up || side == CanvasSheets::Down;
                const QByteArray to = all[next].name().toLatin1();
                const qreal small = upright ? size : qMin(size, margin * 0.9 / textWidth(to, 1));
                const QPointF at = middle[side];
                ops += arrow(side, at, size)
                    + textOperators(to, upright ? at + QPointF(size + textWidth(to, small) / 2, 0)
                                                : at - QPointF(0, size * 1.3), small, kMarkColor);
                const QSizeF strip = upright ? QSizeF(half.width(), margin) : QSizeF(margin, half.height());
                from.push_back({QRectF(at - QPointF(strip.width(), strip.height()) / 2, strip), first + next});
            }
            resources = view.newResources(m_ctx, m_outputDoc, m_canvas->font);
            // (not on the overview as well, or everything would be found twice)
            if (const QByteArray text = m_inkText->operators(m_canvas->wordsIn(sheet.area), toPage); !text.isEmpty()) {
                ops += text;
                m_inkText->addTo(m_ctx, m_outputDoc, resources);
            }
            m_canvas->pages.push_back(newPage(paper, ops, resources));
            pdf_drop_obj(m_ctx, resources);
            resources = nullptr;
            jumps.push_back(std::move(from));
            annots = buildAnnots(marksOn[size_t(i)], toPage);
            if (annots) {
                pdf_dict_put(m_ctx, m_canvas->pages.back(), PDF_NAME(Annots), annots);
                pdf_drop_obj(m_ctx, annots);
                annots = nullptr;
            }
        }

        // Only now there are all the pages they lead to
        for (size_t i = 0; ok && i < jumps.size(); ++i) {
            pdf_obj* page = m_canvas->pages[i];
            for (const Jump& jump : jumps[i]) {
                pdf_obj* links = pdf_dict_get(m_ctx, page, PDF_NAME(Annots));
                if (!links) {
                    links = pdf_dict_put_array(m_ctx, page, PDF_NAME(Annots), 4);
                }
                pdf_obj* link = newLink(jump.from);
                pdf_obj* target = pdf_dict_put_array(m_ctx, link, PDF_NAME(Dest), 2);
                pdf_array_push(m_ctx, target, m_canvas->pages[size_t(jump.page)]);
                pdf_array_push(m_ctx, target, PDF_NAME(Fit));
                pdf_array_push_drop(m_ctx, links, link);
            }
        }

        // The viewer shows the names instead of numbers
        pdf_obj* root = pdf_dict_get(m_ctx, pdf_trailer(m_ctx, m_outputDoc), PDF_NAME(Root));
        pdf_obj* labels = pdf_dict_put_dict(m_ctx, root, PDF_NAME(PageLabels), 1);
        pdf_obj* numbers = pdf_dict_put_array(m_ctx, labels, PDF_NAME(Nums), 2 * int(all.size()) + 2);
        for (int i = 0; i < first + all.size(); ++i) {
            const QString name = i < first ? tr("Overview") : all[i - first].name();
            pdf_array_push_int(m_ctx, numbers, i);
            pdf_obj* label = pdf_array_push_dict(m_ctx, numbers, 1);
            pdf_dict_put_text_string(m_ctx, label, PDF_NAME(P), name.toUtf8().constData());
        }
        result.pagesExported = int(m_canvas->pages.size());
    }
    fz_always(m_ctx) {
        pdf_drop_obj(m_ctx, annots);
        pdf_drop_obj(m_ctx, resources);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to make the sheets:" << fz_caught_message(m_ctx);
        ok = false;
    }
    return ok;
}

/// The sheets as bookmarks. Not every viewer shows the names of pages.
bool MuPdfExporter::writeCanvasOutline()
{
    const QVector<CanvasSheets::Sheet>& all = m_canvas->sheets.sheets();
    if (!m_canvas->hasOverview) {
        return true;
    }
    QVector<PdfOutlineItem> items(all.size() + 1);
    items[0].title = tr("Overview");
    for (int i = 0; i < items.size(); ++i) {
        items[i].targetPage = i;
        if (i > 0) {
            items[i].title = all[i - 1].name();
        }
    }
    return addOutline(items, [](const PdfOutlineItem& item) { return item.targetPage; });
}

#endif // SPEEDYNOTE_MUPDF_EXPORT
