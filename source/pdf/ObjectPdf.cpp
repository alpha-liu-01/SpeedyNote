#include "ObjectPdf.h"

#include "../objects/InsertedObject.h"

#include <QImage>
#include <QPageLayout>
#include <QPageSize>
#include <QPaintDevice>
#include <QPaintEngine>
#include <QPainterPath>
#include <QPdfWriter>
#include <QTransform>
#include <QVector>

#include <cmath>

namespace {

// ----- Text ----------------------------------------------------------------
// A paint device that shows nothing and looks at the text only. It is for two
// things that Qt's PDF writer doesn't do well. One is colour emoji: it leaves
// the glyphs of a colour font out, or (6.12) draws them as pictures with the
// few pixels they have on a 96 dpi screen. The other one is
// correctedToUnicode(), which has to know the characters.

struct ColorText {
    QImage image;
    QRectF rect;  ///< where it goes, before the transform
    QTransform transform;
    QPainterPath clip;  ///< empty: none
};

class TextEngine final : public QPaintEngine {
public:
    TextEngine(qreal pictureScale, QBitArray& characters)
        : QPaintEngine(AllFeatures), m_pictureScale(pictureScale), m_characters(characters) {}

    QVector<ColorText> found;

    bool begin(QPaintDevice*) override { return true; }
    bool end() override { return true; }
    void updateState(const QPaintEngineState&) override {}
    void drawPixmap(const QRectF&, const QPixmap&, const QRectF&) override {}
    void drawPolygon(const QPointF*, int, PolygonDrawMode) override {}
    void drawPolygon(const QPoint*, int, PolygonDrawMode) override {}
    void drawPath(const QPainterPath&) override {}
    Type type() const override { return User; }

    void drawTextItem(const QPointF& at, const QTextItem& item) override
    {
        const QString string = item.text();
        for (const QChar c : string) {
            m_characters.setBit(c.unicode());
        }
        if (!mayHaveColor(string)) {
            return;
        }
        const qreal height = item.ascent() + item.descent();
        if (!(item.width() > 0) || !(height > 0)) {
            return;
        }
        const QTransform transform = painter()->worldTransform();
        const qreal scale = m_pictureScale * std::sqrt(std::abs(transform.determinant()));
        // Glyphs may reach out of their line
        const qreal margin = height / 4;
        const QSizeF size(item.width() + 2 * margin, height + 2 * margin);
        const QSize pixels = (size * scale).toSize();
        if (pixels.isEmpty() || qint64(pixels.width()) * pixels.height() > 32'000'000) {
            return;
        }
        ColorText text;
        text.image = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        text.image.fill(Qt::transparent);
        {
            QPainter p(&text.image);
            p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing
                             | QPainter::SmoothPixmapTransform);
            p.scale(pixels.width() / size.width(), pixels.height() / size.height());
            p.setPen(Qt::red);
            p.drawTextItem(QPointF(margin, margin + item.ascent()), item);
        }
        if (!hasOwnColors(text.image)) {
            return;
        }
        text.rect = QRectF(at - QPointF(margin, margin + item.ascent()), size);
        text.transform = transform;
        if (painter()->hasClipping()) {
            text.clip = painter()->clipPath();
        }
        found.append(std::move(text));
    }

private:
    /// Emoji are in the pictograph planes, or marked as such by a selector, or
    /// among the symbols. Everything else needn't be drawn to be judged.
    static bool mayHaveColor(const QString& text)
    {
        for (const QChar c : text) {
            const char16_t u = c.unicode();
            if (QChar::isHighSurrogate(u) ? (u >= 0xD83C && u <= 0xD83E)
                                          : (u == 0xFE0F || (u >= 0x203C && u <= 0x2BFF)
                                             || u == 0x3030 || u == 0x303D || u == 0x3297
                                             || u == 0x3299)) {
                return true;
            }
        }
        return false;
    }

    /// Ordinary glyphs have the pen's colour, which is red here.
    static bool hasOwnColors(const QImage& image)
    {
        for (int y = 0; y < image.height(); ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                // Premultiplied: a glyph without a colour is (a, a, 0, 0)
                if (qGreen(line[x]) > 8 || qBlue(line[x]) > 8 || qAlpha(line[x]) > qRed(line[x]) + 8) {
                    return true;
                }
            }
        }
        return false;
    }

    const qreal m_pictureScale;
    QBitArray& m_characters;
};

class TextDevice final : public QPaintDevice {
public:
    TextDevice(qreal pictureScale, QBitArray& characters)
        : m_engine(pictureScale, characters) {}
    QPaintEngine* paintEngine() const override { return &m_engine; }
    const QVector<ColorText>& found() const { return m_engine.found; }

protected:
    int metric(PaintDeviceMetric metric) const override
    {
        switch (metric) {
        case PdmWidth:
        case PdmHeight:
        case PdmWidthMM:
        case PdmHeightMM:
            return 1 << 20;
        case PdmDpiX:
        case PdmDpiY:
        case PdmPhysicalDpiX:
        case PdmPhysicalDpiY:
            return 96;
        case PdmDepth:
            return 32;
        case PdmNumColors:
            return 0;
        default:
            return QPaintDevice::metric(metric);  // the pixel ratio: 1
        }
    }

private:
    mutable TextEngine m_engine;
};

/// What render() draws on, turned like the object.
QRectF drawnRect(const InsertedObject& object)
{
    const QPointF centre = object.boundingRect().center();
    QTransform turn;
    turn.translate(centre.x(), centre.y());
    turn.rotate(object.pictureRotation());
    turn.translate(-centre.x(), -centre.y());
    return turn.mapRect(object.pictureBounds());
}

} // namespace

ObjectPdf::ObjectPdf(int dpi)
    : m_pictureScale(qBound(1.0, dpi / 96.0, 8.0))
{
}

ObjectPdf::~ObjectPdf()
{
    if (m_painter.isActive()) {
        m_painter.end();
    }
}

QRectF ObjectPdf::add(const InsertedObject& object)
{
    object.prepareLayout();  // may settle its size
    const QRectF drawn = drawnRect(object);
    if (!object.visible || !(drawn.width() > 0) || !(drawn.height() > 0)) {
        return QRectF();
    }
    // Page sizes are whole points, and 4 units are 3 of them.
    const auto whole = [](qreal length) { return std::ceil(length / 4) * 4; };
    const QRectF rect(drawn.topLeft(), QSizeF(whole(drawn.width()), whole(drawn.height())));

    if (!m_writer) {
        m_buffer.open(QIODevice::WriteOnly);
        m_writer = std::make_unique<QPdfWriter>(&m_buffer);
        m_writer->setResolution(96);  // one pixel is one unit
    }
    m_writer->setPageLayout(QPageLayout(
        QPageSize(rect.size() * 0.75, QPageSize::Point, QString(), QPageSize::ExactMatch),
        QPageLayout::Portrait, QMarginsF(0, 0, 0, 0)));
    const bool ready = m_pages == 0 ? m_painter.begin(m_writer.get()) : m_writer->newPage();
    if (!ready) {
        return QRectF();
    }
    ++m_pages;

    const auto draw = [&](QPainter& painter) {
        painter.save();
        painter.translate(-rect.topLeft());
        object.render(painter, 1.0);
        painter.restore();
    };
    draw(m_painter);

    TextDevice device(m_pictureScale, m_characters);
    {
        QPainter painter(&device);
        draw(painter);
    }
    for (const ColorText& text : device.found()) {
        m_painter.save();
        m_painter.setRenderHint(QPainter::LosslessImageRendering);
        m_painter.setWorldTransform(text.transform);
        if (!text.clip.isEmpty()) {
            m_painter.setClipPath(text.clip);
        }
        m_painter.drawImage(text.rect, text.image);
        m_painter.restore();
    }
    return rect;
}

QByteArray ObjectPdf::finish()
{
    if (m_painter.isActive()) {
        m_painter.end();
    }
    m_writer.reset();
    m_buffer.close();
    return m_data;
}

QByteArray ObjectPdf::correctedToUnicode(const QByteArray& cmap) const
{
    const auto corrected = [this](char16_t c) {
        QString other;
        switch (c) {
        case 0x0009: other = QChar(0x0020); break;  // tab: space
        case 0x00D0: other = QChar(0x0110); break;  // eth: D with stroke
        case 0x2012: other = QChar(0x2013); break;  // figure dash: en dash
        default:
            if (c >= 0x2E80 && c <= 0x2FDF) {  // radicals: the characters
                other = QString(QChar(c)).normalized(QString::NormalizationForm_KC);
            } else if ((c >= 0xFB00 && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFF)) {
                // Ligatures and Arabic letters by their shape: the letters
                return QString(QChar(c)).normalized(QString::NormalizationForm_KC);
            }
        }
        const bool used = other.size() == 1 && m_characters.testBit(other.at(0).unicode());
        return used ? other : QString(QChar(c));
    };

    // Ranges of glyphs, "<0001> <0004> [<4E2D> <2F42> …]" or "<0005> <0009> <0041>"
    QByteArray lines;
    int count = 0;
    const qsizetype begin = cmap.indexOf("beginbfrange");
    const qsizetype end = cmap.lastIndexOf("endbfrange");
    if (begin < 0 || end < begin) {
        return cmap;
    }
    QByteArray table;
    const auto flush = [&]() {
        if (count > 0) {
            table += QByteArray::number(count) + " beginbfchar\n" + lines + "endbfchar\n";
        }
        lines.clear();
        count = 0;
    };
    const auto add = [&](uint glyph, uint character) {
        if (character == 0 || character > 0xFFFF) {
            return;
        }
        lines += '<' + QByteArray::number(glyph, 16).rightJustified(4, '0') + "> <";
        for (const QChar c : corrected(char16_t(character))) {
            lines += QByteArray::number(c.unicode(), 16).rightJustified(4, '0');
        }
        lines += ">\n";
        if (++count == 100) {  // no more are allowed in one block
            flush();
        }
    };
    QVector<uint> numbers;  // of the current range
    bool list = false;
    for (qsizetype i = begin; i < end; ++i) {
        const char c = cmap.at(i);
        if (c == '<') {
            const qsizetype close = cmap.indexOf('>', i);
            if (close < 0) {
                return cmap;
            }
            numbers.append(cmap.mid(i + 1, close - i - 1).toUInt(nullptr, 16));
            i = close;
            if (!list && numbers.size() == 3) {
                for (uint g = numbers[0]; g <= numbers[1] && g <= 0xFFFF; ++g) {
                    add(g, numbers[2] == 0 ? 0 : numbers[2] + (g - numbers[0]));
                }
                numbers.clear();
            }
        } else if (c == '[') {
            list = true;
        } else if (c == ']') {
            for (int n = 2; n < numbers.size(); ++n) {
                add(numbers[0] + uint(n) - 2, numbers[n]);
            }
            numbers.clear();
            list = false;
        } else if (c == 'e' && cmap.mid(i, 10) == "endbfrange") {
            numbers.clear();
        }
    }
    flush();
    // Before the first table there is the number of its lines
    const qsizetype head = cmap.lastIndexOf('\n', begin) + 1;
    const qsizetype tail = end + qsizetype(qstrlen("endbfrange\n"));
    return cmap.left(head) + table + cmap.mid(tail);
}
