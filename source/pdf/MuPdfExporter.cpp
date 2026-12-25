// ============================================================================
// MuPdfExporter - PDF Export Engine using MuPDF
// ============================================================================

#include "MuPdfExporter.h"

#ifdef SPEEDYNOTE_MUPDF_EXPORT

#include "MuPdfLocks.h"
#include "ObjectPdf.h"

#include "../core/DarkModeUtils.h"
#include "../core/Document.h"
#include "../core/MarkdownNote.h"
#include "../core/Page.h"
#include "../core/PageBackground.h"
#include "../layers/VectorLayer.h"
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"
#include "../objects/UnknownObject.h"

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <QBuffer>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QTransform>
#include <QUrl>

#include <algorithm> // for std::sort
#include <cmath>     // for cosf, sinf, M_PI
#include <functional> // OUT2: std::function for the outline export-index resolver
#include <map>
#include <unordered_map> // OUT2: notebook-page -> export-index lookup
#include <vector>    // for content stream tokenizer

// Forward declarations for static helper functions defined later in this file
// OUT2: build the exported bookmark tree from Document::aggregatedOutline() so the
// export matches the on-screen panel exactly (multi-source grouped roots,
// span-coverage pruning, floor-redirected destinations). exportIndexOf() maps an
// item to its 0-based output page, or -1 for a destination-less header/inert entry.
static pdf_obj* buildAggregatedOutline(fz_context* ctx, pdf_document* outputDoc,
                                       const QVector<PdfOutlineItem>& items,
                                       const std::function<int(const PdfOutlineItem&)>& exportIndexOf);
/**
 * @brief Scale factor from SpeedyNote units (96 DPI) to PDF points (72 DPI).
 * 
 * PDF points are 1/72 inch, SpeedyNote uses 96 pixels per inch.
 * Scale = 72/96 = 0.75
 */
static constexpr float SN_TO_PDF_SCALE = 72.0f / 96.0f;

// ============================================================================
// Content streams
// ============================================================================

namespace {

/**
 * @brief Append a number and a space: up to four decimals, always with a point.
 *
 * Never printf(): it follows the system's language, and a decimal comma makes
 * a page that other programs show empty (#393).
 */
void appendNumber(QByteArray& out, double value)
{
    if (!(std::abs(value) < 1e12)) {
        value = 0.0;  // not a number, or no place on any page
    }
    const qint64 scaled = std::llround(value * 10000.0);
    quint64 digits = scaled < 0 ? quint64(-scaled) : quint64(scaled);
    char text[24];
    char* const end = text + sizeof(text);
    char* p = end;
    int decimals = 4;
    while (decimals > 0 && digits % 10 == 0) {
        digits /= 10;
        --decimals;
    }
    if (decimals > 0) {
        for (; decimals > 0; --decimals, digits /= 10) {
            *--p = char('0' + digits % 10);
        }
        *--p = '.';
    }
    do {
        *--p = char('0' + digits % 10);
        digits /= 10;
    } while (digits > 0);
    if (scaled < 0) {
        *--p = '-';
    }
    out.append(p, int(end - p));
    out.append(' ');
}

QByteArray operands(std::initializer_list<qreal> values)
{
    QByteArray out;
    for (const qreal v : values) {
        appendNumber(out, v);
    }
    return out;
}

QByteArray colorOperands(const QColor& c)
{
    return operands({c.redF(), c.greenF(), c.blueF()});
}

QByteArray matrixOperator(const QTransform& m)
{
    // The scale and the turn need more decimals than a place on the page
    QByteArray out;
    for (const qreal v : {m.m11(), m.m12(), m.m21(), m.m22()}) {
        out += QByteArray::number(v, 'f', 6) + ' ';
    }
    return out + operands({m.dx(), m.dy()}) + "cm\n";
}

/// Page units (96 per inch, y downwards) to PDF points (72, upwards).
QTransform toPdfSpace(qreal pageHeightSn)
{
    return QTransform(SN_TO_PDF_SCALE, 0, 0, -SN_TO_PDF_SCALE, 0, pageHeightSn * SN_TO_PDF_SCALE);
}

} // namespace

// ============================================================================
// Content Stream Color Rewriting (for vector-preserving dark mode export)
// ============================================================================

namespace {

// How many color operands a given color space requires for sc/SC/scn/SCN.
// Returns -1 if unknown (leave the color unchanged).
static int colorSpaceComponentCount(fz_context* ctx, pdf_obj* csObj)
{
    if (!csObj) return -1;

    if (pdf_name_eq(ctx, csObj, PDF_NAME(DeviceGray)) ||
        pdf_name_eq(ctx, csObj, PDF_NAME(CalGray)))
        return 1;
    if (pdf_name_eq(ctx, csObj, PDF_NAME(DeviceRGB)) ||
        pdf_name_eq(ctx, csObj, PDF_NAME(CalRGB)))
        return 3;
    if (pdf_name_eq(ctx, csObj, PDF_NAME(DeviceCMYK)))
        return 4;

    // Array form: [/ICCBased <stream>], [/CalGray ...], etc.
    if (pdf_is_array(ctx, csObj)) {
        pdf_obj* csName = pdf_array_get(ctx, csObj, 0);
        if (pdf_name_eq(ctx, csName, PDF_NAME(DeviceGray)) ||
            pdf_name_eq(ctx, csName, PDF_NAME(CalGray)))
            return 1;
        if (pdf_name_eq(ctx, csName, PDF_NAME(DeviceRGB)) ||
            pdf_name_eq(ctx, csName, PDF_NAME(CalRGB)))
            return 3;
        if (pdf_name_eq(ctx, csName, PDF_NAME(DeviceCMYK)))
            return 4;
        if (pdf_name_eq(ctx, csName, PDF_NAME(ICCBased))) {
            pdf_obj* profile = pdf_array_get(ctx, csObj, 1);
            if (profile) {
                int n = pdf_dict_get_int(ctx, profile, PDF_NAME(N));
                if (n >= 1 && n <= 4) return n;
            }
        }
    }
    return -1;
}

// Resolve a color space name to its definition in Resources/ColorSpace.
static pdf_obj* resolveColorSpace(fz_context* ctx, pdf_obj* resources, const char* name)
{
    if (!resources || !name) return nullptr;

    // Check for built-in names first
    if (strcmp(name, "DeviceGray") == 0 || strcmp(name, "G") == 0)
        return PDF_NAME(DeviceGray);
    if (strcmp(name, "DeviceRGB") == 0 || strcmp(name, "RGB") == 0)
        return PDF_NAME(DeviceRGB);
    if (strcmp(name, "DeviceCMYK") == 0 || strcmp(name, "CMYK") == 0)
        return PDF_NAME(DeviceCMYK);

    pdf_obj* csDict = pdf_dict_get(ctx, resources, PDF_NAME(ColorSpace));
    if (!csDict) return nullptr;

    pdf_obj* nameObj = pdf_new_name(ctx, name);
    pdf_obj* result = pdf_dict_get(ctx, csDict, nameObj);
    pdf_drop_obj(ctx, nameObj);
    return result;
}

// Invert a grayscale value (0..1).
static inline float invertGray(float g)
{
    return 1.0f - std::clamp(g, 0.0f, 1.0f);
}

// Invert an RGB triplet via HSL lightness inversion.
static void invertRgbHsl(float& r, float& g, float& b)
{
    QColor c = QColor::fromRgbF(std::clamp(r, 0.0f, 1.0f),
                                std::clamp(g, 0.0f, 1.0f),
                                std::clamp(b, 0.0f, 1.0f));
    QColor inv = DarkModeUtils::invertColorLightness(c);
    r = static_cast<float>(inv.redF());
    g = static_cast<float>(inv.greenF());
    b = static_cast<float>(inv.blueF());
}

// Invert a CMYK quadruplet via RGB HSL round-trip.
static void invertCmykHsl(float& c, float& m, float& y, float& k)
{
    // CMYK to RGB (simple formula, adequate for display-intent inversion)
    float r = (1.0f - c) * (1.0f - k);
    float g = (1.0f - m) * (1.0f - k);
    float b = (1.0f - y) * (1.0f - k);
    invertRgbHsl(r, g, b);
    // RGB back to CMYK
    float kk = 1.0f - std::max({r, g, b});
    if (kk >= 1.0f) {
        c = m = y = 0.0f;
        k = 1.0f;
    } else {
        c = (1.0f - r - kk) / (1.0f - kk);
        m = (1.0f - g - kk) / (1.0f - kk);
        y = (1.0f - b - kk) / (1.0f - kk);
        k = kk;
    }
}

// A simple token from a PDF content stream.
struct CsToken {
    enum Type { Number, Name, LiteralString, HexString, Operator, Other };
    Type type;
    QByteArray raw;       // original bytes exactly as they appeared
    float numericValue;   // valid when type == Number
};

// Tokenize a PDF content stream into a list of tokens.
// This is intentionally minimal: it recognises numbers, names, strings,
// operators, and inline images (BI...ID...EI) which are preserved verbatim.
static std::vector<CsToken> tokenizeContentStream(const unsigned char* data, size_t len)
{
    std::vector<CsToken> tokens;
    tokens.reserve(len / 4);

    size_t i = 0;
    auto skipWhitespace = [&]() {
        while (i < len) {
            unsigned char ch = data[i];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\0' || ch == '\f')
                ++i;
            else if (ch == '%') {
                // Skip comment to end of line
                while (i < len && data[i] != '\n' && data[i] != '\r') ++i;
            } else break;
        }
    };

    while (i < len) {
        skipWhitespace();
        if (i >= len) break;

        unsigned char ch = data[i];

        // Number: optional sign, digits, optional decimal point
        if (ch == '+' || ch == '-' || ch == '.' || (ch >= '0' && ch <= '9')) {
            size_t start = i;
            if (ch == '+' || ch == '-') ++i;
            bool hasDot = false;
            while (i < len) {
                unsigned char c = data[i];
                if (c >= '0' && c <= '9') { ++i; continue; }
                if (c == '.' && !hasDot) { hasDot = true; ++i; continue; }
                break;
            }
            if (i == start || (i == start + 1 && (data[start] == '+' || data[start] == '-'))) {
                // Not a valid number (lone sign) — treat as operator
                CsToken tok;
                tok.type = CsToken::Operator;
                tok.raw = QByteArray(reinterpret_cast<const char*>(data + start), static_cast<int>(i - start));
                tok.numericValue = 0;
                tokens.push_back(tok);
                continue;
            }
            CsToken tok;
            tok.type = CsToken::Number;
            tok.raw = QByteArray(reinterpret_cast<const char*>(data + start), static_cast<int>(i - start));
            tok.numericValue = tok.raw.toFloat();
            tokens.push_back(tok);
            continue;
        }

        // Name: /SomeName
        if (ch == '/') {
            size_t start = i;
            ++i;
            while (i < len) {
                unsigned char c = data[i];
                if (c <= ' ' || c == '/' || c == '(' || c == ')' || c == '<' || c == '>' ||
                    c == '[' || c == ']' || c == '{' || c == '}' || c == '%')
                    break;
                ++i;
            }
            CsToken tok;
            tok.type = CsToken::Name;
            tok.raw = QByteArray(reinterpret_cast<const char*>(data + start), static_cast<int>(i - start));
            tok.numericValue = 0;
            tokens.push_back(tok);
            continue;
        }

        // Literal string: (...)
        if (ch == '(') {
            size_t start = i;
            ++i;
            int depth = 1;
            while (i < len && depth > 0) {
                if (data[i] == '\\') { i = std::min(i + 2, len); continue; }
                if (data[i] == '(') ++depth;
                else if (data[i] == ')') --depth;
                ++i;
            }
            CsToken tok;
            tok.type = CsToken::LiteralString;
            tok.raw = QByteArray(reinterpret_cast<const char*>(data + start), static_cast<int>(i - start));
            tok.numericValue = 0;
            tokens.push_back(tok);
            continue;
        }

        // Hex string: <...>  (but not dictionary << >>)
        if (ch == '<' && (i + 1 >= len || data[i + 1] != '<')) {
            size_t start = i;
            ++i;
            while (i < len && data[i] != '>') ++i;
            if (i < len) ++i; // consume '>'
            CsToken tok;
            tok.type = CsToken::HexString;
            tok.raw = QByteArray(reinterpret_cast<const char*>(data + start), static_cast<int>(i - start));
            tok.numericValue = 0;
            tokens.push_back(tok);
            continue;
        }

        // Dictionary delimiters << >> and array delimiters [ ]
        if ((ch == '<' && i + 1 < len && data[i + 1] == '<') ||
            (ch == '>' && i + 1 < len && data[i + 1] == '>')) {
            CsToken tok;
            tok.type = CsToken::Other;
            tok.raw = QByteArray(reinterpret_cast<const char*>(data + i), 2);
            tok.numericValue = 0;
            tokens.push_back(tok);
            i += 2;
            continue;
        }
        if (ch == '[' || ch == ']' || ch == '>' || ch == '{' || ch == '}') {
            CsToken tok;
            tok.type = CsToken::Other;
            tok.raw = QByteArray(reinterpret_cast<const char*>(data + i), 1);
            tok.numericValue = 0;
            tokens.push_back(tok);
            ++i;
            continue;
        }

        // Operator or keyword (alphabetic sequence, possibly with *)
        {
            size_t start = i;
            while (i < len) {
                unsigned char c = data[i];
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    c == '\'' || c == '"' || c == '*')
                    ++i;
                else break;
            }
            if (i == start) {
                // Unknown byte, skip it
                ++i;
                continue;
            }
            CsToken tok;
            tok.type = CsToken::Operator;
            tok.raw = QByteArray(reinterpret_cast<const char*>(data + start), static_cast<int>(i - start));
            tok.numericValue = 0;

            // Handle inline images: BI <key-value pairs> ID <binary data> EI
            if (tok.raw == "BI") {
                // Scan forward to find "ID" operator, then binary data until "EI"
                size_t biStart = start;
                // Find ID: scan tokens until we hit the ID keyword
                while (i < len) {
                    skipWhitespace();
                    if (i >= len) break;
                    if (i + 1 < len && data[i] == 'I' && data[i + 1] == 'D') {
                        i += 2;
                        if (i < len && (data[i] == ' ' || data[i] == '\n' ||
                                        data[i] == '\r' || data[i] == '\t'))
                            ++i;
                        break;
                    }
                    // Skip this token (key or value)
                    size_t tokenStart = i;
                    if (data[i] == '/') {
                        ++i;
                        while (i < len && data[i] > ' ' && data[i] != '/' && data[i] != '(' &&
                               data[i] != ')' && data[i] != '<' && data[i] != '>' &&
                               data[i] != '[' && data[i] != ']') ++i;
                    } else if (data[i] == '(') {
                        ++i;
                        int d = 1;
                        while (i < len && d > 0) {
                            if (data[i] == '\\') { i = std::min(i + 2, len); continue; }
                            if (data[i] == '(') ++d;
                            else if (data[i] == ')') --d;
                            ++i;
                        }
                    } else if (data[i] == '<') {
                        ++i;
                        while (i < len && data[i] != '>') ++i;
                        if (i < len) ++i;
                    } else if (data[i] == '[') {
                        ++i;
                        while (i < len && data[i] != ']') ++i;
                        if (i < len) ++i;
                    } else {
                        while (i < len && data[i] > ' ' && data[i] != '/' && data[i] != '(' &&
                               data[i] != '<' && data[i] != '[') ++i;
                    }
                    if (i == tokenStart) ++i; // safety: always advance
                }
                // Now scan for EI (must be preceded by whitespace and followed by whitespace/EOF)
                while (i < len) {
                    if (i + 1 < len && data[i] == 'E' && data[i + 1] == 'I') {
                        bool prevWs = (i > 0 && (data[i - 1] == ' ' || data[i - 1] == '\n' ||
                                                  data[i - 1] == '\r' || data[i - 1] == '\t'));
                        bool nextWs = (i + 2 >= len || data[i + 2] == ' ' || data[i + 2] == '\n' ||
                                       data[i + 2] == '\r' || data[i + 2] == '\t' ||
                                       data[i + 2] == '%');
                        if (prevWs && nextWs) {
                            i += 2; // consume EI
                            break;
                        }
                    }
                    ++i;
                }
                // Capture the entire BI...EI block as one opaque token
                tok.raw = QByteArray(reinterpret_cast<const char*>(data + biStart), static_cast<int>(i - biStart));
            }

            tokens.push_back(tok);
        }
    }
    return tokens;
}

// Rewrite color operators in a tokenized content stream with HSL lightness inversion.
// Uses a pending-operand approach: number tokens are buffered until we see an
// operator, then either written with inverted values (color op) or verbatim.
// Writes into the caller-provided fz_buffer (which must already be allocated).
static void rewriteContentStreamColors(fz_context* ctx, pdf_obj* resources,
                                       const unsigned char* data, size_t len,
                                       fz_buffer* out)
{
    std::vector<CsToken> tokens = tokenizeContentStream(data, len);

    int fillComponents = -1;
    int strokeComponents = -1;

    // The space after it is part of the number
    auto writeFloat = [&](float v) {
        QByteArray number;
        appendNumber(number, v);
        fz_append_data(ctx, out, number.constData(), size_t(number.size()));
    };

    // Flush a token to the output exactly as it appeared
    auto writeToken = [&](const CsToken& t) {
        fz_append_data(ctx, out, reinterpret_cast<const unsigned char*>(t.raw.constData()),
                       t.raw.size());
    };

    // Pending operand stack: indices into the tokens array
    std::vector<size_t> pending;

    auto flushPending = [&]() {
        for (size_t idx : pending) {
            writeToken(tokens[idx]);
            fz_append_byte(ctx, out, ' ');
        }
        pending.clear();
    };

    for (size_t ti = 0; ti < tokens.size(); ++ti) {
        const CsToken& tok = tokens[ti];

        // Accumulate numbers on the pending stack
        if (tok.type == CsToken::Number) {
            pending.push_back(ti);
            continue;
        }

        // Non-operator, non-number tokens: flush pending, write this token
        if (tok.type != CsToken::Operator) {
            flushPending();
            writeToken(tok);
            fz_append_byte(ctx, out, ' ');
            continue;
        }

        // --- Operator token ---

        // Color space tracking: cs / CS
        if (tok.raw == "cs" || tok.raw == "CS") {
            // The last pending token should be a name; but names aren't numbers,
            // so look at the token just before us in the original stream.
            // Actually, the /Name token was already flushed (it's not a Number).
            // We just need to extract the color space name from it.
            if (ti >= 1 && tokens[ti - 1].type == CsToken::Name) {
                const char* csNameStr = tokens[ti - 1].raw.constData() + 1;
                pdf_obj* csObj = resolveColorSpace(ctx, resources, csNameStr);
                int n = colorSpaceComponentCount(ctx, csObj);
                if (tok.raw == "cs") fillComponents = n;
                else strokeComponents = n;
            }
            flushPending();
            writeToken(tok);
            fz_append_byte(ctx, out, '\n');
            continue;
        }

        // DeviceGray: g / G (1 number operand)
        if ((tok.raw == "g" || tok.raw == "G") && pending.size() >= 1) {
            size_t last = pending.size() - 1;
            float gray = tokens[pending[last]].numericValue;
            gray = invertGray(gray);

            // Write all pending except the last one verbatim
            for (size_t j = 0; j < last; ++j) {
                writeToken(tokens[pending[j]]);
                fz_append_byte(ctx, out, ' ');
            }
            pending.clear();
            writeFloat(gray);
            writeToken(tok);
            fz_append_byte(ctx, out, '\n');
            if (tok.raw == "g") fillComponents = 1;
            else strokeComponents = 1;
            continue;
        }

        // DeviceRGB: rg / RG (3 number operands)
        if ((tok.raw == "rg" || tok.raw == "RG") && pending.size() >= 3) {
            size_t base = pending.size() - 3;
            float r = tokens[pending[base]].numericValue;
            float g = tokens[pending[base + 1]].numericValue;
            float b = tokens[pending[base + 2]].numericValue;
            invertRgbHsl(r, g, b);

            for (size_t j = 0; j < base; ++j) {
                writeToken(tokens[pending[j]]);
                fz_append_byte(ctx, out, ' ');
            }
            pending.clear();
            writeFloat(r);
            writeFloat(g);
            writeFloat(b);
            writeToken(tok);
            fz_append_byte(ctx, out, '\n');
            if (tok.raw == "rg") fillComponents = 3;
            else strokeComponents = 3;
            continue;
        }

        // DeviceCMYK: k / K (4 number operands)
        if ((tok.raw == "k" || tok.raw == "K") && pending.size() >= 4) {
            size_t base = pending.size() - 4;
            float c = tokens[pending[base]].numericValue;
            float m = tokens[pending[base + 1]].numericValue;
            float y = tokens[pending[base + 2]].numericValue;
            float kk = tokens[pending[base + 3]].numericValue;
            invertCmykHsl(c, m, y, kk);

            for (size_t j = 0; j < base; ++j) {
                writeToken(tokens[pending[j]]);
                fz_append_byte(ctx, out, ' ');
            }
            pending.clear();
            writeFloat(c);
            writeFloat(m);
            writeFloat(y);
            writeFloat(kk);
            writeToken(tok);
            fz_append_byte(ctx, out, '\n');
            if (tok.raw == "k") fillComponents = 4;
            else strokeComponents = 4;
            continue;
        }

        // Generic color: sc / SC / scn / SCN
        if (tok.raw == "sc" || tok.raw == "SC" || tok.raw == "scn" || tok.raw == "SCN") {
            bool isFill = (tok.raw == "sc" || tok.raw == "scn");
            int nComp = isFill ? fillComponents : strokeComponents;

            // For scn/SCN, the last operand might be a pattern name (not in pending)
            // If the token immediately before the operator is a Name, skip inversion.
            bool hasPatternName = false;
            if ((tok.raw == "scn" || tok.raw == "SCN") && ti >= 1 &&
                tokens[ti - 1].type == CsToken::Name) {
                hasPatternName = true;
            }

            if (nComp > 0 && !hasPatternName &&
                pending.size() >= static_cast<size_t>(nComp)) {
                size_t base = pending.size() - static_cast<size_t>(nComp);

                std::vector<float> vals(nComp);
                for (int j = 0; j < nComp; ++j)
                    vals[j] = tokens[pending[base + j]].numericValue;

                if (nComp == 1) vals[0] = invertGray(vals[0]);
                else if (nComp == 3) invertRgbHsl(vals[0], vals[1], vals[2]);
                else if (nComp == 4) invertCmykHsl(vals[0], vals[1], vals[2], vals[3]);

                for (size_t j = 0; j < base; ++j) {
                    writeToken(tokens[pending[j]]);
                    fz_append_byte(ctx, out, ' ');
                }
                pending.clear();
                for (int j = 0; j < nComp; ++j) {
                    writeFloat(vals[j]);
                }
                writeToken(tok);
                fz_append_byte(ctx, out, '\n');
                continue;
            }
        }

        // Default: flush pending as-is, write operator
        flushPending();
        writeToken(tok);
        fz_append_byte(ctx, out, '\n');
    }

    // Flush any remaining pending tokens (shouldn't normally happen)
    flushPending();
}

// Recursively invert colors in a Form XObject and its child Form XObjects.
// Image XObjects (/Subtype /Image) are left untouched.
// For the top-level XObject (isRoot=true), a dark background fill and
// inverted default colors are prepended to handle the implicit white
// page background and the default black graphics state.
static void invertXObjectColors(fz_context* ctx, pdf_document* doc, pdf_obj* xobj,
                                QSet<int>& visited, bool isRoot = false)
{
    if (!xobj) return;

    int objNum = pdf_to_num(ctx, xobj);
    if (objNum == 0 || visited.contains(objNum)) return;
    visited.insert(objNum);

    // Only process Form XObjects
    pdf_obj* subtype = pdf_dict_get(ctx, xobj, PDF_NAME(Subtype));
    if (!pdf_name_eq(ctx, subtype, PDF_NAME(Form))) return;

    pdf_obj* resources = pdf_dict_get(ctx, xobj, PDF_NAME(Resources));

    // Load, rewrite, and store the content stream
    fz_buffer* contentBuf = nullptr;
    fz_buffer* rewritten = nullptr;
    fz_buffer* finalBuf = nullptr;
    fz_try(ctx) {
        contentBuf = pdf_load_stream(ctx, xobj);
        if (contentBuf) {
            unsigned char* data = nullptr;
            size_t dataLen = fz_buffer_storage(ctx, contentBuf, &data);
            if (data && dataLen > 0) {
                rewritten = fz_new_buffer(ctx, dataLen + dataLen / 8 + 256);
                rewriteContentStreamColors(ctx, resources, data, dataLen, rewritten);

                if (isRoot) {
                    // Prepend dark background fill and inverted default colors.
                    // PDF's implicit page background is white and the default
                    // graphics state uses black (0) for both fill and stroke.
                    // Neither appears as an explicit color operator, so the
                    // rewriter cannot invert them. We fix this by:
                    //  1. Filling the BBox with black (inverted white background).
                    //  2. Setting fill/stroke to 1 (inverted default black).
                    pdf_obj* bboxObj = pdf_dict_get(ctx, xobj, PDF_NAME(BBox));
                    fz_rect bbox = bboxObj ? pdf_to_rect(ctx, bboxObj) : fz_make_rect(0, 0, 612, 792);
                    const QByteArray preamble = "q\n0 g\n"
                        + operands({bbox.x0, bbox.y0, bbox.x1 - bbox.x0, bbox.y1 - bbox.y0})
                        + "re f\nQ\n1 g 1 G 1 1 1 rg 1 1 1 RG\n";

                    finalBuf = fz_new_buffer(ctx, 256 + fz_buffer_storage(ctx, rewritten, nullptr));
                    fz_append_data(ctx, finalBuf, preamble.constData(), size_t(preamble.size()));

                    unsigned char* rwData = nullptr;
                    size_t rwLen = fz_buffer_storage(ctx, rewritten, &rwData);
                    fz_append_data(ctx, finalBuf, rwData, rwLen);

                    pdf_update_stream(ctx, doc, xobj, finalBuf, 0);
                } else {
                    pdf_update_stream(ctx, doc, xobj, rewritten, 0);
                }
            }
        }
    }
    fz_always(ctx) {
        if (contentBuf) fz_drop_buffer(ctx, contentBuf);
        if (rewritten) fz_drop_buffer(ctx, rewritten);
        if (finalBuf) fz_drop_buffer(ctx, finalBuf);
    }
    fz_catch(ctx) {
        qWarning() << "[MuPdfExporter] invertXObjectColors: failed to rewrite stream for obj"
                   << objNum << ":" << fz_caught_message(ctx);
        return;
    }

    // Recurse into child Form XObjects
    if (resources) {
        pdf_obj* xobjDict = pdf_dict_get(ctx, resources, PDF_NAME(XObject));
        if (xobjDict) {
            int n = pdf_dict_len(ctx, xobjDict);
            for (int i = 0; i < n; ++i) {
                pdf_obj* child = pdf_dict_get_val(ctx, xobjDict, i);
                if (!child) continue;
                pdf_obj* childSubtype = pdf_dict_get(ctx, child, PDF_NAME(Subtype));
                if (pdf_name_eq(ctx, childSubtype, PDF_NAME(Form))) {
                    invertXObjectColors(ctx, doc, child, visited);
                }
            }
        }
    }
}

} // anonymous namespace

// ============================================================================
// Construction / Destruction
// ============================================================================

MuPdfExporter::MuPdfExporter(QObject* parent)
    : QObject(parent)
{
}

MuPdfExporter::~MuPdfExporter()
{
    cleanup();
}

// ============================================================================
// Public API
// ============================================================================

void MuPdfExporter::setDocument(Document* document)
{
    m_document = document;
}

PdfExportResult MuPdfExporter::exportPdf(const PdfExportOptions& options)
{
    PdfExportResult result;
    
    // Validate inputs
    if (!m_document) {
        result.errorMessage = tr("No document set for export");
        emit exportFailed(result.errorMessage);
        return result;
    }
    
    if (options.outputPath.isEmpty()) {
        result.errorMessage = tr("No output path specified");
        emit exportFailed(result.errorMessage);
        return result;
    }
    
    // Parse page range
    QVector<int> pageIndices = parsePageRange(options.pageRange, m_document->pageCount());
    if (pageIndices.isEmpty()) {
        result.errorMessage = tr("Invalid page range");
        emit exportFailed(result.errorMessage);
        return result;
    }
    
    m_options = options;
    m_isExporting = true;
    m_cancelled.store(false);
    m_lastError.clear();
    m_objectsLeftOut = 0;
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[MuPdfExporter] Starting export:"
             << pageIndices.size() << "pages at" << options.dpi << "DPI"
             << "to" << options.outputPath;
    #endif
    
    // Initialize MuPDF
    if (!initContext()) {
        result.errorMessage = tr("Failed to initialize PDF engine");
        cleanup();
        emit exportFailed(result.errorMessage);
        m_isExporting = false;
        return result;
    }
    
    // Open source PDF if document has one
    if (!openSourcePdf()) {
        // Use detailed error message if available
        result.errorMessage = m_lastError.isEmpty() 
            ? tr("Failed to open source PDF") 
            : m_lastError;
        cleanup();
        emit exportFailed(result.errorMessage);
        m_isExporting = false;
        return result;
    }
    
    // Process each page
    int total = static_cast<int>(pageIndices.size());
    for (int i = 0; i < total; ++i) {
        if (m_cancelled.load()) {
            result.errorMessage = tr("Export cancelled");
            cleanup();
            emit exportCancelled();
            m_isExporting = false;
            return result;
        }
        
        int pageIndex = pageIndices[i];
        emit progressUpdated(i + 1, total);
        
        bool pageSuccess = false;
        
        // Determine how to handle this page
        const bool wasLoaded = m_document->isPageLoaded(pageIndex);
        Page* currentPage = m_document->page(pageIndex);
        if (!currentPage) {
            qWarning() << "[MuPdfExporter] Failed to get page" << pageIndex;
            pageSuccess = false;
        } else {
            // Point the active-source aliases at THIS page's own PDF source so that
            // graft/render/import operate on the correct source (multi-source docs).
            QString srcId;
            int pdfPage = -1;
            if (m_document->pdfBindingForNotebookPage(pageIndex, srcId, pdfPage)) {
                activateSource(srcId);
            }

            // Only a page without anything on it can be copied as it is, and only
            // if the options leave the PDF alone.
            const bool unchangedPdf = m_sourcePdf && currentPage->pdfPageNumber >= 0
                && !currentPage->hasContent() && !m_options.darkModeBackground
                && !m_options.annotationsOnly;
            pageSuccess = unchangedPdf ? graftPage(pageIndex) : renderPage(pageIndex);
        }
        
        if (!pageSuccess) {
            result.errorMessage = tr("Failed to export page %1").arg(pageIndex + 1);
            cleanup();
            emit exportFailed(result.errorMessage);
            m_isExporting = false;
            return result;
        }
        
        result.pagesExported++;
        
        // However many pages there are, only one more than before is in memory
        if (!wasLoaded && m_document->isLazyLoadEnabled() && !m_document->isPageDirty(pageIndex)) {
            m_document->evictPage(pageIndex);
        }
    }
    
    if (!placeObjects()) {
        result.errorMessage = tr("Failed to add text boxes and other objects to the PDF");
        cleanup();
        emit exportFailed(result.errorMessage);
        m_isExporting = false;
        return result;
    }
    
    // Metadata and outline are taken from the PRIMARY source; re-activate it since
    // the page loop may have left another source active.
    activateSource(QString());

    // Write metadata
    if (options.preserveMetadata && !writeMetadata()) {
        qWarning() << "[MuPdfExporter] Failed to write metadata (non-fatal)";
    }
    
    // Write outline
    if (options.preserveOutline && !writeOutline(pageIndices)) {
        qWarning() << "[MuPdfExporter] Failed to write outline (non-fatal)";
    }
    
    // Save to disk
    if (!saveDocument(options.outputPath)) {
        result.errorMessage = tr("Failed to save PDF file");
        cleanup();
        
        // Clean up partial output file if it exists
        if (QFile::exists(options.outputPath)) {
            QFile::remove(options.outputPath);
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "[MuPdfExporter] Removed partial output file";
            #endif
        }
        
        emit exportFailed(result.errorMessage);
        m_isExporting = false;
        return result;
    }
    
    // Get file size
    QFileInfo fileInfo(options.outputPath);
    result.fileSizeBytes = fileInfo.size();
    
    // Cleanup and signal success
    cleanup();
    result.objectsLeftOut = m_objectsLeftOut;
    result.success = true;
    m_isExporting = false;
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[MuPdfExporter] Export complete:"
             << result.pagesExported << "pages,"
             << (result.fileSizeBytes / 1024) << "KB";
    #endif
    emit exportComplete();
    return result;
}

void MuPdfExporter::cancel()
{
    m_cancelled.store(true);
}

QVector<int> MuPdfExporter::parsePageRange(const QString& rangeString, int totalPages)
{
    QVector<int> result;
    
    if (totalPages <= 0) {
        return result;
    }
    
    QString range = rangeString.trimmed().toLower();
    
    // Empty or "all" means all pages
    if (range.isEmpty() || range == "all") {
        result.reserve(totalPages);
        for (int i = 0; i < totalPages; ++i) {
            result.append(i);
        }
        return result;
    }
    
    // Parse comma-separated parts
    QStringList parts = range.split(',', Qt::SkipEmptyParts);
    QSet<int> seen; // Avoid duplicates
    
    static QRegularExpression rangePattern("^\\s*(\\d+)\\s*-\\s*(\\d+)\\s*$");
    static QRegularExpression singlePattern("^\\s*(\\d+)\\s*$");
    
    for (const QString& part : parts) {
        // Try range pattern (e.g., "1-10")
        QRegularExpressionMatch rangeMatch = rangePattern.match(part);
        if (rangeMatch.hasMatch()) {
            int start = rangeMatch.captured(1).toInt();
            int end = rangeMatch.captured(2).toInt();
            
            // Validate range is within document bounds
            // Return empty (error) if entire range is out of bounds
            if (start > totalPages && end > totalPages) {
                qWarning() << "[MuPdfExporter] Page range" << start << "-" << end 
                           << "is completely out of bounds (document has" << totalPages << "pages)";
                return QVector<int>();  // Invalid range
            }
            if (start < 1 && end < 1) {
                qWarning() << "[MuPdfExporter] Page range" << start << "-" << end << "is invalid";
                return QVector<int>();  // Invalid range
            }
            
            // Clamp partial overlaps (e.g., "1-100" on a 10-page doc exports 1-10)
            start = qMax(1, qMin(start, totalPages));
            end = qMax(1, qMin(end, totalPages));
            
            // Convert to 0-based
            start -= 1;
            end -= 1;
            
            // Handle reversed ranges
            if (start > end) {
                qSwap(start, end);
            }
            
            for (int i = start; i <= end; ++i) {
                if (!seen.contains(i)) {
                    result.append(i);
                    seen.insert(i);
                }
            }
            continue;
        }
        
        // Try single page pattern (e.g., "15")
        QRegularExpressionMatch singleMatch = singlePattern.match(part);
        if (singleMatch.hasMatch()) {
            int page = singleMatch.captured(1).toInt();
            
            // Validate page is within document bounds
            if (page < 1 || page > totalPages) {
                qWarning() << "[MuPdfExporter] Page" << page 
                           << "is out of bounds (document has" << totalPages << "pages)";
                return QVector<int>();  // Invalid page
            }
            
            // Convert to 0-based
            int pageIndex = page - 1;
            
            if (!seen.contains(pageIndex)) {
                result.append(pageIndex);
                seen.insert(pageIndex);
            }
            continue;
        }
        
        // Invalid part - return empty to signal error
        qWarning() << "[MuPdfExporter] Invalid page range part:" << part;
        return QVector<int>();
    }
    
    // Sort the result for consistent ordering
    std::sort(result.begin(), result.end());
    
    return result;
}

// ============================================================================
// Initialization
// ============================================================================

bool MuPdfExporter::initContext()
{
    // Create MuPDF context. The shared lock handlers keep this context safe
    // against concurrent renders elsewhere in the process (BUG-Q003).
    m_ctx = fz_new_context(nullptr, snMuPdfLocks(), FZ_STORE_DEFAULT);
    if (!m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to create MuPDF context";
        return false;
    }
    
    // Register document handlers
    fz_try(m_ctx) {
        fz_register_document_handlers(m_ctx);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to register handlers:" << fz_caught_message(m_ctx);
        fz_drop_context(m_ctx);
        m_ctx = nullptr;
        return false;
    }
    
    // Create new PDF document for output
    fz_try(m_ctx) {
        m_outputDoc = pdf_create_document(m_ctx);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to create output PDF:" << fz_caught_message(m_ctx);
        fz_drop_context(m_ctx);
        m_ctx = nullptr;
        return false;
    }
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[MuPdfExporter] Context initialized";
    #endif
    return true;
}

void MuPdfExporter::cleanup()
{
    for (const PlacedObject& placed : m_placedObjects) {
        pdf_drop_obj(m_ctx, placed.form);
        pdf_drop_obj(m_ctx, placed.page);
    }
    m_placedObjects.clear();
    m_objectPdf.reset();
    
    // Drop every cached source's handles. Graft maps reference both documents, so
    // drop them before the source documents. m_sourcePdf aliases m_sourceDoc, so the
    // source is dropped once via its fz_document handle.
    for (auto& entry : m_sources) {
        SourceHandles& sh = entry.second;
        if (sh.graft) {
            pdf_drop_graft_map(m_ctx, sh.graft);
            sh.graft = nullptr;
        }
        if (sh.doc) {
            fz_drop_document(m_ctx, sh.doc);
            sh.doc = nullptr;
            sh.pdf = nullptr;
        }
    }
    m_sources.clear();
    m_currentSourceId.clear();

    // Active-source aliases are non-owning; just clear them.
    m_sourceDoc = nullptr;
    m_sourcePdf = nullptr;
    m_graftMap = nullptr;
    
    if (m_outputDoc) {
        pdf_drop_document(m_ctx, m_outputDoc);
        m_outputDoc = nullptr;
    }
    
    if (m_ctx) {
        fz_drop_context(m_ctx);
        m_ctx = nullptr;
    }
}

bool MuPdfExporter::openSourcePdf()
{
    if (!m_document) return true;
    
    // Use the same validated absolute/relative candidate resolver as rendering.
    QString pdfPath = m_document->pdfPathForSource(QString());
    if (pdfPath.isEmpty()) {
        // No primary source - this is fine for blank notebooks. Cache an empty entry
        // so activateSource("") is a cheap no-op.
        m_sources[QString()] = SourceHandles{};
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[MuPdfExporter] No primary source PDF (blank document)";
        #endif
        return true;
    }
    
    if (!QFile::exists(pdfPath)) {
        qWarning() << "[MuPdfExporter] Source PDF not found:" << pdfPath;
        m_lastError = tr("Source PDF file not found: %1").arg(pdfPath);
        return false;
    }
    
    QByteArray pathUtf8 = pdfPath.toUtf8();
    SourceHandles sh;
    
    fz_try(m_ctx) {
        sh.doc = fz_open_document(m_ctx, pathUtf8.constData());
        
        // Check for password-protected PDF
        if (fz_needs_password(m_ctx, sh.doc)) {
            qWarning() << "[MuPdfExporter] Source PDF is password-protected";
            fz_drop_document(m_ctx, sh.doc);
            sh.doc = nullptr;
            m_lastError = tr("Cannot export password-protected PDF.\nPlease remove the password and try again.");
            return false;
        }
        
        // Verify it's a PDF (for grafting capabilities)
        sh.pdf = pdf_document_from_fz_document(m_ctx, sh.doc);
        if (!sh.pdf) {
            qWarning() << "[MuPdfExporter] Source is not a PDF document";
            fz_drop_document(m_ctx, sh.doc);
            sh.doc = nullptr;
            m_lastError = tr("Source file is not a valid PDF document.");
            return false;
        }
        
        // Create graft map for efficient multi-page grafting
        // This ensures shared resources (fonts, images) are only copied once
        sh.graft = pdf_new_graft_map(m_ctx, m_outputDoc);
    }
    fz_catch(m_ctx) {
        // sh was not stored yet; drop whatever opened to avoid a leak.
        if (sh.doc) { fz_drop_document(m_ctx, sh.doc); sh.doc = nullptr; sh.pdf = nullptr; }
        qWarning() << "[MuPdfExporter] Failed to open source PDF:" << fz_caught_message(m_ctx);
        m_lastError = tr("Failed to open source PDF: %1").arg(QString::fromUtf8(fz_caught_message(m_ctx)));
        return false;
    }
    
    m_sources[QString()] = sh;
    activateSource(QString());  // make primary the active source
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[MuPdfExporter] Opened primary source PDF:" << pdfPath
             << "with" << fz_count_pages(m_ctx, sh.doc) << "pages";
    #endif
    return true;
}

MuPdfExporter::SourceHandles* MuPdfExporter::sourceHandlesFor(const QString& sourceId)
{
    auto it = m_sources.find(sourceId);
    if (it != m_sources.end()) {
        return &it->second;
    }
    
    // Open (and cache) on first use. Failures cache a null-handle entry so we don't
    // retry every page and so callers fall back to blank rendering.
    SourceHandles sh;
    if (m_ctx && m_outputDoc && m_document) {
        QString path = m_document->pdfPathForSource(sourceId);
        if (!path.isEmpty() && QFile::exists(path)) {
            QByteArray pathUtf8 = path.toUtf8();
            fz_document* doc = nullptr;
            fz_var(doc);
            fz_try(m_ctx) {
                doc = fz_open_document(m_ctx, pathUtf8.constData());
                if (!fz_needs_password(m_ctx, doc)) {
                    pdf_document* pdf = pdf_document_from_fz_document(m_ctx, doc);
                    if (pdf) {
                        // Only commit to sh after the graft map is created, so a throw
                        // here leaves ownership with the local `doc` (dropped below).
                        pdf_graft_map* graft = pdf_new_graft_map(m_ctx, m_outputDoc);
                        sh.doc = doc;
                        sh.pdf = pdf;
                        sh.graft = graft;
                        doc = nullptr;  // ownership transferred to sh
                    }
                }
            }
            fz_catch(m_ctx) {
                qWarning() << "[MuPdfExporter] Failed to open source" << sourceId
                           << ":" << fz_caught_message(m_ctx);
            }
            if (doc) {
                // Not adopted (password, not-a-PDF, or graft failure) - drop it.
                fz_drop_document(m_ctx, doc);
            }
        } else if (!path.isEmpty()) {
            qWarning() << "[MuPdfExporter] Source file missing for" << sourceId << ":" << path;
        }
    }
    
    auto res = m_sources.emplace(sourceId, sh);
    return &res.first->second;
}

void MuPdfExporter::activateSource(const QString& sourceId)
{
    m_currentSourceId = sourceId;
    SourceHandles* sh = sourceHandlesFor(sourceId);
    if (sh) {
        m_sourceDoc = sh->doc;
        m_sourcePdf = sh->pdf;
        m_graftMap = sh->graft;
    } else {
        m_sourceDoc = nullptr;
        m_sourcePdf = nullptr;
        m_graftMap = nullptr;
    }
}

// ============================================================================
// Page Processing
// ============================================================================

bool MuPdfExporter::graftPage(int pageIndex)
{
    if (!m_sourcePdf || !m_outputDoc || !m_ctx) {
        return false;
    }
    
    Page* page = m_document->page(pageIndex);
    if (!page) return false;
    
    // Translate the original page number to the active source's provider index
    // (bundled mini-PDFs remap referenced pages via pageMap).
    int pdfPageNum = m_document->resolveSourcePageIndex(page->pdfSourceId, page->pdfPageNumber);
    if (pdfPageNum < 0) {
        qWarning() << "[MuPdfExporter] Page" << pageIndex << "has no resolvable PDF page number";
        return false;
    }
    
    // Validate source page number is in range
    int srcPageCount = pdf_count_pages(m_ctx, m_sourcePdf);
    if (pdfPageNum >= srcPageCount) {
        qWarning() << "[MuPdfExporter] PDF page" << pdfPageNum 
                   << "out of range (source has" << srcPageCount << "pages)";
        return false;
    }
    
    fz_try(m_ctx) {
        // Use pdf_graft_mapped_page() for efficient page copying
        // This is MuPDF's built-in page grafting function that:
        // 1. Copies the page object and all its resources (fonts, images, etc.)
        // 2. Uses the graft map to avoid duplicating shared resources
        // 3. Properly handles page tree insertion
        //
        // Arguments:
        // - m_graftMap: Reuses resources across multiple grafts
        // - -1: Insert at end of output document
        // - m_sourcePdf: Source document
        // - pdfPageNum: Source page index (0-based)
        pdf_graft_mapped_page(m_ctx, m_graftMap, -1, m_sourcePdf, pdfPageNum);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to graft page" << pageIndex
                   << "(PDF page" << pdfPageNum << "):" << fz_caught_message(m_ctx);
        return false;
    }
    
    return true;
}

// ============================================================================
// Building a page
// ============================================================================

/// A page while it is being put together: its content stream and what that uses.
struct MuPdfExporter::PageContent {
    const Page* page = nullptr;
    qreal heightSn = 0.0;
    QByteArray ops;
    pdf_obj* resources = nullptr;  ///< ours
    int images = 0;
    std::map<int, QByteArray> opacities;  ///< per mille -> its graphics state
    int objects = 0;                      ///< from m_firstObject on
    size_t firstObject = 0;               ///< in m_placedObjects
};

namespace {

/// Objects of affinity K belong to layer K + 1, and are hidden with it.
bool isLayerShown(const Page* page, int affinity)
{
    const size_t layer = size_t(std::max(affinity, -1) + 1);
    return layer >= page->vectorLayers.size()
        || (page->vectorLayers[layer] && page->vectorLayers[layer]->visible);
}

/// Put @p object (our reference, which is taken) into a category of the resources.
void addResource(fz_context* ctx, pdf_document* doc, pdf_obj* resources, pdf_obj* category,
                 const char* name, pdf_obj* object)
{
    pdf_obj* dict = pdf_dict_get(ctx, resources, category);
    if (!dict) {
        // resources keeps it alive; dict stays a borrowed pointer.
        dict = pdf_new_dict(ctx, doc, 4);
        pdf_dict_put_drop(ctx, resources, category, dict);
    }
    pdf_dict_puts_drop(ctx, dict, name, object);
}

QByteArray pathOperators(const QPainterPath& path)
{
    QByteArray out;
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        if (e.isMoveTo()) {
            out += operands({e.x, e.y}) + "m\n";
        } else if (e.isLineTo()) {
            out += operands({e.x, e.y}) + "l\n";
        } else {  // a curve's first control point; the other two follow
            const QPainterPath::Element b = path.elementAt(++i);
            const QPainterPath::Element c = path.elementAt(++i);
            out += operands({e.x, e.y, b.x, b.y, c.x, c.y}) + "c\n";
        }
    }
    return out;
}

/**
 * @brief Content stream operators for one item of a paper template.
 * @param color Its final colour, opaque.
 *
 * In page units with y downwards: the caller has set up that matrix. Images
 * need an XObject and are not handled here.
 */
QByteArray backgroundItemOperators(const PageBackground::Item& item, const QColor& color)
{
    using Kind = PageBackground::Item::Kind;
    constexpr qreal kHairlinePt = 0.5;
    QByteArray out;
    switch (item.kind) {
    case Kind::Line:
    case Kind::Path:
        out = colorOperands(color) + "RG\n"
            + operands({item.width > 0.0 ? item.width : kHairlinePt / SN_TO_PDF_SCALE}) + "w\n"
            + (item.kind == Kind::Path || !item.isUpright() ? "1 J 1 j\n" : "0 J 0 j\n");
        break;
    case Kind::Rect:
    case Kind::Dot:
    case Kind::Shape:
    case Kind::Text:
        out = colorOperands(color) + "rg\n";
        break;
    case Kind::Image:
        return out;
    }
    QPainterPath dot;
    dot.addEllipse(item.p1, item.radius, item.radius);
    const bool filled = item.kind == Kind::Shape || item.kind == Kind::Text;
    const QPainterPath fill = filled ? item.filledPath() : QPainterPath();
    item.forEach(QRectF(), [&](const QPointF& offset) {
        switch (item.kind) {
        case Kind::Line: {
            const QPointF a = item.p1 + offset, b = item.p2 + offset;
            out += operands({a.x(), a.y()}) + "m " + operands({b.x(), b.y()}) + "l S\n";
            break;
        }
        case Kind::Path:
            out += pathOperators(item.path.translated(offset)) + "S\n";
            break;
        case Kind::Rect: {
            const QRectF r = item.rect.translated(offset);
            out += operands({r.x(), r.y(), r.width(), r.height()}) + "re f\n";
            break;
        }
        case Kind::Dot:
            out += pathOperators(dot.translated(offset)) + "f\n";
            break;
        case Kind::Shape:
        case Kind::Text: {
            if (fill.isEmpty()) {
                break;
            }
            const bool text = item.kind == Kind::Text;
            const QRectF r = item.rect.translated(offset);
            out += text ? "q " + operands({r.x(), r.y(), r.width(), r.height()}) + "re W n\n"
                        : QByteArray();
            out += pathOperators(fill.translated(offset))
                + (fill.fillRule() == Qt::OddEvenFill ? "f*\n" : "f\n") + (text ? "Q\n" : "");
            break;
        }
        case Kind::Image:
            break;
        }
    });
    return out;
}

/// @p over blended on @p paper: content streams have no alpha of their own.
QColor onPaper(const QColor& over, const QColor& paper)
{
    const auto mix = [a = over.alphaF()](qreal o, qreal p) { return o * a + p * (1.0 - a); };
    return QColor::fromRgbF(mix(over.redF(), paper.redF()), mix(over.greenF(), paper.greenF()),
                            mix(over.blueF(), paper.blueF()));
}

/// The matrix that draws a PDF image, one unit wide and high, into @p rect.
QTransform imageMatrix(const QRectF& rect)
{
    return QTransform(rect.width(), 0, 0, -rect.height(), rect.left(), rect.bottom());
}

/// Kappa for approximating a quarter circle with a cubic curve: 4 * (sqrt(2) - 1) / 3.
constexpr qreal CIRCLE_KAPPA = 0.5522847498;

/**
 * @brief Append a circle as a subpath, in PDF space.
 *
 * Doesn't fill it: the caller does that once for all subpaths, so that shapes
 * that overlap (a stroke and its round ends) are one area, and translucent ink
 * isn't twice as dark there. For that all circles must turn the same way.
 */
void appendCircle(QByteArray& ops, const QPointF& center, qreal radius, qreal pageHeightSn)
{
    if (!(radius > 0)) {
        return;
    }
    const qreal cx = center.x() * SN_TO_PDF_SCALE;
    const qreal cy = (pageHeightSn - center.y()) * SN_TO_PDF_SCALE;
    const qreal r = radius * SN_TO_PDF_SCALE;
    const qreal k = r * CIRCLE_KAPPA;
    ops += operands({cx + r, cy}) + "m\n"
        + operands({cx + r, cy + k, cx + k, cy + r, cx, cy + r}) + "c\n"
        + operands({cx - k, cy + r, cx - r, cy + k, cx - r, cy}) + "c\n"
        + operands({cx - r, cy - k, cx - k, cy - r, cx, cy - r}) + "c\n"
        + operands({cx + k, cy - r, cx + r, cy - k, cx + r, cy}) + "c\nh\n";
}

/// Append a polygon as a subpath, in PDF space. Not filled, see appendCircle().
void appendPolygon(QByteArray& ops, const QPolygonF& polygon, qreal pageHeightSn)
{
    for (int i = 0; i < polygon.size(); ++i) {
        appendNumber(ops, polygon[i].x() * SN_TO_PDF_SCALE);
        appendNumber(ops, (pageHeightSn - polygon[i].y()) * SN_TO_PDF_SCALE);
        ops += i == 0 ? "m\n" : "l\n";
    }
    if (!polygon.isEmpty()) {
        ops += "h\n";
    }
}

} // namespace

bool MuPdfExporter::renderPage(int pageIndex)
{
    if (!m_outputDoc || !m_ctx || !m_document) {
        return false;
    }
    const Page* page = m_document->page(pageIndex);
    if (!page) {
        return false;
    }

    PageContent content;
    content.page = page;
    content.heightSn = page->size.height();
    content.firstObject = m_placedObjects.size();
    pdf_obj* pageObj = nullptr;
    pdf_obj* annots = nullptr;
    fz_buffer* buffer = nullptr;
    bool ok = true;
    fz_var(pageObj);
    fz_var(annots);
    fz_var(buffer);
    fz_var(ok);
    fz_try(m_ctx) {
        content.resources = pdf_new_dict(m_ctx, m_outputDoc, 4);
        if (!m_options.annotationsOnly) {
            addPageBackground(content);
        }
        addLayersAndObjects(content);
        annots = buildAnnots(page, content.heightSn);

        const bool empty = content.ops.isEmpty();
        if (!empty) {
            buffer = fz_new_buffer_from_copied_data(
                m_ctx, reinterpret_cast<const unsigned char*>(content.ops.constData()),
                size_t(content.ops.size()));
        }
        const fz_rect mediabox = fz_make_rect(0, 0, page->size.width() * SN_TO_PDF_SCALE,
                                              page->size.height() * SN_TO_PDF_SCALE);
        pageObj = pdf_add_page(m_ctx, m_outputDoc, mediabox, 0, empty ? nullptr : content.resources,
                               buffer);
        if (annots) {
            // Annotations rather than content: a reader can list and remove them
            pdf_dict_put(m_ctx, pageObj, PDF_NAME(Annots), annots);
        }
        pdf_insert_page(m_ctx, m_outputDoc, -1, pageObj);
        for (size_t i = content.firstObject; i < m_placedObjects.size(); ++i) {
            m_placedObjects[i].page = pdf_keep_obj(m_ctx, pageObj);
        }
    }
    fz_always(m_ctx) {
        // Our own references: the page tree and the page keep theirs.
        fz_drop_buffer(m_ctx, buffer);
        pdf_drop_obj(m_ctx, annots);
        pdf_drop_obj(m_ctx, pageObj);
        pdf_drop_obj(m_ctx, content.resources);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to create page" << pageIndex
                   << ":" << fz_caught_message(m_ctx);
        ok = false;
    }
    return ok;
}

// ----- Background -----------------------------------------------------------

void MuPdfExporter::addPageBackground(PageContent& content)
{
    const Page* page = content.page;
    // The number on the page is the original one; resolveSourcePageIndex() finds
    // it in the active source (bundled mini-PDFs number their pages anew).
    if (page->pdfPageNumber >= 0 && m_sourcePdf) {
        const int sourcePage =
            m_document->resolveSourcePageIndex(page->pdfSourceId, page->pdfPageNumber);
        if (sourcePage >= 0 && addPdfBackground(content, sourcePage)) {
            return;
        }
        qWarning() << "[MuPdfExporter] No PDF background for a page, using plain paper";
    }
    addPaperBackground(content);
}

bool MuPdfExporter::addPdfBackground(PageContent& content, int sourcePage)
{
    pdf_obj* form = nullptr;
    if (!m_options.darkModeBackground || !m_options.skipImageMasking) {
        form = importPageAsXObject(m_sourcePdf, m_graftMap, sourcePage);
        if (!form && !m_options.darkModeBackground) {
            return false;
        }
        if (form && m_options.darkModeBackground) {
            // Dark mode that keeps text and shapes: rewrite the colours
            QSet<int> visited;
            invertXObjectColors(m_ctx, m_outputDoc, form, visited, true);
        }
    }
    if (!form) {
        // Dark mode with the images inverted too, or a page that can't be
        // rewritten: a picture of it
        const Page* page = content.page;
        QImage picture = m_document->renderPdfPageToImage(m_currentSourceId, page->pdfPageNumber,
                                                          m_options.dpi);
        if (picture.isNull()) {
            return false;
        }
        const QVector<QRect> keep = m_options.skipImageMasking
            ? QVector<QRect>()
            : m_document->pdfImageRegions(m_currentSourceId, page->pdfPageNumber, m_options.dpi);
        DarkModeUtils::invertImageLightness(picture, keep);
        const QByteArray name = addImageResource(content, picture, false, page->size);
        if (name.isEmpty()) {
            return false;
        }
        content.ops += "q\n"
            + matrixOperator(imageMatrix(QRectF(QPointF(0, 0), page->size))
                             * toPdfSpace(content.heightSn))
            + '/' + name + " Do\nQ\n";
        return true;
    }

    // The form has the coordinates of the page before its /Rotate, UserUnit and
    // the offset of its box, all of which this matrix knows.
    addResource(m_ctx, m_outputDoc, content.resources, PDF_NAME(XObject), "BGForm", form);
    fz_rect box = fz_empty_rect;
    fz_matrix ctm = fz_identity;
    pdf_page_obj_transform(m_ctx, pdf_lookup_page_obj(m_ctx, m_sourcePdf, sourcePage), &box, &ctm);
    box = fz_transform_rect(box, ctm);
    QTransform m(ctm.a, ctm.b, ctm.c, ctm.d, ctm.e, ctm.f);
    // As on the canvas, the PDF fills the page. They have the same size, unless
    // the source was exchanged for another one.
    const QSizeF pagePt = content.page->size * SN_TO_PDF_SCALE;
    const auto factor = [](qreal wanted, qreal length) {
        return length > 0 && std::abs(wanted - length) > 0.01 ? wanted / length : 1.0;
    };
    m *= QTransform::fromTranslate(-box.x0, -box.y0);
    m *= QTransform(factor(pagePt.width(), box.x1 - box.x0), 0,
                    0, -factor(pagePt.height(), box.y1 - box.y0), 0, pagePt.height());
    content.ops += "q\n" + (m.isIdentity() ? QByteArray() : matrixOperator(m)) + "/BGForm Do\nQ\n";
    return true;
}

void MuPdfExporter::addPaperBackground(PageContent& content)
{
    const Page* page = content.page;
    // Dark mode on paper: darkModeBackground alone doesn't invert (the user has
    // set a dark colour already), darkenStrokes does (it is for printing).
    const auto background = PageBackground::of(PageBackground::Style::of(*page), page->size);
    const auto exported = [&](const QColor& color) {
        return m_options.darkenStrokes ? DarkModeUtils::invertColorLightness(color) : color;
    };
    const QColor paper = exported(page->backgroundColor);
    if (paper == Qt::white && background->items().isEmpty()) {
        return;
    }

    // Page units with y downwards from here to the Q, as the items have
    content.ops += "q\n" + matrixOperator(toPdfSpace(content.heightSn));
    if (paper != Qt::white) {
        content.ops += colorOperands(paper) + "rg\n"
            + operands({0, 0, page->size.width(), page->size.height()}) + "re f\n";
    }
    for (const PageBackground::Item& item : background->items()) {
        if (item.kind != PageBackground::Item::Kind::Image) {
            content.ops += backgroundItemOperators(item, onPaper(exported(item.color), paper));
            continue;
        }
        const QImage image = item.image.toImage();
        const QByteArray name =
            addImageResource(content, image, image.hasAlphaChannel(), item.rect.size());
        if (name.isEmpty()) {
            continue;
        }
        item.forEach(QRectF(), [&](const QPointF& offset) {
            content.ops += "q\n" + matrixOperator(imageMatrix(item.rect.translated(offset)))
                + '/' + name + " Do\nQ\n";
        });
    }
    content.ops += "Q\n";
}

// ----- Layers and objects ---------------------------------------------------

void MuPdfExporter::addLayersAndObjects(PageContent& content)
{
    // The order on the canvas: the objects below all strokes (affinity -1), then
    // each layer followed by the objects of its affinity, then those above.
    const Page* page = content.page;
    const int layers = int(page->vectorLayers.size());
    addObjects(content, -1);
    for (int i = 0; i < layers; ++i) {
        addStrokes(content, page->vectorLayers[size_t(i)].get());
        addObjects(content, i);
    }
    for (auto it = page->objectsByAffinity.upper_bound(layers - 1);
         it != page->objectsByAffinity.end(); ++it) {
        addObjects(content, it->first);
    }
}

void MuPdfExporter::addObjects(PageContent& content, int affinity)
{
    const auto it = content.page->objectsByAffinity.find(affinity);
    if (it == content.page->objectsByAffinity.end() || !isLayerShown(content.page, affinity)) {
        return;
    }
    std::vector<InsertedObject*> sorted = it->second;
    std::sort(sorted.begin(), sorted.end(), [](const InsertedObject* a, const InsertedObject* b) {
        return a->zOrder < b->zOrder;
    });
    for (const InsertedObject* object : sorted) {
        if (!object->visible) {
            continue;
        }
        const auto* image = dynamic_cast<const ImageObject*>(object);
        if (image && image->isLoaded()) {
            addImage(content, image);
        } else {
            addDrawnObject(content, object);
        }
    }
}

void MuPdfExporter::addDrawnObject(PageContent& content, const InsertedObject* object)
{
    const std::unique_ptr<InsertedObject> copy = object->exportCopy(m_options.darkenStrokes);
    if (!copy) {
        m_objectsLeftOut += dynamic_cast<const UnknownObject*>(object) ? 1 : 0;
        return;
    }
    if (!m_objectPdf) {
        m_objectPdf = std::make_unique<ObjectPdf>(m_options.dpi);
    }
    const int objectPage = m_objectPdf->pageCount();
    const QRectF rect = m_objectPdf->add(*copy);
    if (rect.isNull()) {
        return;
    }

    // The fonts are complete only when all objects are drawn. Until then the
    // page refers to an object that placeObjects() fills in.
    PlacedObject placed;
    placed.objectPage = objectPage;
    placed.origin = toPdfSpace(content.heightSn).map(rect.bottomLeft());
    placed.form = pdf_new_indirect(m_ctx, m_outputDoc, pdf_create_object(m_ctx, m_outputDoc), 0);
    m_placedObjects.push_back(placed);
    const QByteArray name = "Obj" + QByteArray::number(content.objects++);
    addResource(m_ctx, m_outputDoc, content.resources, PDF_NAME(XObject), name.constData(),
                pdf_keep_obj(m_ctx, placed.form));
    content.ops += "q\n" + matrixOperator(QTransform::fromTranslate(placed.origin.x(), placed.origin.y()))
        + '/' + name + " Do\nQ\n";
}

bool MuPdfExporter::placeObjects()
{
    if (m_placedObjects.empty()) {
        return true;
    }
    const QByteArray data = m_objectPdf->finish();
    fz_stream* stream = nullptr;
    pdf_document* source = nullptr;
    pdf_graft_map* graftMap = nullptr;
    bool ok = true;
    fz_var(stream);
    fz_var(source);
    fz_var(graftMap);
    fz_var(ok);
    fz_try(m_ctx) {
        stream = fz_open_memory(m_ctx, reinterpret_cast<const unsigned char*>(data.constData()),
                                size_t(data.size()));
        source = pdf_open_document_with_stream(m_ctx, stream);
        graftMap = pdf_new_graft_map(m_ctx, m_outputDoc);  // one for all: fonts are shared
        QSet<int> corrected;
        for (const PlacedObject& placed : m_placedObjects) {
            correctFonts(source, placed.objectPage, corrected);
            pdf_obj* form = importPageAsXObject(source, graftMap, placed.objectPage, placed.form);
            if (!form) {
                fz_throw(m_ctx, FZ_ERROR_GENERIC, "an object could not be placed");
            }
            pdf_drop_obj(m_ctx, form);
            copyWebLinks(source, placed);
        }
    }
    fz_always(m_ctx) {
        pdf_drop_graft_map(m_ctx, graftMap);
        pdf_drop_document(m_ctx, source);
        fz_drop_stream(m_ctx, stream);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to place objects:" << fz_caught_message(m_ctx);
        ok = false;
    }
    return ok;
}

/// See ObjectPdf::correctedToUnicode(). @p done has the tables that are.
void MuPdfExporter::correctFonts(pdf_document* source, int objectPage, QSet<int>& done)
{
    pdf_obj* page = pdf_lookup_page_obj(m_ctx, source, objectPage);
    pdf_obj* resources = pdf_dict_get_inheritable(m_ctx, page, PDF_NAME(Resources));
    pdf_obj* fonts = pdf_dict_get(m_ctx, resources, PDF_NAME(Font));
    for (int i = 0; i < pdf_dict_len(m_ctx, fonts); ++i) {
        pdf_obj* table = pdf_dict_get(m_ctx, pdf_dict_get_val(m_ctx, fonts, i), PDF_NAME(ToUnicode));
        if (!pdf_is_stream(m_ctx, table) || done.contains(pdf_to_num(m_ctx, table))) {
            continue;
        }
        done.insert(pdf_to_num(m_ctx, table));
        fz_buffer* buffer = nullptr;
        fz_buffer* better = nullptr;
        fz_var(buffer);
        fz_var(better);
        fz_try(m_ctx) {
            buffer = pdf_load_stream(m_ctx, table);
            const QByteArray cmap = m_objectPdf->correctedToUnicode(fz_string_from_buffer(m_ctx, buffer));
            better = fz_new_buffer_from_copied_data(
                m_ctx, reinterpret_cast<const unsigned char*>(cmap.constData()), size_t(cmap.size()));
            pdf_update_stream(m_ctx, source, table, better, 0);
        }
        fz_always(m_ctx) {
            fz_drop_buffer(m_ctx, buffer);
            fz_drop_buffer(m_ctx, better);
        }
        fz_catch(m_ctx) {
            qWarning() << "[MuPdfExporter] A font keeps its table:" << fz_caught_message(m_ctx);
        }
    }
}

/// The links in an object's text are annotations of its page, which a form has not.
void MuPdfExporter::copyWebLinks(pdf_document* source, const PlacedObject& placed)
{
    fz_try(m_ctx) {
        pdf_obj* objectPage = pdf_lookup_page_obj(m_ctx, source, placed.objectPage);
        pdf_obj* links = pdf_dict_get(m_ctx, objectPage, PDF_NAME(Annots));
        for (int i = 0; i < pdf_array_len(m_ctx, links); ++i) {
            pdf_obj* link = pdf_array_get(m_ctx, links, i);
            pdf_obj* action = pdf_dict_get(m_ctx, link, PDF_NAME(A));
            pdf_obj* address = pdf_dict_get(m_ctx, action, PDF_NAME(URI));
            if (!pdf_is_string(m_ctx, address)) {
                continue;
            }
            const QUrl url(QString::fromLatin1(pdf_to_str_buf(m_ctx, address)));
            if (url.isRelative() || url.isLocalFile() || url.scheme() == QLatin1String("javascript")) {
                continue;
            }
            const fz_rect r = pdf_dict_get_rect(m_ctx, link, PDF_NAME(Rect));
            pdf_obj* annots = pdf_dict_get(m_ctx, placed.page, PDF_NAME(Annots));
            if (!annots) {
                annots = pdf_dict_put_array(m_ctx, placed.page, PDF_NAME(Annots), 4);
            }
            pdf_array_push_drop(m_ctx, annots,
                                newWebLink(QRectF(QPointF(r.x0, r.y0), QPointF(r.x1, r.y1))
                                               .translated(placed.origin), url.toEncoded()));
        }
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] A link in a text was left out:" << fz_caught_message(m_ctx);
    }
}

// ----- Strokes --------------------------------------------------------------

void MuPdfExporter::addStrokes(PageContent& content, const VectorLayer* layer)
{
    if (!layer || !layer->visible) {
        return;
    }
    QByteArray& ops = content.ops;
    for (const VectorStroke& stroke : layer->strokes()) {
        const VectorLayer::StrokePolygonResult shape = VectorLayer::buildStrokePolygon(stroke);
        if (!shape.isSinglePoint && shape.polygon.isEmpty()) {
            continue;
        }
        const qreal opacity = stroke.color.alphaF() * layer->opacity;
        const bool translucent = opacity < 0.999;
        if (translucent) {
            ops += "q\n/" + opacityState(content, opacity) + " gs\n";
        }
        ops += colorOperands(m_options.darkenStrokes
                                 ? DarkModeUtils::darkenColorForExport(stroke.color) : stroke.color)
            + "rg\n";
        if (shape.isSinglePoint) {
            appendCircle(ops, shape.startCapCenter, shape.startCapRadius, content.heightSn);
        } else {
            appendPolygon(ops, shape.polygon, content.heightSn);
            if (shape.hasRoundCaps) {
                appendCircle(ops, shape.startCapCenter, shape.startCapRadius, content.heightSn);
                appendCircle(ops, shape.endCapCenter, shape.endCapRadius, content.heightSn);
            }
        }
        ops += translucent ? "f\nQ\n" : "f\n";
    }
}

/// The name of a graphics state with this opacity. Each per mille is one state.
QByteArray MuPdfExporter::opacityState(PageContent& content, qreal opacity)
{
    const int perMille = qBound(0, qRound(opacity * 1000), 1000);
    QByteArray& name = content.opacities[perMille];
    if (name.isEmpty()) {
        name = "GS" + QByteArray::number(int(content.opacities.size()) - 1);
        pdf_obj* state = pdf_new_dict(m_ctx, m_outputDoc, 2);
        pdf_dict_put(m_ctx, state, PDF_NAME(Type), PDF_NAME(ExtGState));
        pdf_dict_put_real(m_ctx, state, PDF_NAME(ca), perMille / 1000.0f);  // for filling
        addResource(m_ctx, m_outputDoc, content.resources, PDF_NAME(ExtGState), name.constData(),
                    state);
    }
    return name;
}

// ----- Images ---------------------------------------------------------------

/**
 * @brief Add an image to the page's resources.
 * @param size How large it is shown, in page units; limits the resolution.
 * @return Its name, or empty if that failed (the page goes without it).
 */
QByteArray MuPdfExporter::addImageResource(PageContent& content, const QImage& image, bool hasAlpha,
                                           const QSizeF& size)
{
    if (image.isNull() || size.isEmpty()) {
        return QByteArray();
    }
    const QByteArray data = compressImage(image, hasAlpha, size * SN_TO_PDF_SCALE, m_options.dpi);
    if (data.isEmpty()) {
        qWarning() << "[MuPdfExporter] Failed to compress an image";
        return QByteArray();
    }
    const QByteArray name = "Img" + QByteArray::number(content.images++);
    fz_buffer* buffer = nullptr;
    fz_image* decoded = nullptr;
    bool ok = true;
    fz_var(buffer);
    fz_var(decoded);
    fz_var(ok);
    fz_try(m_ctx) {
        buffer = fz_new_buffer_from_copied_data(
            m_ctx, reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size()));
        decoded = fz_new_image_from_buffer(m_ctx, buffer);
        addResource(m_ctx, m_outputDoc, content.resources, PDF_NAME(XObject), name.constData(),
                    pdf_add_image(m_ctx, m_outputDoc, decoded));
    }
    fz_always(m_ctx) {
        fz_drop_image(m_ctx, decoded);
        fz_drop_buffer(m_ctx, buffer);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to add an image:" << fz_caught_message(m_ctx);
        ok = false;
    }
    return ok ? name : QByteArray();
}

void MuPdfExporter::addImage(PageContent& content, const ImageObject* object)
{
    const QImage image = object->pixmap().toImage();
    const QByteArray name =
        addImageResource(content, image, image.hasAlphaChannel(), object->size);
    if (name.isEmpty()) {
        return;
    }
    const QRectF rect = object->boundingRect();
    QTransform turn;
    turn.translate(rect.center().x(), rect.center().y());
    turn.rotate(object->rotation);
    turn.translate(-rect.center().x(), -rect.center().y());
    content.ops += "q\n" + matrixOperator(imageMatrix(rect) * turn * toPdfSpace(content.heightSn))
        + '/' + name + " Do\nQ\n";
}

// ============================================================================
// PDF Background (Phase 4)
// ============================================================================

pdf_obj* MuPdfExporter::importPageAsXObject(pdf_document* source, pdf_graft_map* graftMap,
                                            int sourcePageIndex, pdf_obj* into)
{
    // Validate we have source PDF and output document
    if (!source || !m_outputDoc || !m_ctx) {
        qWarning() << "[MuPdfExporter] importPageAsXObject: No source PDF or output document";
        return nullptr;
    }
    
    // Validate page index
    int srcPageCount = pdf_count_pages(m_ctx, source);
    if (sourcePageIndex < 0 || sourcePageIndex >= srcPageCount) {
        qWarning() << "[MuPdfExporter] importPageAsXObject: Page" << sourcePageIndex
                   << "out of range (source has" << srcPageCount << "pages)";
        return nullptr;
    }
    
    pdf_obj* xobj = nullptr;
    fz_var(xobj);
    
    fz_try(m_ctx) {
        // Load the source page object
        pdf_obj* srcPageObj = pdf_lookup_page_obj(m_ctx, source, sourcePageIndex);
        
        // What the page shows: its CropBox, as far as that is in the MediaBox
        fz_rect box = fz_empty_rect;
        fz_matrix ctm = fz_identity;
        pdf_page_obj_transform(m_ctx, srcPageObj, &box, &ctm);
        
        // Get page Resources (fonts, images, color spaces, etc.)
        pdf_obj* srcResources = pdf_dict_get_inheritable(m_ctx, srcPageObj, PDF_NAME(Resources));
        
        // Get page Contents stream(s)
        pdf_obj* srcContents = pdf_dict_get(m_ctx, srcPageObj, PDF_NAME(Contents));
        
        // Create the Form XObject dictionary in output document
        xobj = pdf_new_dict(m_ctx, m_outputDoc, 8);
        
        // Set required Form XObject properties
        pdf_dict_put(m_ctx, xobj, PDF_NAME(Type), PDF_NAME(XObject));
        pdf_dict_put(m_ctx, xobj, PDF_NAME(Subtype), PDF_NAME(Form));
        pdf_dict_put_int(m_ctx, xobj, PDF_NAME(FormType), 1);
        
        pdf_dict_put_rect(m_ctx, xobj, PDF_NAME(BBox), box);
        
        // Copy Resources (graft to resolve references and copy fonts/images)
        if (srcResources) {
            pdf_dict_put_drop(m_ctx, xobj, PDF_NAME(Resources),
                              pdf_graft_mapped_object(m_ctx, graftMap, srcResources));
        }
        
        // Add the XObject to the output document's object table FIRST
        // This converts it from a direct object to an indirect object with a proper
        // object number. This must be done before pdf_update_stream() which requires
        // an indirect object.
        //
        // BUG FIX: Previously we used pdf_update_object(ctx, doc, pdf_to_num(xobj), xobj)
        // but pdf_to_num() returns 0 for direct objects (no object number assigned yet),
        // which caused the XObject to overwrite the root object, breaking the PDF.
        // _drop: hand our reference to the direct dict over; keep the new
        // indirect reference (returned to the caller, who drops it).
        if (into) {
            pdf_update_object(m_ctx, m_outputDoc, pdf_to_num(m_ctx, into), xobj);
            pdf_drop_obj(m_ctx, xobj);
            xobj = pdf_keep_obj(m_ctx, into);
        } else {
            xobj = pdf_add_object_drop(m_ctx, m_outputDoc, xobj);
        }
        
        // Handle page contents
        // Contents can be a single stream or an array of streams
        if (srcContents) {
            fz_buffer* contentBuf = nullptr;
            
            fz_try(m_ctx) {
                if (pdf_is_array(m_ctx, srcContents)) {
                    // Multiple content streams - concatenate them
                    contentBuf = fz_new_buffer(m_ctx, 1024);
                    
                    int numStreams = pdf_array_len(m_ctx, srcContents);
                    for (int i = 0; i < numStreams; ++i) {
                        pdf_obj* stream = pdf_array_get(m_ctx, srcContents, i);
                        fz_buffer* streamBuf = pdf_load_stream(m_ctx, stream);
                        if (streamBuf) {
                            // Add space between streams
                            if (i > 0) {
                                fz_append_byte(m_ctx, contentBuf, ' ');
                            }
                            fz_append_buffer(m_ctx, contentBuf, streamBuf);
                            fz_drop_buffer(m_ctx, streamBuf);
                        }
                    }
                } else {
                    // Single content stream - copy it directly
                    contentBuf = pdf_load_stream(m_ctx, srcContents);
                }
                
                // Add the content stream to the XObject (now an indirect object)
                if (contentBuf) {
                    pdf_update_stream(m_ctx, m_outputDoc, xobj, contentBuf, 0);
                }
            }
            fz_always(m_ctx) {
                if (contentBuf) fz_drop_buffer(m_ctx, contentBuf);
            }
            fz_catch(m_ctx) {
                fz_rethrow(m_ctx);  // Re-throw to outer catch block
            }
        }
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] importPageAsXObject failed:"
                   << fz_caught_message(m_ctx);
        // Only our reference: if it was already added, the document keeps its own.
        pdf_drop_obj(m_ctx, xobj);
        return nullptr;
    }
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[MuPdfExporter] Imported page" << sourcePageIndex << "as XObject";
    #endif
    return xobj;
}

// ============================================================================
// Highlight Annotations
// ============================================================================

QVector<QRectF> MuPdfExporter::highlightRectsToPdfSpace(const QVector<QRectF>& pageRects,
                                                        qreal pageHeightSn)
{
    QVector<QRectF> out;
    out.reserve(pageRects.size());
    for (const QRectF& r : pageRects) {
        // Same scale and flip as toPdfSpace(), applied to the corners: the
        // page-space bottom edge is the PDF-space lower edge.
        out.append(QRectF(r.left() * SN_TO_PDF_SCALE,
                          (pageHeightSn - r.bottom()) * SN_TO_PDF_SCALE,
                          r.width() * SN_TO_PDF_SCALE,
                          r.height() * SN_TO_PDF_SCALE));
    }
    return out;
}

/**
 * @brief A highlight's page-space rects, minus the degenerate ones.
 *
 * Filters on the same 0.1 threshold LinkObject::renderRegion() skips on, so
 * the quads, the /Rect and the appearance stream all describe the same lines.
 */
static QVector<QRectF> usableHighlightRects(const LinkObject* link)
{
    const QVector<QRectF> pageRects = link->regionRectsInPageSpace();
    QVector<QRectF> out;
    out.reserve(pageRects.size());
    for (const QRectF& r : pageRects) {
        if (r.width() < 0.1 || r.height() < 0.1) continue;
        out.append(r);
    }
    return out;
}

/**
 * @brief Build the /AP normal appearance for a highlight annotation.
 * @param snRects Page-space rects (96 DPI), already filtered
 * @param pdfRects The same rects in PDF space, index for index
 * @param bbox Annotation rectangle in PDF space; also the form's BBox
 * @param style Highlight style (never None here)
 * @param color Fill colour, drawn OPAQUE -- alpha lives on the annot's /CA
 * @param pageHeightSn Page height in SpeedyNote units, for the dot transform
 * @return Indirect Form XObject, or nullptr on failure
 *
 * Supplying our own appearance is the whole point of exporting highlights this
 * way: no viewer would draw an Underline as a tenth-of-line-height bar, and
 * none would draw a dotted underline at all. BBox equals /Rect and /Matrix is
 * left at identity, so the stream draws in page user space and the geometry
 * below is a direct transcription of LinkObject::renderRegion().
 */
static pdf_obj* buildHighlightAppearance(fz_context* ctx, pdf_document* outputDoc,
                                         const QVector<QRectF>& snRects,
                                         const QVector<QRectF>& pdfRects,
                                         const QRectF& bbox,
                                         HighlightRegion::Style style,
                                         const QColor& color,
                                         qreal pageHeightSn)
{
    pdf_obj* form = nullptr;
    fz_buffer* content = nullptr;
    fz_var(form);
    fz_var(content);
    
    QByteArray ops = colorOperands(color) + "rg\n";
    {
        for (int i = 0; i < pdfRects.size(); ++i) {
            const QRectF& pr = pdfRects[i];
            
            // Derived from the unzoomed page-space rect and scaled once, the
            // way renderRegion() does it. Deriving it from the PDF-space rect
            // instead would clear the 1.5 floor at a different text size.
            const qreal tSn = HighlightRegion::underlineThickness(snRects[i]);
            const qreal tPt = tSn * SN_TO_PDF_SCALE;
            
            switch (style) {
                case HighlightRegion::Style::Cover:
                    ops += operands({pr.x(), pr.y(), pr.width(), pr.height()}) + "re\n";
                    break;
                
                case HighlightRegion::Style::Underline:
                    // pr.y() is the lower edge in PDF space, so the bar sits
                    // on the baseline without any further flipping.
                    ops += operands({pr.x(), pr.y(), pr.width(), tPt}) + "re\n";
                    break;
                
                case HighlightRegion::Style::DottedUnderline: {
                    // Placed in page space and transformed by the shared circle
                    // helper, which keeps this identical to renderRegion().
                    const QRectF& sr = snRects[i];
                    const qreal step = tSn * HighlightRegion::DOT_SPACING_FACTOR;
                    if (step <= 0.0) break;
                    
                    const qreal y = sr.bottom() - tSn * 0.5;
                    const qreal firstX = sr.left() + tSn * 0.5;
                    const qreal lastX = sr.right() - tSn * 0.5;
                    if (lastX < firstX) break;
                    
                    for (qreal x = firstX; x <= lastX; x += step) {
                        appendCircle(ops, QPointF(x, y), tSn * 0.5, pageHeightSn);
                    }
                    break;
                }
                
                case HighlightRegion::Style::None:
                    break;
            }
        }
        
        // One fill for every subpath, as for strokes
        ops += "f\n";
    }
    
    fz_try(ctx) {
        content = fz_new_buffer_from_copied_data(
            ctx, reinterpret_cast<const unsigned char*>(ops.constData()), size_t(ops.size()));
        form = pdf_new_dict(ctx, outputDoc, 4);
        pdf_dict_put(ctx, form, PDF_NAME(Type), PDF_NAME(XObject));
        pdf_dict_put(ctx, form, PDF_NAME(Subtype), PDF_NAME(Form));
        pdf_dict_put_int(ctx, form, PDF_NAME(FormType), 1);
        pdf_dict_put_rect(ctx, form, PDF_NAME(BBox),
                          fz_make_rect(bbox.x(), bbox.y(),
                                       bbox.x() + bbox.width(),
                                       bbox.y() + bbox.height()));
        
        // Must be indirect before pdf_update_stream(), as in importPageAsXObject().
        form = pdf_add_object_drop(ctx, outputDoc, form);
        pdf_update_stream(ctx, outputDoc, form, content, 0);
    }
    fz_always(ctx) {
        if (content) fz_drop_buffer(ctx, content);
    }
    fz_catch(ctx) {
        qWarning() << "[MuPdfExporter] Failed to build highlight appearance:"
                   << fz_caught_message(ctx);
        pdf_drop_obj(ctx, form);
        return nullptr;
    }
    
    return form;
}

/// The first web address of a link, ready for a PDF. Empty if it has none.
static QByteArray webAddress(const LinkObject* link)
{
    for (const LinkSlot& slot : link->linkSlots) {
        if (slot.type != LinkSlot::Type::Url) {
            continue;
        }
        const QUrl url = QUrl::fromUserInput(slot.url.trimmed());  // "example.com" is one too
        if (url.isValid() && !url.isLocalFile() && url.scheme() != QLatin1String("javascript")) {
            return url.toEncoded();
        }
    }
    return QByteArray();
}

/// What a reader shows as the comment: the description, then the linked notes.
QString MuPdfExporter::highlightComment(const LinkObject* link) const
{
    QStringList parts;
    if (!link->description.isEmpty()) {
        parts.append(link->description);
    }
    for (const LinkSlot& slot : link->linkSlots) {
        if (slot.type != LinkSlot::Type::Markdown || slot.markdownNoteId.isEmpty()) {
            continue;
        }
        const QString path = m_document->notesPath() + QLatin1Char('/') + slot.markdownNoteId
            + QStringLiteral(".md");
        if (!QFile::exists(path)) {
            continue;
        }
        const MarkdownNote note = MarkdownNote::loadFromFile(path);
        const QString content = note.content.trimmed();
        const QString text = note.title.isEmpty() || content.isEmpty()
            ? note.title + content : note.title + QLatin1Char('\n') + content;
        if (!text.isEmpty()) {
            parts.append(text);
        }
    }
    return parts.join(QStringLiteral("\n\n"));
}

pdf_obj* MuPdfExporter::newWebLink(const QRectF& rectPt, const QByteArray& address)
{
    // Called inside fz_try: what fails here is dropped with the document
    pdf_obj* annot = pdf_new_dict(m_ctx, m_outputDoc, 6);
    pdf_dict_put(m_ctx, annot, PDF_NAME(Type), PDF_NAME(Annot));
    pdf_dict_put(m_ctx, annot, PDF_NAME(Subtype), PDF_NAME(Link));
    pdf_dict_put_rect(m_ctx, annot, PDF_NAME(Rect),
                      fz_make_rect(rectPt.left(), rectPt.top(), rectPt.right(), rectPt.bottom()));
    pdf_obj* border = pdf_dict_put_array(m_ctx, annot, PDF_NAME(Border), 3);
    for (int i = 0; i < 3; ++i) {
        pdf_array_push_int(m_ctx, border, 0);
    }
    pdf_obj* action = pdf_dict_put_dict(m_ctx, annot, PDF_NAME(A), 2);
    pdf_dict_put(m_ctx, action, PDF_NAME(S), PDF_NAME(URI));
    pdf_dict_put_string(m_ctx, action, PDF_NAME(URI), address.constData(), size_t(address.size()));
    return pdf_add_object_drop(m_ctx, m_outputDoc, annot);
}

pdf_obj* MuPdfExporter::buildAnnots(const Page* page, qreal pageHeightSn)
{
    if (!page || !m_ctx || !m_outputDoc) {
        return nullptr;
    }
    
    std::vector<const LinkObject*> highlights;
    std::vector<QPair<QRectF, QByteArray>> webLinks;  // page units, address
    for (const auto& obj : page->objects) {
        const LinkObject* link = dynamic_cast<const LinkObject*>(obj.get());
        if (!link || !link->visible || !isLayerShown(page, link->layerAffinity)) continue;
        if (const QByteArray address = webAddress(link); !address.isEmpty()) {
            // The badge isn't exported, but where it was still leads there
            const QVector<QRectF> rects = link->region.isEmpty()
                ? QVector<QRectF>{link->iconRect()} : usableHighlightRects(link);
            for (const QRectF& r : rects) {
                webLinks.push_back({r, address});
            }
        }
        // An empty region is a standalone link icon, which has no geometry to
        // export; None is the legacy select-only value and draws nothing.
        if (link->region.isEmpty()) continue;
        if (link->region.style == HighlightRegion::Style::None) continue;
        if (!link->region.color.isValid()) continue;
        highlights.push_back(link);
    }
    if (highlights.empty() && webLinks.empty()) {
        return nullptr;
    }
    
    // Ordered the way the page paints them, so where two highlights overlap the
    // later /Annots entry is the one the app draws on top.
    std::sort(highlights.begin(), highlights.end(),
              [](const LinkObject* a, const LinkObject* b) {
                  if (a->layerAffinity != b->layerAffinity) {
                      return a->layerAffinity < b->layerAffinity;
                  }
                  return a->zOrder < b->zOrder;
              });
    
    pdf_obj* annots = nullptr;
    fz_var(annots);
    
    fz_try(m_ctx) {
        annots = pdf_new_array(m_ctx, m_outputDoc, static_cast<int>(highlights.size() + webLinks.size()));
        
        for (const LinkObject* link : highlights) {
            const QVector<QRectF> snRects = usableHighlightRects(link);
            if (snRects.isEmpty()) continue;
            
            const QVector<QRectF> pdfRects = highlightRectsToPdfSpace(snRects, pageHeightSn);
            
            QRectF bbox;
            for (const QRectF& r : pdfRects) {
                bbox = bbox.isNull() ? r : bbox.united(r);
            }
            if (bbox.isNull()) continue;
            
            QColor color = link->region.color;
            if (m_options.darkenStrokes) {
                color = DarkModeUtils::darkenColorForExport(color);
            }
            
            pdf_obj* annot = pdf_new_dict(m_ctx, m_outputDoc, 12);
            pdf_dict_put(m_ctx, annot, PDF_NAME(Type), PDF_NAME(Annot));
            
            // Cover is a Highlight; both underline styles are Underline, which
            // is the closest standard type -- PDF has no dotted variant, so
            // DottedUnderline relies on the appearance stream below.
            pdf_dict_put(m_ctx, annot, PDF_NAME(Subtype),
                         link->region.style == HighlightRegion::Style::Cover
                             ? PDF_NAME(Highlight)
                             : PDF_NAME(Underline));
            
            pdf_dict_put_rect(m_ctx, annot, PDF_NAME(Rect),
                              fz_make_rect(bbox.x(), bbox.y(),
                                           bbox.x() + bbox.width(),
                                           bbox.y() + bbox.height()));
            
            // Quads describe the text that is marked, so they are the full line
            // rects for every style; only the appearance differs. Corner order
            // is upper-left, upper-right, lower-left, lower-right, which is
            // what producers and readers actually use.
            pdf_obj* quads = pdf_new_array(m_ctx, m_outputDoc, pdfRects.size() * 8);
            for (const QRectF& pr : pdfRects) {
                const qreal x0 = pr.x();
                const qreal x1 = pr.x() + pr.width();
                const qreal yLower = pr.y();
                const qreal yUpper = pr.y() + pr.height();
                pdf_array_push_real(m_ctx, quads, x0); pdf_array_push_real(m_ctx, quads, yUpper);
                pdf_array_push_real(m_ctx, quads, x1); pdf_array_push_real(m_ctx, quads, yUpper);
                pdf_array_push_real(m_ctx, quads, x0); pdf_array_push_real(m_ctx, quads, yLower);
                pdf_array_push_real(m_ctx, quads, x1); pdf_array_push_real(m_ctx, quads, yLower);
            }
            pdf_dict_put_drop(m_ctx, annot, PDF_NAME(QuadPoints), quads);
            
            // Colour is stored opaque and the transparency goes on /CA, so it
            // cannot be applied twice by also baking it into the appearance,
            // and a reader can still adjust it.
            pdf_obj* colorArray = pdf_new_array(m_ctx, m_outputDoc, 3);
            pdf_array_push_real(m_ctx, colorArray, color.redF());
            pdf_array_push_real(m_ctx, colorArray, color.greenF());
            pdf_array_push_real(m_ctx, colorArray, color.blueF());
            pdf_dict_put_drop(m_ctx, annot, PDF_NAME(C), colorArray);
            pdf_dict_put_real(m_ctx, annot, PDF_NAME(CA), color.alphaF());
            
            pdf_dict_put_int(m_ctx, annot, PDF_NAME(F), 4);  // Print
            pdf_dict_put_text_string(m_ctx, annot, PDF_NAME(T), "SpeedyNote");
            if (!link->id.isEmpty()) {
                pdf_dict_puts_drop(m_ctx, annot, "NM",
                                   pdf_new_text_string(m_ctx, link->id.toUtf8().constData()));
            }
            const QByteArray comment = highlightComment(link).toUtf8();
            if (!comment.isEmpty()) {
                pdf_dict_put_text_string(m_ctx, annot, PDF_NAME(Contents), comment.constData());
            }
            
            // Deliberately no /BM /Multiply: the app composites with plain
            // source-over, and multiply would not match what the user saw.
            pdf_obj* form = buildHighlightAppearance(m_ctx, m_outputDoc, snRects, pdfRects,
                                                     bbox, link->region.style,
                                                     color, pageHeightSn);
            if (form) {
                pdf_obj* ap = pdf_new_dict(m_ctx, m_outputDoc, 1);
                pdf_dict_put_drop(m_ctx, ap, PDF_NAME(N), form);
                pdf_dict_put_drop(m_ctx, annot, PDF_NAME(AP), ap);
            }
            
            // Annotations are referenced indirectly; readers need that to treat
            // them as editable objects rather than inert page furniture. Both
            // _drop calls hand over our references (the dict, then the ref).
            pdf_array_push_drop(m_ctx, annots, pdf_add_object_drop(m_ctx, m_outputDoc, annot));
        }
        
        // Last, so that they are on top, where a click finds them
        for (const auto& [rect, address] : webLinks) {
            const QRectF r = toPdfSpace(pageHeightSn).mapRect(rect);
            pdf_array_push_drop(m_ctx, annots, newWebLink(r, address));
        }
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to build annotations:"
                   << fz_caught_message(m_ctx);
        pdf_drop_obj(m_ctx, annots);
        return nullptr;
    }
    
    if (pdf_array_len(m_ctx, annots) == 0) {
        pdf_drop_obj(m_ctx, annots);
        return nullptr;
    }
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[MuPdfExporter] Built" << pdf_array_len(m_ctx, annots)
             << "annotation(s)";
    #endif
    return annots;
}

QByteArray MuPdfExporter::compressImage(const QImage& image, bool hasAlpha,
                                         const QSizeF& displaySizePt, int targetDpi)
{
    if (image.isNull()) {
        return QByteArray();
    }
    
    // Calculate if downsampling is needed
    // Display size is in PDF points (72 DPI)
    // Calculate the pixel size needed at target DPI
    QImage workImage = image;
    
    if (displaySizePt.width() > 0 && displaySizePt.height() > 0 && targetDpi > 0) {
        // Display size in inches
        qreal displayWidthInches = displaySizePt.width() / 72.0;
        qreal displayHeightInches = displaySizePt.height() / 72.0;
        
        // Required pixels at target DPI
        int requiredWidth = qRound(displayWidthInches * targetDpi);
        int requiredHeight = qRound(displayHeightInches * targetDpi);
        
        // Only downsample if image is larger than needed
        // (never upsample - that would increase file size without quality benefit)
        if (image.width() > requiredWidth || image.height() > requiredHeight) {
            // Calculate scale factor (maintain aspect ratio)
            qreal scaleX = static_cast<qreal>(requiredWidth) / image.width();
            qreal scaleY = static_cast<qreal>(requiredHeight) / image.height();
            qreal scale = qMin(scaleX, scaleY);
            
            int newWidth = qRound(image.width() * scale);
            int newHeight = qRound(image.height() * scale);
            
            // Ensure minimum size of 1x1
            newWidth = qMax(1, newWidth);
            newHeight = qMax(1, newHeight);
            
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "[MuPdfExporter] Downsampling image from"
                     << image.width() << "x" << image.height()
                     << "to" << newWidth << "x" << newHeight
                     << "(target:" << targetDpi << "DPI)";
            #endif
            // Use smooth transformation for high quality downsampling
            workImage = image.scaled(newWidth, newHeight, 
                                     Qt::KeepAspectRatio, 
                                     Qt::SmoothTransformation);
        }
    }
    
    // Compress the (possibly downsampled) image
    QByteArray result;
    QBuffer buffer(&result);
    buffer.open(QIODevice::WriteOnly);
    
    if (hasAlpha) {
        // PNG for images with transparency
        // PNG is lossless and preserves alpha channel
        if (!workImage.save(&buffer, "PNG")) {
            qWarning() << "[MuPdfExporter] Failed to compress image as PNG";
            return QByteArray();
        }
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[MuPdfExporter] Compressed image as PNG:" 
                 << workImage.width() << "x" << workImage.height()
                 << "->" << result.size() << "bytes";
        #endif
    } else {
        // JPEG for opaque images (photos)
        // JPEG is lossy but much smaller for photographic content
        // Quality 85 is a good balance between size and quality
        QImage opaqueImage = workImage;
        
        // Convert to RGB if necessary (JPEG doesn't support alpha)
        if (opaqueImage.hasAlphaChannel()) {
            // Create an opaque version by compositing on white background
            QImage rgb(opaqueImage.size(), QImage::Format_RGB888);
            rgb.fill(Qt::white);
            QPainter painter(&rgb);
            painter.drawImage(0, 0, opaqueImage);
            painter.end();
            opaqueImage = rgb;
        } else if (opaqueImage.format() != QImage::Format_RGB888 &&
                   opaqueImage.format() != QImage::Format_RGB32) {
            opaqueImage = opaqueImage.convertToFormat(QImage::Format_RGB888);
        }
        
        if (!opaqueImage.save(&buffer, "JPEG", 85)) {
            qWarning() << "[MuPdfExporter] Failed to compress image as JPEG";
            return QByteArray();
        }
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[MuPdfExporter] Compressed image as JPEG:" 
                 << workImage.width() << "x" << workImage.height()
                 << "->" << result.size() << "bytes";
        #endif
    }
    
    buffer.close();
    return result;
}

// ============================================================================
// Metadata and Outline (Phase 7 - TODO)
// ============================================================================

bool MuPdfExporter::writeMetadata()
{
    if (!m_outputDoc || !m_ctx) {
        return false;
    }
    
    fz_try(m_ctx) {
        // Get or create Info dictionary
        pdf_obj* info = pdf_dict_get(m_ctx, pdf_trailer(m_ctx, m_outputDoc), PDF_NAME(Info));
        if (!info) {
            info = pdf_new_dict(m_ctx, m_outputDoc, 8);
            pdf_dict_put_drop(m_ctx, pdf_trailer(m_ctx, m_outputDoc), PDF_NAME(Info), info);
        }
        
        // Copy metadata from source PDF if available
        if (m_sourceDoc) {
            // Copy Title
            char titleBuf[512] = {0};
            if (fz_lookup_metadata(m_ctx, m_sourceDoc, 
                                   "info:Title", titleBuf, sizeof(titleBuf)) > 0 && titleBuf[0]) {
                pdf_dict_put_text_string(m_ctx, info, PDF_NAME(Title), titleBuf);
            }
            
            // Copy Author
            char authorBuf[256] = {0};
            if (fz_lookup_metadata(m_ctx, m_sourceDoc,
                                   "info:Author", authorBuf, sizeof(authorBuf)) > 0 && authorBuf[0]) {
                pdf_dict_put_text_string(m_ctx, info, PDF_NAME(Author), authorBuf);
            }
            
            // Copy Subject
            char subjectBuf[512] = {0};
            if (fz_lookup_metadata(m_ctx, m_sourceDoc,
                                   "info:Subject", subjectBuf, sizeof(subjectBuf)) > 0 && subjectBuf[0]) {
                pdf_dict_put_text_string(m_ctx, info, PDF_NAME(Subject), subjectBuf);
            }
            
            // Copy Keywords
            char keywordsBuf[1024] = {0};
            if (fz_lookup_metadata(m_ctx, m_sourceDoc,
                                   "info:Keywords", keywordsBuf, sizeof(keywordsBuf)) > 0 && keywordsBuf[0]) {
                pdf_dict_put_text_string(m_ctx, info, PDF_NAME(Keywords), keywordsBuf);
            }
            
            // Copy Creator (original authoring application)
            char creatorBuf[256] = {0};
            if (fz_lookup_metadata(m_ctx, m_sourceDoc,
                                   "info:Creator", creatorBuf, sizeof(creatorBuf)) > 0 && creatorBuf[0]) {
                pdf_dict_put_text_string(m_ctx, info, PDF_NAME(Creator), creatorBuf);
            }
        }
        
        // Add/override Producer with SpeedyNote attribution
        pdf_dict_put_text_string(m_ctx, info, PDF_NAME(Producer), "SpeedyNote 1.0");
        
        // Update ModDate to current time (PDF date format: D:YYYYMMDDHHmmSS)
        QDateTime now = QDateTime::currentDateTime();
        QString modDateStr = QStringLiteral("D:%1").arg(now.toString("yyyyMMddHHmmss"));
        QByteArray modDateUtf8 = modDateStr.toUtf8();
        pdf_dict_put_text_string(m_ctx, info, PDF_NAME(ModDate), modDateUtf8.constData());
        
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[MuPdfExporter] Wrote metadata, ModDate:" << modDateStr;
        #endif
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to write metadata:" << fz_caught_message(m_ctx);
        return false;
    }
    
    return true;
}

bool MuPdfExporter::writeOutline(const QVector<int>& exportedPages)
{
    // OUT2: write bookmarks straight from Document::aggregatedOutline() - the exact
    // tree the on-screen outline panel shows. That tree already merges every
    // contributing PDF source (primary + imported), groups multiple sources under
    // titled roots, prunes with TOC coverage-span semantics, and floor-redirects
    // each surviving entry to a page that is actually present in the document.
    //
    // The previous per-source approach re-loaded raw fz_outlines and trimmed by an
    // EXACT page hit, so an imported page subset (whose bookmark targets rarely land
    // exactly on an imported page) lost all of its bookmarks. Consuming the
    // aggregated tree keeps export and panel identical and fixes that.
    if (!m_outputDoc || !m_ctx || !m_document) {
        return true;  // Not an error, just nothing to do
    }

    const QVector<PdfOutlineItem> outline = m_document->aggregatedOutline();
    if (outline.isEmpty()) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[MuPdfExporter] No aggregated outline, skipping";
        #endif
        return true;
    }

    // notebook page index -> export (output) page index for the pages being written.
    std::unordered_map<int, int> notebookToExport;
    notebookToExport.reserve(static_cast<size_t>(exportedPages.size()));
    for (int i = 0; i < exportedPages.size(); ++i) {
        notebookToExport[exportedPages[i]] = i;
    }

    // Resolve an aggregated item to its output page index. Items carry
    // (sourceId, targetPage) in the source's ORIGINAL page space; reachable
    // entries already point at a present page (aggregatedOutline floor-redirects),
    // while headers/roots and inert context entries have targetPage < 0 (or resolve
    // to a page outside this export) and become destination-less titles.
    Document* doc = m_document;
    auto exportIndexOf = [doc, &notebookToExport](const PdfOutlineItem& it) -> int {
        if (it.targetPage < 0) {
            return -1;
        }
        const int nb = doc->notebookPageIndexForSourcePage(it.sourceId, it.targetPage);
        if (nb < 0) {
            return -1;
        }
        auto f = notebookToExport.find(nb);
        return (f != notebookToExport.end()) ? f->second : -1;
    };

    fz_try(m_ctx) {
        pdf_obj* root = buildAggregatedOutline(m_ctx, m_outputDoc, outline, exportIndexOf);
        if (root) {
            pdf_obj* catalog = pdf_dict_get(m_ctx, pdf_trailer(m_ctx, m_outputDoc), PDF_NAME(Root));
            if (catalog) {
                pdf_dict_put(m_ctx, catalog, PDF_NAME(Outlines), root);
                pdf_dict_put(m_ctx, catalog, PDF_NAME(PageMode), PDF_NAME(UseOutlines));
            }
            pdf_drop_obj(m_ctx, root);
        }
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to write outline:" << fz_caught_message(m_ctx);
        return false;
    }

    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[MuPdfExporter] Wrote aggregated outline with" << outline.size() << "top-level item(s)";
    #endif
    return true;
}

/**
 * OUT2: recursively build the exported bookmark tree from a Document
 * aggregatedOutline() subtree. Every item in the passed vector is emitted (the
 * aggregated tree is already pruned/greyed upstream): items whose exportIndexOf()
 * resolves get a /Dest [page /Fit]; headers, source roots and inert context
 * entries are emitted as destination-less titles. Returns the container dict
 * (Type /Outlines) holding these items, or nullptr for an empty level.
 *
 * Outline items MUST be indirect objects (pdf_add_object): pdf_save_document
 * otherwise recurses infinitely in pdf_set_obj_parent while serializing the tree.
 */
static pdf_obj* buildAggregatedOutline(fz_context* ctx, pdf_document* outputDoc,
                                       const QVector<PdfOutlineItem>& items,
                                       const std::function<int(const PdfOutlineItem&)>& exportIndexOf)
{
    if (items.isEmpty() || !outputDoc || !ctx) {
        return nullptr;
    }

    struct Built { const PdfOutlineItem* item; pdf_obj* obj; };
    std::vector<Built> entries;
    entries.reserve(static_cast<size_t>(items.size()));

    for (const PdfOutlineItem& it : items) {
        // Recurse first so children exist before we wire First/Last/Count.
        pdf_obj* childContainer = it.children.isEmpty()
            ? nullptr
            : buildAggregatedOutline(ctx, outputDoc, it.children, exportIndexOf);

        // One reference per item, held in `entries` and dropped below.
        pdf_obj* item = pdf_add_object_drop(ctx, outputDoc, pdf_new_dict(ctx, outputDoc, 6));

        const QByteArray titleUtf8 = it.title.toUtf8();
        if (!titleUtf8.isEmpty()) {
            pdf_dict_put_text_string(ctx, item, PDF_NAME(Title), titleUtf8.constData());
        }

        const int exportIdx = exportIndexOf(it);
        if (exportIdx >= 0) {
            pdf_obj* dest = pdf_new_array(ctx, outputDoc, 2);
            pdf_obj* pageRef = pdf_lookup_page_obj(ctx, outputDoc, exportIdx);
            pdf_array_push(ctx, dest, pageRef);
            pdf_array_push(ctx, dest, PDF_NAME(Fit));
            pdf_dict_put_drop(ctx, item, PDF_NAME(Dest), dest);
        }

        if (childContainer) {
            pdf_obj* firstChild = pdf_dict_get(ctx, childContainer, PDF_NAME(First));
            pdf_obj* lastChild = pdf_dict_get(ctx, childContainer, PDF_NAME(Last));
            const int childCount = pdf_dict_get_int(ctx, childContainer, PDF_NAME(Count));
            if (firstChild && lastChild) {
                pdf_dict_put(ctx, item, PDF_NAME(First), firstChild);
                pdf_dict_put(ctx, item, PDF_NAME(Last), lastChild);
                for (pdf_obj* child = firstChild; child;
                     child = pdf_dict_get(ctx, child, PDF_NAME(Next))) {
                    pdf_dict_put(ctx, child, PDF_NAME(Parent), item);
                }
                // Count sign encodes open/closed; magnitude is the direct child count.
                const int count = it.isOpen ? childCount : -childCount;
                if (count != 0) {
                    pdf_dict_put_int(ctx, item, PDF_NAME(Count), count);
                }
            }
            // The children now hang off this item; the container was only a carrier.
            pdf_drop_obj(ctx, childContainer);
        }

        entries.push_back({&it, item});
    }

    // Link siblings with Prev/Next.
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) {
            pdf_dict_put(ctx, entries[i].obj, PDF_NAME(Prev), entries[i - 1].obj);
        }
        if (i + 1 < entries.size()) {
            pdf_dict_put(ctx, entries[i].obj, PDF_NAME(Next), entries[i + 1].obj);
        }
    }

    pdf_obj* container = pdf_add_object_drop(ctx, outputDoc, pdf_new_dict(ctx, outputDoc, 4));
    pdf_dict_put(ctx, container, PDF_NAME(Type), PDF_NAME(Outlines));
    pdf_dict_put(ctx, container, PDF_NAME(First), entries.front().obj);
    pdf_dict_put(ctx, container, PDF_NAME(Last), entries.back().obj);
    pdf_dict_put_int(ctx, container, PDF_NAME(Count), static_cast<int>(entries.size()));
    for (const Built& b : entries) {
        pdf_dict_put(ctx, b.obj, PDF_NAME(Parent), container);
        pdf_drop_obj(ctx, b.obj);  // the container and siblings reference it now
    }

    return container;  // a new reference: the caller drops it
}

// ============================================================================
// Finalization
// ============================================================================

bool MuPdfExporter::saveDocument(const QString& outputPath)
{
    if (!m_outputDoc || !m_ctx) {
        return false;
    }
    
    QByteArray pathUtf8 = outputPath.toUtf8();
    
    fz_try(m_ctx) {
        // Write PDF with default options
        pdf_write_options opts = pdf_default_write_options;
        opts.do_compress = 1;       // Compress streams
        opts.do_compress_images = 1; // Compress images
        opts.do_compress_fonts = 1;  // Compress fonts
        
        pdf_save_document(m_ctx, m_outputDoc, pathUtf8.constData(), &opts);
    }
    fz_catch(m_ctx) {
        qWarning() << "[MuPdfExporter] Failed to save document:" << fz_caught_message(m_ctx);
        return false;
    }
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[MuPdfExporter] Saved to" << outputPath;
    #endif
    return true;
}

#endif // SPEEDYNOTE_MUPDF_EXPORT

