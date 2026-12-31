// ============================================================================
// PageBackground - Implementation
// ============================================================================

#include "PageBackground.h"

#include "Document.h"

#include <QFontMetricsF>
#include <QGlyphRun>
#include <QMutex>
#include <QPainter>
#include <QPen>
#include <QRawFont>
#include <QTextLayout>

#include <atomic>
#include <list>

namespace {

/// Lines at @p spacing, 2 x spacing, ... that are inside @p length.
int linesInside(qreal length, qreal spacing)
{
    if (spacing <= 0.0 || length <= spacing) {
        return 0;
    }
    int n = int(length / spacing);
    while (n > 0 && n * spacing >= length) {
        --n;  // none on the far edge
    }
    return n;
}

} // namespace

// ============================================================================
// Templates
// ============================================================================

QVector<PageBackground::Item> PageBackground::make(const Style& style, const QSizeF& size)
{
    using Type = Page::BackgroundType;
    const qreal width = size.width();
    const qreal height = size.height();
    QVector<Item> items;

    const auto vertical = [&](qreal spacing) {
        if (const int n = linesInside(width, spacing)) {
            items.append(Item::line({spacing, 0}, {spacing, height}, style.lineColor)
                             .repeated(n, spacing, 1, 0));
        }
    };
    const auto horizontal = [&](qreal spacing) {
        if (const int n = linesInside(height, spacing)) {
            items.append(Item::line({0, spacing}, {width, spacing}, style.lineColor)
                             .repeated(1, 0, n, spacing));
        }
    };

    switch (style.type) {
    case Type::None:
    case Type::PDF:
        break;
    case Type::Custom:
        if (!style.image.isNull()) {
            items.append(Item::picture(style.image, QRectF(0, 0, width, height)));
        }
#if defined(SPEEDYNOTE_DEBUG) || defined(SPEEDYNOTE_BENCH)
        else if (testTemplate) {
            items = testTemplate(size);
        }
#endif
        break;
    case Type::Grid:
        vertical(style.gridSpacing);
        horizontal(style.gridSpacing);
        break;
    case Type::Lines:
        horizontal(style.lineSpacing);
        break;
    }
    return items;
}

// ============================================================================
// Items
// ============================================================================

PageBackground::Item PageBackground::Item::line(QPointF from, QPointF to, const QColor& color,
                                                qreal width)
{
    Item item;
    item.p1 = from;
    item.p2 = to;
    item.color = color;
    item.width = width;
    return item;
}

PageBackground::Item PageBackground::Item::outline(const QPainterPath& path, const QColor& color,
                                                   qreal width)
{
    Item item;
    item.kind = Kind::Path;
    item.path = path;
    item.color = color;
    item.width = width;
    return item;
}

PageBackground::Item PageBackground::Item::shape(const QPainterPath& path, const QColor& color)
{
    Item item;
    item.kind = Kind::Shape;
    item.path = path;
    item.color = color;
    return item;
}

PageBackground::Item PageBackground::Item::label(const QString& text, const QRectF& rect,
                                                 const QFont& font, const QColor& color,
                                                 Qt::Alignment alignment)
{
    Item item;
    item.kind = Kind::Text;
    item.text = text;
    item.rect = rect;
    item.font = font;
    item.color = color;
    item.alignment = alignment;
    return item;
}

PageBackground::Item PageBackground::Item::filled(const QRectF& rect, const QColor& color)
{
    Item item;
    item.kind = Kind::Rect;
    item.rect = rect;
    item.color = color;
    return item;
}

PageBackground::Item PageBackground::Item::dot(QPointF centre, qreal radius, const QColor& color)
{
    Item item;
    item.kind = Kind::Dot;
    item.p1 = centre;
    item.radius = radius;
    item.color = color;
    return item;
}

PageBackground::Item PageBackground::Item::picture(const QPixmap& image, const QRectF& rect)
{
    Item item;
    item.kind = Kind::Image;
    item.image = image;
    item.rect = rect;
    return item;
}

PageBackground::Item PageBackground::Item::repeated(int columnCount, qreal byColumn, int rowCount,
                                                    qreal byRow) const
{
    Item item = *this;
    item.columns = columnCount;
    item.columnStep = byColumn;
    item.rows = rowCount;
    item.rowStep = byRow;
    return item;
}

QRectF PageBackground::Item::bounds() const
{
    const qreal half = width / 2.0;
    switch (kind) {
    case Kind::Line:
        return QRectF(QPointF(std::min(p1.x(), p2.x()), std::min(p1.y(), p2.y())),
                      QPointF(std::max(p1.x(), p2.x()), std::max(p1.y(), p2.y())))
            .adjusted(-half, -half, half, half);
    case Kind::Path:
        return path.boundingRect().adjusted(-half, -half, half, half);
    case Kind::Shape:
        return path.boundingRect();
    case Kind::Dot:
        return QRectF(p1.x() - radius, p1.y() - radius, 2 * radius, 2 * radius);
    case Kind::Text:
    case Kind::Rect:
    case Kind::Image:
        break;
    }
    return rect;
}

QPainterPath PageBackground::Item::filledPath() const
{
    if (kind != Kind::Text) {
        return path;
    }
    // Lines where QPainter::drawText() puts them
    QTextLayout layout(QString(text).replace(QLatin1Char('\n'), QChar::LineSeparator), font);
    QTextOption option(alignment & Qt::AlignHorizontal_Mask);
    option.setWrapMode(QTextOption::WordWrap);
    layout.setTextOption(option);
    const qreal leading = QFontMetricsF(font).leading();
    qreal height = -leading;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(rect.width());
        height += leading;
        line.setPosition(QPointF(0, height));
        height += line.height();
    }
    layout.endLayout();
    const qreal spare = rect.height() - height;
    const QPointF at = rect.topLeft()
        + QPointF(0, alignment & Qt::AlignBottom    ? spare
                      : alignment & Qt::AlignVCenter ? spare / 2.0 : 0.0);
    QPainterPath out;
    out.setFillRule(Qt::WindingFill);
    for (const QGlyphRun& run : layout.glyphRuns()) {
        const QRawFont raw = run.rawFont();
        const QList<quint32> glyphs = run.glyphIndexes();
        const QList<QPointF> positions = run.positions();
        for (qsizetype i = 0; i < glyphs.size(); ++i) {
            out.addPath(raw.pathForGlyph(glyphs.at(i)).translated(at + positions.at(i)));
        }
    }
    return out;
}

// ============================================================================
// Styles and sharing
// ============================================================================

PageBackground::Style PageBackground::Style::of(const Page& page, PaperLook look)
{
    return {page.backgroundType, look.turned ? DarkPaper::lines(page.gridColor) : page.gridColor, qreal(page.gridSpacing), qreal(page.lineSpacing),
            page.customBackground};
}

PageBackground::Style PageBackground::Style::ofNewPages(const Document& doc, PaperLook look)
{
    return {doc.defaultBackgroundType, look.turned ? DarkPaper::lines(doc.defaultGridColor) : doc.defaultGridColor, qreal(doc.defaultGridSpacing),
            qreal(doc.defaultLineSpacing), QPixmap()};
}

bool PageBackground::Style::operator==(const Style& other) const
{
    return type == other.type && lineColor == other.lineColor && gridSpacing == other.gridSpacing
        && lineSpacing == other.lineSpacing && image.cacheKey() == other.image.cacheKey();
}

PageBackground::PageBackground(const Style& style, const QSizeF& size)
    : m_items(make(style, size))
    , m_size(size)
{
    static std::atomic<quint64> last{0};
    m_id = ++last;
    for (const Item& item : std::as_const(m_items)) {
        QRectF all = item.bounds();
        all.adjust(0, 0, (item.columns - 1) * item.columnStep, (item.rows - 1) * item.rowStep);
        m_clip |= all.left() < 0 || all.top() < 0 || all.right() > size.width()
            || all.bottom() > size.height();
    }
}

std::shared_ptr<const PageBackground> PageBackground::of(const Style& style, const QSizeF& size)
{
    // A notebook has a handful of papers, whatever its number of pages. A
    // picture is not kept: that would hold on to its memory.
    if (!style.image.isNull()) {
        return std::make_shared<const PageBackground>(style, size);
    }
    struct Entry {
        Style style;
        std::shared_ptr<const PageBackground> background;
    };
    constexpr size_t kKept = 16;
    static QMutex mutex;
    static std::list<Entry> entries;  // the last used first

    const QMutexLocker lock(&mutex);
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->background->size() == size && it->style == style) {
            entries.splice(entries.begin(), entries, it);
            return entries.front().background;
        }
    }
    entries.push_front({style, std::make_shared<const PageBackground>(style, size)});
    if (entries.size() > kKept) {
        entries.pop_back();
    }
    return entries.front().background;
}

// ============================================================================
// QPainter
// ============================================================================

namespace {

/// Shape and Text.
void paintAt(QPainter& painter, const PageBackground::Item& item, const QPointF& offset)
{
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (item.kind == PageBackground::Item::Kind::Shape) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(item.color);
        painter.drawPath(item.path.translated(offset));  // of its own: any thread
        return;
    }
    const QFont font = painter.font();
    painter.setPen(item.color);
    painter.setFont(item.font);
    painter.drawText(item.rect.translated(offset), int(item.alignment) | Qt::TextWordWrap,
                     item.text);
    painter.setFont(font);
}

} // namespace

void PageBackground::paintOne(QPainter& painter, int index) const
{
    paintAt(painter, m_items.at(index), QPointF(0, 0));
}

void PageBackground::paint(QPainter& painter, const QPointF& topLeft, qreal hairline,
                           const QRectF& view) const
{
    if (m_items.isEmpty()) {
        return;
    }
    // Room for a hairline's width and its soft edge
    const QRectF shown = view.isNull()
        ? view : view.adjusted(-2 * hairline, -2 * hairline, 2 * hairline, 2 * hairline);
    const QBrush brush = painter.brush();
    const bool antialiased = painter.testRenderHint(QPainter::Antialiasing);
    if (m_clip) {
        painter.save();
        painter.setClipRect(QRectF(topLeft, m_size), Qt::IntersectClip);
    }
    for (const Item& item : m_items) {
        QPen pen(item.color, item.width > 0.0 ? item.width : hairline);
        switch (item.kind) {
        case Item::Kind::Line: {
            // An upright hairline keeps the pen's square ends, half a pixel longer
            if (!item.isUpright()) {
                pen.setCapStyle(Qt::RoundCap);
            } else if (item.width > 0.0) {
                pen.setCapStyle(Qt::FlatCap);
            }
            painter.setRenderHint(QPainter::Antialiasing, antialiased || !item.isUpright());
            painter.setPen(pen);
            item.forEach(shown, [&](const QPointF& offset) {
                painter.drawLine(topLeft + offset + item.p1, topLeft + offset + item.p2);
            });
            break;
        }
        case Item::Kind::Path:
            pen.setCapStyle(Qt::RoundCap);
            pen.setJoinStyle(Qt::RoundJoin);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            item.forEach(shown, [&](const QPointF& offset) {
                painter.drawPath(item.path.translated(topLeft + offset));
            });
            break;
        case Item::Kind::Shape:
        case Item::Kind::Text:
            item.forEach(shown, [&](const QPointF& offset) {
                paintAt(painter, item, topLeft + offset);
            });
            break;
        case Item::Kind::Rect:
            painter.setRenderHint(QPainter::Antialiasing, antialiased);
            item.forEach(shown, [&](const QPointF& offset) {
                painter.fillRect(item.rect.translated(topLeft + offset), item.color);
            });
            break;
        case Item::Kind::Dot:
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(Qt::NoPen);
            painter.setBrush(item.color);
            item.forEach(shown, [&](const QPointF& offset) {
                painter.drawEllipse(topLeft + offset + item.p1, item.radius, item.radius);
            });
            break;
        case Item::Kind::Image:
            item.forEach(shown, [&](const QPointF& offset) {
                painter.drawPixmap(item.rect.translated(topLeft + offset), item.image, QRectF());
            });
            break;
        }
    }
    if (m_clip) {
        painter.restore();
    }
    painter.setBrush(brush);
    painter.setRenderHint(QPainter::Antialiasing, antialiased);
}

void PageBackground::paintPaper(QPainter& painter, const QRectF& rect, const QColor& paper,
                                const Style& style, qreal hairline, const QRectF& view)
{
    painter.fillRect(rect, paper);
    of(style, rect.size())->paint(painter, rect.topLeft(), hairline, view);
}
