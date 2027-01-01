// ============================================================================
// InkTextPdf - the text of handwriting in an exported PDF
// ============================================================================

#include "MuPdfExporterParts.h"

#ifdef SPEEDYNOTE_MUPDF_EXPORT

#include "InkTextPdf.h"

#include <algorithm>
#include <cmath>

using namespace PdfParts;

namespace {

constexpr double kBelow = 0.2;    ///< This part of a line is below the letters that stand on it
constexpr double kWide = 0.5;     ///< Each character, by its height
constexpr int kFirstLarge = 0xD800, kLastLarge = 0xDFFF;

/// A TrueType font with two glyphs, .notdef and one more, on both of which there is nothing.
/// Made with fontTools' FontBuilder: 1000 units, 500 wide, 800 above and 200 below.
const char kFont[] =
    "AAEAAAAKAIAAAwAgT1MvMkT8Q7AAAAEoAAAAYGNtYXAADABzAAABkAAAADRnbHlmAAAAAAAAAcwAAAABaGVhZF8WQOAAAACs"
    "AAAANmhoZWEDIgEuAAAA5AAAACRobXR4AfQAAAAAAYgAAAAGbG9jYQAAAAAAAAHEAAAABm1heHAAAwACAAABCAAAACBuYW1l"
    "AkEOMAAAAdAAAAA+cG9zdAADAAAAAAIQAAAAIAABAAAAAQAATqF0pF8PPPUAAwPoAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAwACAAAAAAAAAAEAAAMg/zgAAAH0AAAAAAAAAAEAAAAAAAAAAAAAAAAAAAABAAEAAAACAAAAAAAAAAAAAgAAAAAAAAAA"
    "AAAAAAAAAAAAAwH0AZAABQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAPz8/PwAA"
    "ACAAIAMg/zgAAAMgAMgAAAAAAAAAAAAAAAAAAAAgAAAB9AAAAAAAAAAAAAIAAAADAAAAFAADAAEAAAAUAAQAIAAAAAQABAAB"
    "AAAAIP//AAAAIP///+EAAQAAAAAAAAAAAAAAAAAAAAAAAAADACoAAwABBAkAAQAGAAAAAwABBAkAAgAOAAYAAwABBAkABgAG"
    "AAAASQBuAGsAUgBlAGcAdQBsAGEAcgAAAAMAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=";

} // namespace

QVector<InkTextPdf::Word> InkTextPdf::wordsOf(const QVector<InkLine>& lines, const QPointF& origin)
{
    QVector<Word> words;
    for (const InkLine& line : lines) {
        const double k = 1 / std::sqrt(1 + line.slope * line.slope);
        const double height = line.bottom - line.top;
        const double level = line.bottom - height * kBelow;
        const auto at = [&](double x) {
            return origin + line.at + QPointF(x - line.slope * level, line.slope * x + level) * k;
        };
        for (qsizetype i = 0; i < line.words.size(); ++i) {
            const InkWord& word = line.words[i];
            const QString text = word.text.trimmed();
            if (text.isEmpty() || word.to <= word.from || height <= 0) {
                continue;
            }
            words.append({text, at(word.from), at(word.to), height});
            // Or some viewers put them together, and the next line to this one
            const bool isLast = i + 1 == line.words.size();
            if (isLast || InkText::isApart(word.text, line.words[i + 1].text)) {
                const double next = isLast ? word.to : line.words[i + 1].from;
                words.append({QStringLiteral(" "), at(word.to), at(std::max(next, word.to + height * 0.05)), height});
            }
        }
    }
    return words;
}

QByteArray InkTextPdf::codesOf(const QString& text)
{
    QByteArray codes;
    const auto add = [&](int code) { codes += QByteArray::number(code, 16).rightJustified(4, '0'); };
    for (const char32_t c : text.toStdU32String()) {
        if (c < 0x10000) {
            add(c >= char32_t(kFirstLarge) && c <= char32_t(kLastLarge) ? 0xFFFD : int(c));
            continue;
        }
        auto known = m_large.constFind(c);
        if (known == m_large.cend()) {
            if (kFirstLarge + m_large.size() > kLastLarge) {
                add(0xFFFD);
                continue;
            }
            known = m_large.insert(c, kFirstLarge + int(m_large.size()));
        }
        add(*known);
    }
    return codes;
}

QByteArray InkTextPdf::operators(const QVector<Word>& words, const QTransform& toPage)
{
    QByteArray out;
    const auto exact = [](double value) { return QByteArray::number(value, 'f', 6) + ' '; };
    for (const Word& word : words) {
        const QPointF from = toPage.map(word.from), along = toPage.map(word.to) - from;
        const double length = std::hypot(along.x(), along.y());
        const double size = word.height * std::abs(toPage.m11());
        if (!(length > 0) || !(size > 0)) {
            continue;
        }
        const QByteArray codes = codesOf(word.text);
        const double usual = double(codes.size() / 4) * kWide * size;
        const double x = along.x() / length, y = along.y() / length;
        out += "/InkText " + operands({size}) + "Tf " + operands({length / usual * 100}) + "Tz "
            + exact(x) + exact(y) + exact(-y) + exact(x) + operands({from.x(), from.y()}) + "Tm <" + codes + "> Tj\n";
    }
    return out.isEmpty() ? out : "q\nBT\n3 Tr\n" + out + "ET\nQ\n";  // 3: neither filled nor outlined
}

void InkTextPdf::addTo(fz_context* ctx, pdf_document* doc, pdf_obj* resources)
{
    if (m_font == 0) {
        pdf_obj* font = pdf_add_object_drop(ctx, doc, pdf_new_dict(ctx, doc, 6));
        m_font = pdf_to_num(ctx, font);
        pdf_drop_obj(ctx, font);
    }
    addResource(ctx, doc, resources, PDF_NAME(Font), "InkText", pdf_new_indirect(ctx, doc, m_font, 0));
}

void InkTextPdf::finish(fz_context* ctx, pdf_document* doc, PdfStreams& streams)
{
    if (m_font == 0) {
        return;
    }
    const auto add = [&](const QByteArray& content) {
        pdf_obj* object = pdf_add_object_drop(ctx, doc, pdf_new_dict(ctx, doc, 2));
        const int number = pdf_to_num(ctx, object);
        pdf_drop_obj(ctx, object);
        pdf_obj* stream = pdf_new_indirect(ctx, doc, number, 0);
        fz_try(ctx) {
            streams.set(stream, content);
        }
        fz_always(ctx) {
            pdf_drop_obj(ctx, stream);
        }
        fz_catch(ctx) {
            fz_rethrow(ctx);
        }
        return number;
    };
    const auto put = [&](pdf_obj* in, pdf_obj* key, int number) {
        pdf_dict_put_drop(ctx, in, key, pdf_new_indirect(ctx, doc, number, 0));
    };

    // Which characters they are. Most are their own code
    const auto hex = [](int code) { return QByteArray::number(code, 16).rightJustified(4, '0'); };
    QByteArray map = "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
                     "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
                     "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n"
                     "1 begincodespacerange\n<0000> <ffff>\nendcodespacerange\n";
    QVector<int> rows;  // a range may not go over a change of the first byte, and 100 may be in a list
    for (int row = 0; row < 256; ++row) {
        if (row < (kFirstLarge >> 8) || row > (kLastLarge >> 8)) {
            rows.append(row << 8);
        }
    }
    for (qsizetype i = 0; i < rows.size(); i += 100) {
        const qsizetype count = std::min<qsizetype>(100, rows.size() - i);
        map += QByteArray::number(count) + " beginbfrange\n";
        for (qsizetype k = i; k < i + count; ++k) {
            map += '<' + hex(rows[k]) + "> <" + hex(rows[k] + 255) + "> <" + hex(rows[k]) + ">\n";
        }
        map += "endbfrange\n";
    }
    QVector<std::pair<int, char32_t>> large;
    for (auto it = m_large.cbegin(); it != m_large.cend(); ++it) {
        large.append({*it, it.key()});
    }
    std::sort(large.begin(), large.end());
    for (qsizetype i = 0; i < large.size(); i += 100) {
        const qsizetype count = std::min<qsizetype>(100, large.size() - i);
        map += QByteArray::number(count) + " beginbfchar\n";
        for (qsizetype k = i; k < i + count; ++k) {
            map += '<' + hex(large[k].first) + "> <" + hex(QChar::highSurrogate(large[k].second))
                + hex(QChar::lowSurrogate(large[k].second)) + ">\n";
        }
        map += "endbfchar\n";
    }
    map += "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";

    const QByteArray file = QByteArray::fromBase64(kFont);
    const int fontFile = add(file);
    const int toUnicode = add(map);
    const int glyphs = add(QByteArray("\0\1", 2).repeated(65536));  // all are the empty one

    pdf_obj* font = nullptr;
    pdf_obj* ofFile = nullptr;
    fz_var(font);
    fz_var(ofFile);
    fz_try(ctx) {
        ofFile = pdf_new_indirect(ctx, doc, fontFile, 0);
        pdf_dict_put_int(ctx, ofFile, PDF_NAME(Length1), file.size());

        font = pdf_new_indirect(ctx, doc, m_font, 0);
        pdf_dict_put(ctx, font, PDF_NAME(Type), PDF_NAME(Font));
        pdf_dict_put(ctx, font, PDF_NAME(Subtype), PDF_NAME(Type0));
        pdf_dict_put_name(ctx, font, PDF_NAME(BaseFont), "Ink");
        pdf_dict_put_name(ctx, font, PDF_NAME(Encoding), "Identity-H");
        put(font, PDF_NAME(ToUnicode), toUnicode);
        pdf_obj* inside = pdf_array_push_dict(ctx, pdf_dict_put_array(ctx, font, PDF_NAME(DescendantFonts), 1), 8);
        pdf_dict_put(ctx, inside, PDF_NAME(Type), PDF_NAME(Font));
        pdf_dict_put(ctx, inside, PDF_NAME(Subtype), PDF_NAME(CIDFontType2));
        pdf_dict_put_name(ctx, inside, PDF_NAME(BaseFont), "Ink");
        pdf_obj* system = pdf_dict_put_dict(ctx, inside, PDF_NAME(CIDSystemInfo), 3);
        pdf_dict_put_text_string(ctx, system, PDF_NAME(Registry), "Adobe");
        pdf_dict_put_text_string(ctx, system, PDF_NAME(Ordering), "Identity");
        pdf_dict_put_int(ctx, system, PDF_NAME(Supplement), 0);
        pdf_dict_put_int(ctx, inside, PDF_NAME(DW), int(1000 * kWide));
        put(inside, PDF_NAME(CIDToGIDMap), glyphs);
        pdf_obj* look = pdf_dict_put_dict(ctx, inside, PDF_NAME(FontDescriptor), 10);
        pdf_dict_put(ctx, look, PDF_NAME(Type), PDF_NAME(FontDescriptor));
        pdf_dict_put_name(ctx, look, PDF_NAME(FontName), "Ink");
        pdf_dict_put_int(ctx, look, PDF_NAME(Flags), 4);  // other characters than Latin
        pdf_dict_put_rect(ctx, look, PDF_NAME(FontBBox), fz_make_rect(0, float(-1000 * kBelow), float(1000 * kWide), float(1000 * (1 - kBelow))));
        pdf_dict_put_int(ctx, look, PDF_NAME(ItalicAngle), 0);
        pdf_dict_put_int(ctx, look, PDF_NAME(Ascent), int(1000 * (1 - kBelow)));
        pdf_dict_put_int(ctx, look, PDF_NAME(Descent), int(-1000 * kBelow));
        pdf_dict_put_int(ctx, look, PDF_NAME(CapHeight), int(1000 * (1 - kBelow)));
        pdf_dict_put_int(ctx, look, PDF_NAME(StemV), 80);
        put(look, PDF_NAME(FontFile2), fontFile);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, font);
        pdf_drop_obj(ctx, ofFile);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

#endif // SPEEDYNOTE_MUPDF_EXPORT
