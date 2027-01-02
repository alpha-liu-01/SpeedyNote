#include "TextBoxObject.h"

#include "../text/HandFonts.h"
#include "../core/DarkPaper.h"
#include "../core/UnknownFields.h"
#include "../core/DarkModeUtils.h"
#include "../text/PlainLetters.h"
#include "../text/QuietDocument.h"

#include <QAbstractTextDocumentLayout>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextLayout>
#include <QTextList>
#include <QTextOption>
#include <QPen>
#include <QTransform>
#include <QVector>
#include <QtNumeric>
#include <qmath.h>

namespace {

bool isMarkdownText(const QString& value)
{
    return value.contains(QLatin1Char('#'))
        || value.contains(QLatin1Char('*'))
        || value.contains(QLatin1Char('`'))
        || value.contains(QLatin1String("- "))
        || value.contains(QLatin1Char('>'))
        || value.contains(QLatin1Char('['));
}

// A blank row typed next to one of these lines is Markdown structure rather
// than empty space: it separates list items, closes a table, quote or HTML
// block, belongs to an indented code block, or decides whether a run of dashes
// underlines a heading. Filling such a row in would change what the text means.
bool blankLineCarriesStructure(const QString& line)
{
    if (line.startsWith(QLatin1Char('\t'))
        || line.startsWith(QLatin1String("    "))) {
        return true;
    }
    if (line.contains(QLatin1Char('|')))
        return true;

    int indent = 0;
    while (indent < line.size() && line.at(indent) == QLatin1Char(' '))
        ++indent;
    if (indent >= line.size())
        return false;

    const QChar first = line.at(indent);
    if (first == QLatin1Char('>') || first == QLatin1Char('<'))
        return true;

    bool onlyRuleCharacters = true;
    for (int i = indent; i < line.size() && onlyRuleCharacters; ++i) {
        const QChar c = line.at(i);
        onlyRuleCharacters = c == QLatin1Char('-') || c == QLatin1Char('=')
            || c == QLatin1Char('_') || c == QLatin1Char('*')
            || c == QLatin1Char(' ');
    }
    if (onlyRuleCharacters)
        return true;

    const auto markerEndsBullet = [&](int markerEnd) {
        return markerEnd >= line.size()
            || line.at(markerEnd) == QLatin1Char(' ')
            || line.at(markerEnd) == QLatin1Char('\t');
    };
    if (first == QLatin1Char('-') || first == QLatin1Char('*')
        || first == QLatin1Char('+')) {
        return markerEndsBullet(indent + 1);
    }
    if (first.isDigit()) {
        int end = indent;
        while (end < line.size() && line.at(end).isDigit())
            ++end;
        if (end < line.size()
            && (line.at(end) == QLatin1Char('.')
                || line.at(end) == QLatin1Char(')'))) {
            return markerEndsBullet(end + 1);
        }
    }
    return false;
}

/// A tag of HTML, or a comment. Not an address in <>, nor what StyledText has escaped.
const QRegularExpression& htmlTag()
{
    static const QRegularExpression tag(QStringLiteral(R"((?<!\\)(?:\\\\)*<(?:([/]?)([A-Za-z][A-Za-z0-9-]*)(?=[\s/>]|$)|[!?]))"),
                                        QRegularExpression::MultilineOption);
    return tag;
}

/// Qt leaves out everything after a tag that isn't closed: "vector<int> v", "one<br>two".
bool isHtmlWhole(const QString& markdown)
{
    QStringList open;
    for (auto it = htmlTag().globalMatch(markdown); it.hasNext();) {
        const QRegularExpressionMatch tag = it.next();
        const QString name = tag.captured(2).toLower();
        if (name.isEmpty()) {
            return false;
        }
        if (tag.capturedLength(1) == 0) {
            open.append(name);
        } else if (open.isEmpty() || open.takeLast() != name) {
            return false;
        }
    }
    return open.isEmpty();
}

/// Nothing of it is left out, if it can be helped.
void readMarkdown(QTextDocument& document, const QString& markdown)
{
    QTextDocument::MarkdownFeatures how = QTextDocument::MarkdownDialectGitHub;
    if (!isHtmlWhole(markdown)) {
        how |= QTextDocument::MarkdownNoHTML;
    }
    document.setMarkdown(markdown, how);
}

/// It would lose something as a StyledText: HTML, a picture (without a description, Qt leaves it
/// out), addresses that are named once for several links, or what looks like the head of a file.
bool hasMoreThanWords(const QString& markdown)
{
    static const QRegularExpression named(QStringLiteral("^ {0,3}\\[[^\\]]+\\]:"), QRegularExpression::MultilineOption);
    return markdown.contains(QLatin1String("![")) || markdown.startsWith(QLatin1String("---\n"))
        || markdown.contains(htmlTag()) || markdown.contains(named);
}

QString markdownWithPreservedSoftBreaks(const QString& source)
{
    QString normalized = source;
    normalized.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    QStringList lines = normalized.split(
        QLatin1Char('\n'), Qt::KeepEmptyParts);

    auto fenceAtStart = [](const QString& line, QChar* character,
                           int* length) {
        int offset = 0;
        while (offset < line.size() && offset < 3
               && line.at(offset) == QLatin1Char(' ')) {
            ++offset;
        }
        if (offset >= line.size())
            return false;
        const QChar candidate = line.at(offset);
        if (candidate != QLatin1Char('`')
            && candidate != QLatin1Char('~')) {
            return false;
        }
        int count = 0;
        while (offset + count < line.size()
               && line.at(offset + count) == candidate) {
            ++count;
        }
        if (count < 3)
            return false;
        *character = candidate;
        *length = count;
        return true;
    };

    // Flag fenced code up front, delimiters included, so neither pass below
    // rewrites text the user expects to survive verbatim.
    QVector<bool> fenced(lines.size(), false);
    {
        bool inFence = false;
        QChar fenceCharacter;
        int fenceLength = 0;
        for (int i = 0; i < lines.size(); ++i) {
            QChar marker;
            int markerLength = 0;
            if (fenceAtStart(lines[i], &marker, &markerLength)) {
                if (!inFence) {
                    inFence = true;
                    fenceCharacter = marker;
                    fenceLength = markerLength;
                } else if (marker == fenceCharacter
                           && markerLength >= fenceLength) {
                    inFence = false;
                }
                fenced[i] = true;
                continue;
            }
            fenced[i] = inFence;
        }
    }

    // Markdown folds any run of blank lines into a single paragraph break, so
    // the empty rows a user typed between two lines of prose disappear. Park a
    // non-breaking space on each one and the hard-break pass below turns it
    // into a real, empty-looking row of the same paragraph.
    for (int i = 0; i < lines.size(); ++i) {
        if (fenced[i] || !lines[i].isEmpty())
            continue;

        int before = i - 1;
        while (before >= 0 && lines[before].isEmpty())
            --before;
        int after = i + 1;
        while (after < lines.size() && lines[after].isEmpty())
            ++after;
        // Blank runs before the first or after the last line of text render as
        // nothing either way, so leave the source alone.
        if (before < 0 || after >= lines.size())
            continue;
        if (fenced[before] || fenced[after])
            continue;
        if (blankLineCarriesStructure(lines[before])
            || blankLineCarriesStructure(lines[after])) {
            continue;
        }
        lines[i] = QString(QChar(0x00A0));
    }

    for (int i = 0; i + 1 < lines.size(); ++i) {
        if (fenced[i])
            continue;
        QString& line = lines[i];
        const bool indentedCode =
            line.startsWith(QLatin1Char('\t'))
            || line.startsWith(QLatin1String("    "));
        const bool nextLineHasContent = !lines[i + 1].isEmpty();
        const bool finalTrailingBreak = i + 1 == lines.size() - 1;
        if (!indentedCode && !line.isEmpty()
            && (nextLineHasContent || finalTrailingBreak)
            && !line.endsWith(QLatin1String("  "))
            && !line.endsWith(QLatin1Char('\\'))
            && !line.endsWith(QLatin1String("<br>"))
            && !line.endsWith(QLatin1String("<br/>"))
            && !line.endsWith(QLatin1String("<br />"))) {
            line.append(QLatin1String("  "));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

Qt::Alignment horizontalAlignment(TextAlignment alignment)
{
    switch (alignment) {
    case TextAlignment::Center: return Qt::AlignHCenter;
    case TextAlignment::Right: return Qt::AlignRight;
    default: return Qt::AlignLeft;
    }
}

bool validPositive(qreal value)
{
    return qIsFinite(value) && value > 0.0;
}

qreal headingRatio(int level)
{
    static constexpr qreal ratios[] = {1.6, 1.5, 1.4, 1.3, 1.2, 1.1};
    return (level >= 1 && level <= 6) ? ratios[level - 1] : 1.0;
}

void applyAlignment(QTextDocument& document, TextAlignment alignment)
{
    QTextCursor cursor(&document);
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        QTextBlockFormat format = block.blockFormat();
        format.setAlignment(horizontalAlignment(alignment));
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
}

// A fragment only carries a deliberate family when the Markdown importer set
// one (inline code spans). Everything else reports the application default
// through QTextCharFormat::font(), which must not win over the box family.
bool hasExplicitFontFamily(const QTextCharFormat& format)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 13, 0)
    if (format.hasProperty(QTextFormat::FontFamilies))
        return true;
#endif
    return format.hasProperty(QTextFormat::FontFamily);
}

void applyHeadingSizes(QTextDocument& document, const QFont& baseFont,
                       qreal basePixelSize)
{
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const int level =
            block.blockFormat().property(QTextFormat::HeadingLevel).toInt();
        if (level < 1 || level > 6)
            continue;

        const int pixelSize =
            qMax(1, qRound(basePixelSize * headingRatio(level)));
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid())
                continue;

            QTextCharFormat format = fragment.charFormat();
            format.clearProperty(QTextFormat::FontSizeAdjustment);
            format.clearProperty(QTextFormat::FontPointSize);

            QFont font = format.font();
            if (!hasExplicitFontFamily(format)
                && !baseFont.family().isEmpty()) {
                font.setFamilies(baseFont.families());  // all: Chinese has a font of its own
            }
            font.setPixelSize(pixelSize);
            font.setBold(true);
            format.setFont(font);

            QTextCursor cursor(&document);
            cursor.setPosition(fragment.position());
            cursor.setPosition(fragment.position() + fragment.length(),
                               QTextCursor::KeepAnchor);
            // Start from the fragment's full format so anchors/italic/code
            // styling survive while the Markdown importer's heading-size
            // adjustment is replaced by SpeedyNote's versioned ratio.
            cursor.setCharFormat(format);
        }
    }
}

void applyFontColor(QTextDocument& document, const QColor& color)
{
    QTextCursor cursor(&document);
    cursor.select(QTextCursor::Document);
    QTextCharFormat format;
    format.setForeground(QBrush(color));
    cursor.mergeCharFormat(format);
}

QRectF documentRangeRect(const QTextDocument& document, int start, int end)
{
    if (start < 0 || end <= start)
        return QRectF();

    QRectF result;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const int blockStart = block.position();
        const int blockEnd = blockStart + block.length();
        if (end <= blockStart)
            break;
        if (start >= blockEnd || !block.layout())
            continue;

        const int localStart = qMax(0, start - blockStart);
        const int localEnd = qMin(block.length() - 1, end - blockStart);
        const QRectF blockRect =
            document.documentLayout()->blockBoundingRect(block);

        const QTextLayout* layout = block.layout();
        for (int i = 0; i < layout->lineCount(); ++i) {
            const QTextLine line = layout->lineAt(i);
            const int lineStart = line.textStart();
            const int lineEnd = lineStart + line.textLength();
            const int selectionStart = qMax(localStart, lineStart);
            const int selectionEnd = qMin(localEnd, lineEnd);
            if (selectionEnd <= selectionStart)
                continue;

            const qreal x1 = line.cursorToX(selectionStart);
            qreal x2 = line.cursorToX(selectionEnd);
            if (x2 <= x1)
                x2 = x1 + 1.0;
            const QRectF lineRect(x1, blockRect.top() + line.y(),
                                  x2 - x1, line.height());
            result = result.isNull() ? lineRect : result.united(lineRect);
        }
    }
    return result;
}

bool sameLayoutInput(const TextBoxLayoutInput& a, const TextBoxLayoutInput& b)
{
    if (a.textLayoutVersion != b.textLayoutVersion
        || a.userTextBox != b.userTextBox || a.fonts != b.fonts) {
        return false;
    }

    // Versioned layout derives height from the text, so the stored height is an
    // output of the previous build. Comparing it would invalidate the cache on
    // every reflow that writes that output back, forcing a second full build.
    const bool versioned =
        a.userTextBox
        && a.textLayoutVersion == TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
    const bool sameSize = versioned
        ? qFuzzyCompare(1.0 + a.objectSize.width(),
                        1.0 + b.objectSize.width())
        : a.objectSize == b.objectSize;

    return sameSize
        && a.text == b.text
        && a.styled == b.styled
        && a.fontFamily == b.fontFamily
        && qFuzzyCompare(1.0 + a.fontSize, 1.0 + b.fontSize)
        && a.fontColor == b.fontColor
        && a.alignment == b.alignment
        && a.lineStep == b.lineStep
        && qFuzzyCompare(1.0 + a.legacyZoom, 1.0 + b.legacyZoom);
}

} // namespace

TextBoxLayoutResult::TextBoxLayoutResult() = default;
TextBoxLayoutResult::~TextBoxLayoutResult() = default;
TextBoxObject::~TextBoxObject() = default;

QColor TextBoxObject::defaultBackgroundColor(bool darkMode)
{
    return darkMode ? QColor(40, 40, 40, 180) : QColor(255, 255, 255, 180);
}

void TextBoxLayoutResult::draw(QPainter& painter, const QRectF& clip) const
{
    if (!textColor.isValid()) {
        document->drawContents(&painter, clip);
        return;
    }
    QAbstractTextDocumentLayout::PaintContext context;
    context.clip = clip;
    context.palette.setColor(QPalette::Text, textColor);
    painter.setClipRect(clip);
    document->documentLayout()->draw(&painter, context);
}

QVector<QRectF> TextBoxLayoutResult::findTextRects(
    const QString& query, bool caseSensitive, bool wholeWord) const
{
    QVector<QRectF> rects;
    if (!document || query.isEmpty())
        return rects;

    const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const QString plainQuery = plainLetters(query);
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        const QString text = plainLetters(block.text().replace(QChar::Nbsp, QLatin1Char(' ')));
        const auto isPart = [&text](qsizetype at) {
            return at >= 0 && at < text.size() && (text.at(at).isLetterOrNumber() || text.at(at) == QLatin1Char('_'));
        };
        qsizetype at = text.indexOf(plainQuery, 0, cs);
        while (at >= 0) {
            const qsizetype end = at + plainQuery.size();
            if (wholeWord && (isPart(at - 1) || isPart(end))) {
                at = text.indexOf(plainQuery, at + 1, cs);
                continue;
            }
            const QRectF rect = documentRangeRect(*document, block.position() + int(at), block.position() + int(end));
            if (!rect.isNull()) {
                rects.append(QRectF(contentRect.topLeft() + rect.topLeft() * renderScale, rect.size() * renderScale));
            }
            at = text.indexOf(plainQuery, end, cs);
        }
    }
    // A formula is found by its LaTeX
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!StyledText::isFormula(f.charFormat()) || !StyledText::formulaOf(f.charFormat()).text.contains(query, cs))
                continue;
            for (int i = f.position(); i < f.position() + f.length(); ++i) {
                const QRectF rect = documentRangeRect(*document, i, i + 1);
                if (!rect.isNull())
                    rects.append(QRectF(contentRect.topLeft() + rect.topLeft() * renderScale, rect.size() * renderScale));
            }
        }
    }
    return rects;
}

QString TextBoxLayoutResult::anchorAtObjectPoint(
    const QPointF& objectPoint) const
{
    if (!document || renderScale <= 0.0 || !contentRect.contains(objectPoint))
        return QString();

    const QPointF documentPoint =
        (objectPoint - contentRect.topLeft()) / renderScale;
    int cursorPosition =
        document->documentLayout()->hitTest(documentPoint, Qt::FuzzyHit);
    if (cursorPosition < 0)
        return QString();

    QTextCursor cursor(document.get());
    cursor.setPosition(cursorPosition);
    QString href = cursor.charFormat().anchorHref();
    if (href.isEmpty() && cursorPosition + 1 < document->characterCount()) {
        cursor.setPosition(cursorPosition + 1);
        href = cursor.charFormat().anchorHref();
    }
    return href;
}

// ---------------------------------------------------------------------------
// Markdown detection and layout
// ---------------------------------------------------------------------------

bool TextBoxObject::isMarkdown() const
{
    return isMarkdownText(text);
}

bool TextBoxObject::usesCurrentLayout() const
{
    return type() == QLatin1String("textbox")
        && textLayoutVersion == CURRENT_TEXT_LAYOUT_VERSION;
}

bool TextBoxObject::usesLegacyLayout() const
{
    return type() == QLatin1String("textbox") && textLayoutVersion == 0;
}

TextBoxLayoutInput TextBoxObject::layoutInput(qreal legacyZoom) const
{
    TextBoxLayoutInput input;
    input.text = text;
    input.styled = styled;
    input.fontFamily = fontFamily;
    input.fontSize = fontSize;
    input.fontColor = fontColor;
    input.alignment = alignment;
    input.objectSize = size;
    input.textLayoutVersion = textLayoutVersion;
    input.lineStep = lineStep;
    input.userTextBox = type() == QLatin1String("textbox");
    input.legacyZoom = validPositive(legacyZoom) ? legacyZoom : 1.0;
    input.fonts = HandFonts::changes();
    return input;
}

std::unique_ptr<TextBoxLayoutResult> TextBoxObject::buildLayout(
    const TextBoxLayoutInput& input)
{
    auto result = std::make_unique<TextBoxLayoutResult>();
    result->versioned =
        input.userTextBox
        && input.textLayoutVersion == CURRENT_TEXT_LAYOUT_VERSION;

    const qreal zoom = validPositive(input.legacyZoom) ? input.legacyZoom : 1.0;
    const qreal padding = result->versioned
        ? CONTENT_PADDING
        : LEGACY_SCREEN_PADDING / zoom;
    const qreal contentWidth = qMax<qreal>(
        1.0, input.objectSize.width() - 2.0 * padding);
    const qreal contentHeight = qMax<qreal>(
        1.0, input.objectSize.height() - 2.0 * padding);
    result->contentRect =
        QRectF(padding, padding, contentWidth, contentHeight);
    result->plainAlignment = horizontalAlignment(input.alignment);

    const bool useMarkdown =
        result->versioned || isMarkdownText(input.text);
    result->markdownDocument = useMarkdown;

    QFont baseFont;
    if (!input.fontFamily.isEmpty())
        baseFont.setFamilies(HandFonts::families(input.fontFamily));

    qreal basePixelSize = input.fontSize;
    if (result->versioned && !validPositive(basePixelSize))
        basePixelSize = DEFAULT_BASE_FONT_SIZE;

    if (!useMarkdown && !validPositive(basePixelSize)) {
        basePixelSize = input.objectSize.height() * 0.75;
        if (validPositive(basePixelSize)) {
            QFont probe = baseFont;
            probe.setPixelSize(qMax(1, qRound(basePixelSize)));
            QFontMetricsF metrics(probe);
            const qreal textWidth = metrics.horizontalAdvance(input.text);
            if (textWidth > contentWidth && textWidth > 0.0)
                basePixelSize *= contentWidth / textWidth;
        }
        result->legacySingleLine = true;
    }

    if (validPositive(basePixelSize)) {
        const int pixelSize = result->versioned
            ? qRound(basePixelSize)
            : static_cast<int>(basePixelSize);
        baseFont.setPixelSize(qMax(1, pixelSize));
    }
    result->plainFont = baseFont;

    result->document = std::make_unique<QuietDocument>();
    result->document->setDocumentMargin(0.0);

    if (result->versioned) {
        const TextBase base{input.fontFamily, basePixelSize, input.fontColor, input.alignment, input.lineStep};
        if (!input.styled.isNull()) {
            result->document->setTextWidth(contentWidth);  // for formulas that are wider
            input.styled.fill(*result->document, base);
            result->textColor = input.fontColor;
        } else {
            result->document->setDefaultFont(baseFont);
            readMarkdown(*result->document, markdownWithPreservedSoftBreaks(input.text));
            applyHeadingSizes(*result->document, baseFont, basePixelSize);
            applyAlignment(*result->document, input.alignment);
            applyFontColor(*result->document, input.fontColor);
        }
        result->document->setTextWidth(contentWidth);

        if (base.lines > 0.0) {
            const StyledText::OnLines on = StyledText::putOnLines(*result->document, base);
            result->contentRect = QRectF(CONTENT_PADDING, on.top, contentWidth, on.height - on.top);
            result->normalizedHeight = on.height;
            return result;
        }

        const qreal lineHeight = QFontMetricsF(baseFont).height();
        const qreal measuredHeight =
            qMax(lineHeight, result->document->documentLayout()
                                 ->documentSize().height());
        result->normalizedHeight =
            qCeil(measuredHeight + 2.0 * CONTENT_PADDING);
        result->contentRect.setHeight(measuredHeight);
        return result;
    }

    // Keep the legacy document setup order and scaling semantics intact.
    if (useMarkdown) {
        readMarkdown(*result->document, input.text);
        applyFontColor(*result->document, input.fontColor);
        result->document->setTextWidth(contentWidth);
        applyAlignment(*result->document, input.alignment);
        result->document->setDefaultFont(baseFont);

        if (!validPositive(input.fontSize)) {
            const qreal documentHeight =
                result->document->documentLayout()->documentSize().height();
            if (documentHeight > contentHeight && documentHeight > 0.0)
                result->renderScale = contentHeight / documentHeight;
        }
    } else {
        result->document->setDefaultFont(baseFont);
        result->document->setPlainText(input.text);
        applyAlignment(*result->document, input.alignment);
        applyFontColor(*result->document, input.fontColor);
        result->document->setTextWidth(contentWidth);
        if (result->legacySingleLine) {
            const qreal lineHeight =
                result->document->documentLayout()->documentSize().height();
            result->contentRect.moveTop(
                qMax<qreal>(0.0,
                            (input.objectSize.height() - lineHeight) / 2.0));
            result->contentRect.setHeight(lineHeight);
        }
    }
    result->normalizedHeight = input.objectSize.height();
    return result;
}

const TextBoxLayoutResult* TextBoxObject::ensureLayout(qreal legacyZoom) const
{
    const TextBoxLayoutInput input = layoutInput(legacyZoom);
    if (!m_cachedLayout || !m_hasCachedLayoutInput
        || !sameLayoutInput(input, m_cachedLayoutInput)) {
        m_cachedLayout = buildLayout(input);
        m_cachedLayoutInput = input;
        m_hasCachedLayoutInput = true;
    }

    // A document saved on another machine can carry a height measured with a
    // font this one substitutes. Rendering clips to the stored height, so
    // trusting it would silently cut text off with nothing to explain why.
    // Height is derived state rather than user intent, so adopt the measured
    // value. The const_cast keeps ensureLayout() usable from render and search;
    // no page is marked dirty, so opening a document still writes nothing.
    if (m_cachedLayout && m_cachedLayout->versioned
        && m_cachedLayout->normalizedHeight > size.height()) {
        const_cast<TextBoxObject*>(this)->size.setHeight(
            m_cachedLayout->normalizedHeight);
    }

    return m_cachedLayout.get();
}

void TextBoxObject::invalidateLayoutCache() const
{
    m_cachedLayout.reset();
    m_hasCachedLayoutInput = false;
}

void TextBoxObject::setText(const QString& markdown)
{
    if (text != markdown || !styled.isNull()) {
        styled = text == markdown ? styled : StyledText();
        text = markdown;
    }
}

void TextBoxObject::setStyled(const StyledText& content)
{
    if (!content.isNull() && styled != content) {
        styled = content;
        text = content.isEmpty() ? QString() : content.toMarkdown();
    }
}

TextBase TextBoxObject::textBase() const
{
    return {fontFamily, validPositive(fontSize) ? fontSize : DEFAULT_BASE_FONT_SIZE,
            fontColor, alignment, lineStep};
}

StyledText TextBoxObject::asStyled() const
{
    if (!styled.isNull()) {
        return styled;
    }
    if (text.isEmpty()) {
        return StyledText({TextParagraph()});
    }
    if (type() != QLatin1String("textbox") || (usesLegacyLayout() && !isMarkdown())) {
        return StyledText::fromPlain(text);
    }
    const QString markdown = markdownWithPreservedSoftBreaks(text);
    if (hasMoreThanWords(markdown)) {
        return {};
    }
    QuietDocument document;
    readMarkdown(document, markdown);
    return StyledText::ofForeign(document, false);
}

bool TextBoxObject::isNothing(const InsertedObject& object)
{
    if (object.type() != QLatin1String("textbox")) {
        return false;
    }
    const auto& box = static_cast<const TextBoxObject&>(object);
    return box.text.trimmed().isEmpty() && !box.showBorder && box.backgroundColor.alpha() == 0;
}

QString TextBoxObject::plainText() const
{
    return styled.isNull() ? text : styled.toPlain();
}

TextBoxState TextBoxObject::captureState() const
{
    TextBoxState state;
    state.text = text;
    state.styled = styled;
    state.fontFamily = fontFamily;
    state.fontSize = fontSize;
    state.fontColor = fontColor;
    state.backgroundColor = backgroundColor;
    state.alignment = alignment;
    state.showBorder = showBorder;
    state.textLayoutVersion = textLayoutVersion;
    state.lineStep = lineStep;
    state.position = position;
    state.size = size;
    state.rotation = rotation;
    return state;
}

void TextBoxObject::applyState(const TextBoxState& state)
{
    text = state.text;
    styled = state.styled;
    fontFamily = state.fontFamily;
    fontSize = state.fontSize;
    fontColor = state.fontColor;
    backgroundColor = state.backgroundColor;
    alignment = state.alignment;
    showBorder = state.showBorder;
    textLayoutVersion = state.textLayoutVersion;
    lineStep = state.lineStep;
    position = state.position;
    size = state.size;
    rotation = state.rotation;
    invalidateLayoutCache();
}

QSizeF TextBoxObject::normalizedSizeForWidth(qreal width) const
{
    const qreal safeWidth = validPositive(width) ? width : qMax<qreal>(1.0, size.width());
    if (!usesCurrentLayout())
        return QSizeF(safeWidth, size.height());

    TextBoxLayoutInput input = layoutInput();
    input.objectSize.setWidth(safeWidth);
    std::unique_ptr<TextBoxLayoutResult> result = buildLayout(input);
    return QSizeF(safeWidth, result ? result->normalizedHeight : size.height());
}

void TextBoxObject::reflowToWidth(qreal width)
{
    if (!usesCurrentLayout())
        return;

    const qreal safeWidth = validPositive(width)
        ? width : qMax<qreal>(1.0, size.width());

    TextBoxLayoutInput input = layoutInput();
    input.objectSize.setWidth(safeWidth);
    std::unique_ptr<TextBoxLayoutResult> result = buildLayout(input);
    if (!result) {
        size.setWidth(safeWidth);
        invalidateLayoutCache();
        return;
    }

    size = QSizeF(safeWidth, result->normalizedHeight);

    // Keep the layout that produced this height instead of discarding it. The
    // versioned cache key ignores the derived height, so the next paint reuses
    // this build; inline typing reflows on every keystroke and used to pay for
    // two full QTextDocument layouts each time.
    input.objectSize = size;
    m_cachedLayout = std::move(result);
    m_cachedLayoutInput = input;
    m_hasCachedLayoutInput = true;
}

bool TextBoxObject::upgradeToCurrentLayout(TextBoxState* before,
                                           TextBoxState* after)
{
    if (!usesLegacyLayout())
        return false;

    if (before)
        *before = captureState();

    qreal resolvedBaseSize = fontSize;
    if (!validPositive(resolvedBaseSize)) {
        if (text.isEmpty()) {
            resolvedBaseSize = DEFAULT_BASE_FONT_SIZE;
        } else {
            const std::unique_ptr<TextBoxLayoutResult> legacy =
                buildLayout(layoutInput());
            if (legacy && legacy->markdownDocument && legacy->document) {
                int resolvedPixels =
                    QFontInfo(legacy->document->defaultFont()).pixelSize();
                if (resolvedPixels <= 0)
                    resolvedPixels =
                        qMax(1, qRound(QFontMetricsF(
                            legacy->document->defaultFont()).height() * 0.75));
                resolvedBaseSize = resolvedPixels * legacy->renderScale;
            } else if (legacy) {
                resolvedBaseSize = legacy->plainFont.pixelSize();
            }
        }
    }
    if (!validPositive(resolvedBaseSize))
        resolvedBaseSize = DEFAULT_BASE_FONT_SIZE;

    fontSize = qMax<qreal>(1.0, resolvedBaseSize);
    textLayoutVersion = CURRENT_TEXT_LAYOUT_VERSION;
    invalidateLayoutCache();
    reflowToWidth(size.width());

    if (after)
        *after = captureState();
    return true;
}

QPointF TextBoxObject::unrotated(const QPointF& localPoint) const
{
    if (qFuzzyIsNull(rotation)) {
        return localPoint;
    }
    const QPointF center(size.width() / 2.0, size.height() / 2.0);
    QTransform inverse;
    inverse.translate(center.x(), center.y());
    inverse.rotate(-rotation);
    inverse.translate(-center.x(), -center.y());
    return inverse.map(localPoint);
}

int TextBoxObject::boxToTickAt(const QPointF& localPoint) const
{
    const TextBoxLayoutResult* layout = usesCurrentLayout() ? ensureLayout() : nullptr;
    if (!layout || styled.isNull()) {
        return -1;
    }
    // A finger isn't as exact as a mouse
    const QPointF at = unrotated(localPoint) - layout->contentRect.topLeft();
    const QTextDocument& document = *layout->document;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QRectF lines = document.documentLayout()->blockBoundingRect(block);
        if (at.y() < lines.top() || at.y() >= lines.bottom()) {
            continue;
        }
        const bool leftward = block.blockFormat().layoutDirection() == Qt::RightToLeft;
        const qreal depth = block.textList() ? block.textList()->format().indent() * document.indentWidth() : 0.0;
        const qreal in = leftward ? layout->contentRect.width() - at.x() : at.x();
        return block.blockFormat().marker() != QTextBlockFormat::MarkerType::NoMarker
                && in > depth - document.indentWidth() && in < depth
            ? block.blockNumber() : -1;
    }
    return -1;
}

QString TextBoxObject::anchorAtLocalPoint(const QPointF& localPoint,
                                          qreal legacyZoom) const
{
    const TextBoxLayoutResult* layout = ensureLayout(legacyZoom);
    return layout ? layout->anchorAtObjectPoint(unrotated(localPoint)) : QString();
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

size_t TextBoxObject::pictureKey() const
{
    return qHashMulti(0, text, fontFamily, fontSize, quint64(fontColor.rgba64()),
                      quint64(backgroundColor.rgba64()), int(alignment), showBorder,
                      textLayoutVersion, size.width(), size.height(), styled.hash(), lineStep, HandFonts::changes());
}

QRectF TextBoxObject::pictureBounds() const
{
    return boundingRect().adjusted(-1, -1, 1, 1);  // half of the border is outside
}

void TextBoxObject::copyTextTo(TextBoxObject& copy) const
{
    copyPictureTo(copy);
    copy.text = text;
    copy.styled = styled;
    copy.fontFamily = fontFamily;
    copy.fontSize = fontSize;
    copy.fontColor = fontColor;
    copy.backgroundColor = backgroundColor;
    copy.alignment = alignment;
    copy.showBorder = showBorder;
    copy.textLayoutVersion = textLayoutVersion;
    copy.lineStep = lineStep;
}

std::unique_ptr<InsertedObject> TextBoxObject::pictureCopy() const
{
    auto copy = std::make_unique<TextBoxObject>();
    copyTextTo(*copy);
    return copy;
}

std::unique_ptr<InsertedObject> TextBoxObject::exportCopy(bool darken) const
{
    auto copy = std::make_unique<TextBoxObject>();
    copyTextTo(*copy);
    if (darken) {
        copy->fontColor = DarkModeUtils::darkenColorForExport(fontColor);
        copy->backgroundColor = DarkModeUtils::lightenColorForExport(backgroundColor);
        copy->styled = styled.recolored(DarkModeUtils::darkenColorForExport,
                                        DarkModeUtils::lightenColorForExport);
    }
    return copy;
}

void TextBoxObject::turnInk(bool shown)
{
    fontColor = DarkPaper::turned(fontColor);
    backgroundColor = shown ? DarkPaper::ground(backgroundColor) : DarkPaper::turned(backgroundColor);
    styled = styled.recolored(DarkPaper::turned, shown ? DarkPaper::ink : DarkPaper::turned);
}

void TextBoxObject::prepareLayout() const
{
    if (usesCurrentLayout() && !text.isEmpty()) {
        ensureLayout();
    }
}

static Qt::Alignment mapAlignment(TextAlignment a)
{
    return horizontalAlignment(a);
}

void TextBoxObject::render(QPainter& painter, qreal zoom) const
{
    renderInternal(painter, zoom, false);
}

void TextBoxObject::renderWithTextSuppressed(QPainter& painter,
                                             qreal zoom) const
{
    renderInternal(painter, zoom, true);
}

void TextBoxObject::renderInternal(QPainter& painter, qreal zoom,
                                   bool suppressText) const
{
    if (!visible)
        return;

    QRectF targetRect(
        position.x() * zoom,
        position.y() * zoom,
        size.width() * zoom,
        size.height() * zoom
    );

    if (targetRect.width() < 1.0 || targetRect.height() < 1.0)
        return;

    constexpr qreal pad = 2.0;
    QRectF textRect = targetRect.adjusted(pad, pad, -pad, -pad);
    if (textRect.width() < 1.0 || textRect.height() < 1.0)
        return;

    painter.save();

    // --- Rotation ---
    if (rotation != 0.0) {
        QPointF center = targetRect.center();
        painter.translate(center);
        painter.rotate(rotation);
        painter.translate(-center);
    }

    // --- Background ---
    if (backgroundColor.alpha() > 0) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(backgroundColor);
        painter.drawRect(targetRect);
    }

    // --- Border ---
    if (showBorder) {
        QColor borderColor = (backgroundColor.lightness() < 100)
                                 ? QColor(100, 100, 100, 120)
                                 : QColor(180, 180, 180, 120);
        painter.setPen(QPen(borderColor, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(targetRect);
    }

    if (suppressText || text.isEmpty()) {
        painter.restore();
        return;
    }

    if (usesCurrentLayout()) {
        const TextBoxLayoutResult* layout = ensureLayout();
        if (layout && layout->document) {
            const QPointF textOrigin(
                (position.x() + layout->contentRect.left()) * zoom,
                (position.y() + layout->contentRect.top()) * zoom);
            const qreal availableHeight =
                qMax<qreal>(0.0, size.height() - 2.0 * CONTENT_PADDING);

            painter.translate(textOrigin);
            painter.scale(zoom, zoom);
            // On lines, something of a letter may be above the first or below the last one
            const QRectF clip = isOnLines()
                ? QRectF(0.0, -layout->contentRect.top(), layout->contentRect.width(), size.height())
                : QRectF(0.0, 0.0, layout->contentRect.width(), availableHeight);
            painter.setClipRect(clip);
            layout->draw(painter, clip);
        }
        painter.restore();
        return;
    }

    // --- Text ---
    if (isMarkdown()) {
        // Markdown path: QTextDocument
        qreal pageWidth = textRect.width() / zoom;
        Q_UNUSED(pageWidth);
        const TextBoxLayoutResult* layout = ensureLayout(zoom);
        QTextDocument* doc =
            layout && layout->document ? layout->document.get() : nullptr;
        if (!doc) {
            painter.restore();
            return;
        }

        painter.translate(textRect.topLeft());
        painter.scale(zoom, zoom);

        if (layout->renderScale < 1.0)
            painter.scale(layout->renderScale, layout->renderScale);

        QRectF clip(0, 0, textRect.width() / zoom, textRect.height() / zoom);
        painter.setClipRect(clip);
        doc->drawContents(&painter, clip);
    } else if (fontSize > 0.0) {
        // Plain text with fixed font size: multi-line word wrap
        qreal effectivePixelSize = fontSize * zoom;
        if (effectivePixelSize < 1.0)
            effectivePixelSize = 1.0;

        QFont font;
        if (!fontFamily.isEmpty())
            font.setFamily(fontFamily);
        font.setPixelSize(static_cast<int>(effectivePixelSize));

        painter.setFont(font);
        painter.setPen(fontColor);
        painter.drawText(textRect, mapAlignment(alignment) | Qt::AlignTop | Qt::TextWordWrap, text);
    } else {
        // Plain text with auto font size (fontSize == 0): single-line, shrink to fit
        qreal effectivePixelSize = size.height() * zoom * 0.75;
        if (effectivePixelSize > 1.0) {
            QFont probe;
            if (!fontFamily.isEmpty())
                probe.setFamily(fontFamily);
            probe.setPixelSize(static_cast<int>(effectivePixelSize));
            QFontMetricsF fm(probe);
            qreal textWidth = fm.horizontalAdvance(text);
            if (textWidth > textRect.width() && textWidth > 0.0) {
                effectivePixelSize *= textRect.width() / textWidth;
            }
        }
        if (effectivePixelSize < 1.0)
            effectivePixelSize = 1.0;

        QFont font;
        if (!fontFamily.isEmpty())
            font.setFamily(fontFamily);
        font.setPixelSize(static_cast<int>(effectivePixelSize));

        painter.setFont(font);
        painter.setPen(fontColor);
        painter.drawText(textRect, mapAlignment(alignment) | Qt::AlignVCenter, text);
    }

    painter.restore();
}

// ---------------------------------------------------------------------------
// Serialization
// ---------------------------------------------------------------------------

QJsonObject TextBoxObject::toJson() const
{
    QJsonObject obj = InsertedObject::toJson();
    obj["text"] = text;
    if (!styled.isNull())
        obj["styled"] = styled.toJson(text);
    if (!fontFamily.isEmpty())
        obj["fontFamily"] = fontFamily;
    if (textLayoutVersion > 0)
        obj["textLayoutVersion"] = textLayoutVersion;
    if (lineStep > 0.0)
        obj["lineStep"] = lineStep;
    if (validPositive(fontSize))
        obj["fontSize"] = fontSize;
    else if (usesCurrentLayout())
        obj["fontSize"] = DEFAULT_BASE_FONT_SIZE;
    obj["fontColor"] = fontColor.name(QColor::HexArgb);
    obj["backgroundColor"] = backgroundColor.name(QColor::HexArgb);

    if (alignment != TextAlignment::Left) {
        switch (alignment) {
        case TextAlignment::Center: obj["alignment"] = QStringLiteral("center"); break;
        case TextAlignment::Right:  obj["alignment"] = QStringLiteral("right");  break;
        default: break;
        }
    }
    if (!showBorder)
        obj["showBorder"] = false;
    if (!ink.isEmpty())
        obj["ink"] = ink;

    return obj;
}

bool TextBoxObject::knowsField(const QString& name) const
{
    static constexpr const char* kFields[] = {
        "text", "styled", "fontFamily", "textLayoutVersion", "lineStep", "fontSize", "fontColor", "backgroundColor",
        "alignment", "showBorder", "ink"};
    return UnknownFields::contains(kFields, name) || InsertedObject::knowsField(name);
}

void TextBoxObject::loadFromJson(const QJsonObject& obj)
{
    InsertedObject::loadFromJson(obj);
    text = obj["text"].toString();
    // Null if a program that doesn't know it has changed the text
    styled = StyledText::fromJson(obj["styled"].toObject(), text);
    fontFamily = obj["fontFamily"].toString();
    fontSize = obj["fontSize"].toDouble(0.0);
    textLayoutVersion = obj["textLayoutVersion"].toInt(0);
    if (textLayoutVersion == CURRENT_TEXT_LAYOUT_VERSION
        && !validPositive(fontSize)) {
        fontSize = DEFAULT_BASE_FONT_SIZE;
    }
    const double lines = obj["lineStep"].toDouble();
    lineStep = lines >= 4.0 && lines <= 1000.0 ? lines : 0.0;
    if (obj.contains("fontColor"))
        fontColor = QColor(obj["fontColor"].toString());
    if (obj.contains("backgroundColor"))
        backgroundColor = QColor(obj["backgroundColor"].toString());

    QString alignStr = obj["alignment"].toString();
    if (alignStr == QLatin1String("center"))
        alignment = TextAlignment::Center;
    else if (alignStr == QLatin1String("right"))
        alignment = TextAlignment::Right;
    else
        alignment = TextAlignment::Left;

    showBorder = obj["showBorder"].toBool(true);
    ink = obj["ink"].toObject();
    invalidateLayoutCache();
}
