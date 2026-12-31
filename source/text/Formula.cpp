// ============================================================================
// Formula - Implementation
// ============================================================================

#include "Formula.h"

#include <QCache>
#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QMutex>
#include <QPainter>
#include <QPainterPathStroker>
#include <QRawFont>

#include <cmath>

#include "common.h"
#include "core/formula.h"
#include "core/macro.h"
#include "fonts/fonts.h"
#include "graphic/graphic.h"
#include "render.h"
#include "utils/budget.h"

// What latex.cpp has in MicroTeX, as far as we need it
std::string tex::RES_BASE = ":/formulas";

namespace {

constexpr int kLongest = 4000;        ///< Letters
constexpr long kSteps = 60000;
constexpr float kSize = 100.0f;       ///< For which it is arranged
constexpr int kKept = 40000;          ///< Points of all outlines together, about 16 bytes each times three
/// Stands for "that of the text": nobody writes it, and if so it doesn't matter.
constexpr tex::color kOfText = 0xff010203;

/// The outlines of one of its fonts. QRawFont belongs to a thread, outlines to nobody.
struct Outlines {
    struct Sign {
        QPainterPath path;
        qreal advance = 0.0;
    };
    QHash<char16_t, Sign> signs;      ///< For 1 px

    static const Outlines& of(const QString& file)
    {
        static QHash<QString, std::shared_ptr<Outlines>> all;
        std::shared_ptr<Outlines>& found = all[file];
        if (!found) {
            found = std::make_shared<Outlines>();
            constexpr qreal kLarge = 200.0;  // some systems round
            const QRawFont font(file, kLarge, QFont::PreferNoHinting);
            const QTransform small = QTransform::fromScale(1.0 / kLarge, 1.0 / kLarge);
            for (int c = 1; font.isValid() && c < 0x10000; ++c) {
                const QChar sign{char16_t(c)};
                quint32 glyph = 0;
                int count = 1;
                if (font.supportsCharacter(sign) && font.glyphIndexesForChars(&sign, 1, &glyph, &count) && glyph) {
                    found->signs.insert(char16_t(c), {small.map(font.pathForGlyph(glyph)),
                                                      font.advancesForGlyphIndexes({glyph}).value(0).x() / kLarge});
                }
            }
        }
        return *found;
    }
};

class ItsFont final : public tex::Font {
public:
    ItsFont(const Outlines* outlines, const QFont& system, float size)
        : outlines(outlines), system(system), size(size) {}

    /// For letters that its fonts don't have
    static std::shared_ptr<ItsFont> ofSystem(const QString& family, int style, float size)
    {
        QFont font(family);
        font.setStyleHint(family == QLatin1String("Serif") ? QFont::Serif : QFont::SansSerif);
        font.setPixelSize(100);
        font.setBold(style & tex::BOLD);
        font.setItalic(style & tex::ITALIC);
        font.setHintingPreference(QFont::PreferNoHinting);
        return std::make_shared<ItsFont>(nullptr, font, size);
    }

    float getSize() const override { return size; }
    std::shared_ptr<tex::Font> deriveFont(int style) const override { return ofSystem(system.family(), style, size); }
    bool operator==(const tex::Font& other) const override
    {
        const auto& o = static_cast<const ItsFont&>(other);
        return outlines == o.outlines && system == o.system && size == o.size;
    }
    bool operator!=(const tex::Font& other) const override { return !(*this == other); }

    const Outlines* outlines;         ///< Null: the system's
    QFont system;
    float size;
};

/// "Draws" into a list of shapes.
class Collector final : public tex::Graphics2D {
public:
    QList<Formula::Shape> shapes;

    void add(QPainterPath path)
    {
        path = m_place.map(path);
        path.setFillRule(Qt::WindingFill);
        const QColor color = m_color == kOfText ? QColor() : QColor::fromRgba(m_color);
        if (!shapes.isEmpty() && shapes.last().color == color) {
            shapes.last().path.addPath(path);
        } else {
            shapes.append({path, color});
        }
    }

    void setColor(tex::color color) override { m_color = color; }
    tex::color getColor() const override { return m_color; }
    void setStroke(const tex::Stroke& stroke) override { m_stroke = stroke; }
    const tex::Stroke& getStroke() const override { return m_stroke; }
    void setStrokeWidth(float width) override { m_stroke.lineWidth = width; }
    const tex::Font* getFont() const override { return m_font; }
    void setFont(const tex::Font* font) override { m_font = font; }
    void translate(float x, float y) override { m_place.translate(x, y); }
    void scale(float x, float y) override
    {
        m_place.scale(x, y);
        m_scaleX *= x;
        m_scaleY *= y;
    }
    void rotate(float angle) override { m_place.rotateRadians(angle); }
    void rotate(float angle, float x, float y) override
    {
        m_place.translate(x, y);
        m_place.rotateRadians(angle);
        m_place.translate(-x, -y);
    }
    void reset() override
    {
        m_place = {};
        m_scaleX = m_scaleY = 1.0f;
    }
    float sx() const override { return m_scaleX; }
    float sy() const override { return m_scaleY; }

    void drawChar(wchar_t c, float x, float y) override { drawText(std::wstring(1, c), x, y); }
    void drawText(const std::wstring& text, float x, float y) override
    {
        const auto& font = static_cast<const ItsFont&>(*m_font);
        if (!font.outlines) {
            return;
        }
        qreal at = x;
        for (const wchar_t c : text) {
            const auto sign = font.outlines->signs.constFind(char16_t(c));
            if (sign != font.outlines->signs.constEnd()) {
                add(QTransform(font.size, 0, 0, font.size, at, y).map(sign->path));
                at += sign->advance * font.size;
            }
        }
    }
    void drawLine(float x1, float y1, float x2, float y2) override
    {
        QPainterPath path({x1, y1});
        path.lineTo(x2, y2);
        line(path);
    }
    void drawRect(float x, float y, float w, float h) override { line(rect(x, y, w, h)); }
    void fillRect(float x, float y, float w, float h) override { add(rect(x, y, w, h)); }
    void drawRoundRect(float x, float y, float w, float h, float rx, float ry) override { line(round(x, y, w, h, rx, ry)); }
    void fillRoundRect(float x, float y, float w, float h, float rx, float ry) override { add(round(x, y, w, h, rx, ry)); }

private:
    static QPainterPath rect(float x, float y, float w, float h)
    {
        QPainterPath path;
        path.addRect(x, y, w, h);
        return path;
    }
    static QPainterPath round(float x, float y, float w, float h, float rx, float ry)
    {
        QPainterPath path;
        path.addRoundedRect(QRectF(x, y, w, h), rx, ry);
        return path;
    }
    void line(const QPainterPath& path)
    {
        QPainterPathStroker stroker;
        stroker.setWidth(m_stroke.lineWidth);
        stroker.setCapStyle(m_stroke.cap == tex::CAP_ROUND    ? Qt::RoundCap
                            : m_stroke.cap == tex::CAP_SQUARE ? Qt::SquareCap
                                                              : Qt::FlatCap);
        stroker.setJoinStyle(m_stroke.join == tex::JOIN_BEVEL   ? Qt::BevelJoin
                             : m_stroke.join == tex::JOIN_ROUND ? Qt::RoundJoin
                                                                : Qt::MiterJoin);
        add(stroker.createStroke(path));
    }

    QTransform m_place;
    float m_scaleX = 1.0f, m_scaleY = 1.0f;
    tex::color m_color = kOfText;
    tex::Stroke m_stroke;
    const tex::Font* m_font = nullptr;
};

/// Letters of the system's fonts
class ItsText final : public tex::TextLayout {
public:
    ItsText(const std::wstring& text, const ItsFont& font)
    {
        const QString words = QString::fromStdWString(text);
        const qreal scale = font.size / font.system.pixelSize();
        QPainterPath path;
        path.addText(0, 0, font.system, words);
        m_path = QTransform::fromScale(scale, scale).map(path);
        m_width = QFontMetricsF(font.system).horizontalAdvance(words) * scale;
    }
    void getBounds(tex::Rect& bounds) override
    {
        const QRectF box = m_path.boundingRect();
        bounds.x = 0;
        bounds.y = float(box.y());
        bounds.w = float(m_width);
        bounds.h = float(box.height());
    }
    void draw(tex::Graphics2D& to, float x, float y) override { static_cast<Collector&>(to).add(m_path.translated(x, y)); }

private:
    QPainterPath m_path;
    qreal m_width = 0.0;
};

void start()
{
    static const bool started = [] {
        tex::Budget::start(1000000);
        tex::NewCommandMacro::_init_();
        tex::DefaultTeXFont::_init_();
        tex::Formula::_init_();
        tex::TextRenderingBox::_init_();
        return true;
    }();
    Q_UNUSED(started);
}

// Around everything of MicroTeX and the outlines
QMutex s_lock;

} // namespace

tex::Font* tex::Font::create(const std::string& file, float size)
{
    return new ItsFont(&Outlines::of(QString::fromStdString(file)), {}, size);
}

std::shared_ptr<tex::Font> tex::Font::_create(const std::string& name, int style, float size)
{
    return ItsFont::ofSystem(QString::fromStdString(name), style, size);
}

std::shared_ptr<tex::TextLayout> tex::TextLayout::create(const std::wstring& text, const std::shared_ptr<tex::Font>& font)
{
    return std::make_shared<ItsText>(text, static_cast<const ItsFont&>(*font));
}

std::shared_ptr<const Formula> Formula::of(const QString& latex, bool own)
{
    using Kept = std::shared_ptr<const Formula>;
    static QCache<std::pair<QString, bool>, Kept> all(kKept);
    const std::pair<QString, bool> key(latex, own);
    const QMutexLocker lock(&s_lock);
    if (const Kept* kept = all.object(key)) {
        return *kept;
    }
    const auto made = std::make_shared<Formula>();
    made->make(latex, own);
    qsizetype points = 20;
    for (const Shape& shape : made->m_shapes) {
        points += shape.path.elementCount();
    }
    all.insert(key, new Kept(made), points);
    return made;
}

void Formula::make(const QString& latex, bool own)
{
    if (latex.trimmed().isEmpty() || latex.size() > kLongest) {
        return;
    }
    try {
        start();
        tex::Formula::_forget_();
        tex::Budget::start(kSteps);
        tex::Formula formula(tex::Formula::Strict(), latex.toStdWString());
        tex::TeXRenderBuilder builder;
        const std::unique_ptr<tex::TeXRender> render(builder.setStyle(own ? tex::TexStyle::display : tex::TexStyle::text)
                                                         .setTextSize(kSize)
                                                         .setTrueValues(true)
                                                         .setForeground(kOfText)
                                                         .build(formula));
        Collector collector;
        render->draw(collector, 0, 0);
        const qreal top = render->getHeight() - render->getDepth();
        const QTransform place = QTransform::fromScale(1.0 / kSize, 1.0 / kSize).translate(0.0, -top);
        for (Shape& shape : collector.shapes) {
            shape.path = place.map(shape.path);
            const QRectF box = shape.path.boundingRect();
            if (!std::isfinite(box.width() + box.height()) || qMax(box.width(), box.height()) > 2000.0) {
                return;
            }
        }
        m_shapes = collector.shapes;
        m_width = render->getWidth() / kSize;
        m_height = top / kSize;
        m_depth = render->getDepth() / kSize;
        m_good = m_width > 0.0 && m_width < 2000.0 && m_height + m_depth < 2000.0;
    } catch (const std::exception&) {
    }
    if (!m_good) {
        m_shapes.clear();
    }
}

void Formula::draw(QPainter& painter, const QPointF& baseline, qreal size, const QColor& color) const
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(baseline);
    painter.scale(size, size);
    for (const Shape& shape : m_shapes) {
        painter.fillPath(shape.path, shape.color.isValid() ? shape.color : color);
    }
    painter.restore();
}
