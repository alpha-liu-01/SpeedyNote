#include "MarkdownMath.h"

#include "LatexMath.h"

#include <QSet>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <QUrl>
#include <QtMath>

namespace MarkdownMath {
namespace {

// Marks every character that lives inside a fenced code block.
QVector<bool> fencedCodeMask(const QString& source)
{
    QVector<bool> fenced(source.size(), false);
    int lineStart = 0;
    bool inFence = false;
    QChar fenceChar;
    int fenceLength = 0;

    while (lineStart <= source.size()) {
        int lineEnd = source.indexOf(QLatin1Char('\n'), lineStart);
        if (lineEnd < 0)
            lineEnd = source.size();
        const QString line = source.mid(lineStart, lineEnd - lineStart);

        int indent = 0;
        while (indent < line.size() && indent < 3
               && line.at(indent) == QLatin1Char(' ')) {
            ++indent;
        }
        int count = 0;
        QChar marker;
        if (indent < line.size()
            && (line.at(indent) == QLatin1Char('`')
                || line.at(indent) == QLatin1Char('~'))) {
            marker = line.at(indent);
            while (indent + count < line.size()
                   && line.at(indent + count) == marker) {
                ++count;
            }
        }
        const bool isMarkerLine = count >= 3;
        bool closing = false;
        if (isMarkerLine && inFence && marker == fenceChar
            && count >= fenceLength) {
            // Only whitespace may follow a closing fence.
            bool restBlank = true;
            for (int k = indent + count; k < line.size(); ++k) {
                if (!line.at(k).isSpace()) {
                    restBlank = false;
                    break;
                }
            }
            closing = restBlank;
        }

        if (inFence || isMarkerLine) {
            for (int k = lineStart; k < lineEnd; ++k)
                fenced[k] = true;
        }
        if (inFence) {
            if (closing)
                inFence = false;
        } else if (isMarkerLine) {
            inFence = true;
            fenceChar = marker;
            fenceLength = count;
        }

        if (lineEnd >= source.size())
            break;
        lineStart = lineEnd + 1;
    }
    return fenced;
}

// Finds a closing delimiter from `from`.  `backslashToken` distinguishes
// `\)` / `\]` from `$` / `$$`.
int findClosingDelimiter(const QString& source, int from,
                         const QString& token, bool backslashToken)
{
    for (int i = from; i + token.size() <= source.size(); ++i) {
        if (backslashToken) {
            if (source.at(i) == QLatin1Char('\\')) {
                if (source.mid(i, token.size()) == token)
                    return i;
                i += 1;  // skip the escaped character
            }
            continue;
        }
        if (source.at(i) == QLatin1Char('\\')) {
            ++i;  // skip escaped character (e.g. \$)
            continue;
        }
        if (source.mid(i, token.size()) == token)
            return i;
    }
    return -1;
}

bool onlyWhitespaceBeforeOnLine(const QString& source, int pos)
{
    int lineStart = source.lastIndexOf(QLatin1Char('\n'), pos - 1) + 1;
    for (int i = lineStart; i < pos; ++i) {
        if (!source.at(i).isSpace())
            return false;
    }
    return true;
}

bool onlyWhitespaceAfterOnLine(const QString& source, int end)
{
    int lineEnd = source.indexOf(QLatin1Char('\n'), end);
    if (lineEnd < 0)
        lineEnd = source.size();
    for (int i = end; i < lineEnd; ++i) {
        if (!source.at(i).isSpace())
            return false;
    }
    return true;
}

bool isMathEnvironment(const QString& env)
{
    static const QSet<QString> envs = {
        QStringLiteral("math"),
        QStringLiteral("displaymath"),
        QStringLiteral("equation"), QStringLiteral("equation*"),
        QStringLiteral("align"), QStringLiteral("align*"),
        QStringLiteral("alignat"), QStringLiteral("alignat*"),
        QStringLiteral("aligned"), QStringLiteral("alignedat"),
        QStringLiteral("flalign"), QStringLiteral("flalign*"),
        QStringLiteral("xalignat"), QStringLiteral("xalignat*"),
        QStringLiteral("xxalignat"),
        QStringLiteral("gather"), QStringLiteral("gather*"),
        QStringLiteral("gathered"),
        QStringLiteral("multline"), QStringLiteral("multline*"),
        QStringLiteral("split"), QStringLiteral("eqnarray"),
        QStringLiteral("eqnarray*"),
        QStringLiteral("eqalign"), QStringLiteral("eqalignno"),
        QStringLiteral("displaylines"), QStringLiteral("indentalign"),
        QStringLiteral("array"), QStringLiteral("darray"),
        QStringLiteral("subarray"), QStringLiteral("matrix"),
        QStringLiteral("pmatrix"), QStringLiteral("pmatrix*"),
        QStringLiteral("bmatrix"), QStringLiteral("bmatrix*"),
        QStringLiteral("Bmatrix"), QStringLiteral("Bmatrix*"),
        QStringLiteral("vmatrix"), QStringLiteral("vmatrix*"),
        QStringLiteral("Vmatrix"), QStringLiteral("Vmatrix*"),
        QStringLiteral("smallmatrix"), QStringLiteral("smallmatrix*"),
        QStringLiteral("bsmallmatrix"), QStringLiteral("Bsmallmatrix"),
        QStringLiteral("bsmallmatrix*"), QStringLiteral("Bsmallmatrix*"),
        QStringLiteral("cases"), QStringLiteral("cases*"),
        QStringLiteral("dcases"), QStringLiteral("dcases*"),
        QStringLiteral("rcases"), QStringLiteral("rcases*"),
    };
    return envs.contains(env);
}

int findEnvironmentEnd(const QString& source, int bodyStart,
                       const QString& env)
{
    const QString beginToken = QStringLiteral("\\begin{") + env
                               + QStringLiteral("}");
    const QString endToken = QStringLiteral("\\end{") + env
                             + QStringLiteral("}");
    int depth = 1;
    int i = bodyStart;
    while (i < source.size()) {
        if (source.at(i) == QLatin1Char('\\')) {
            if (source.mid(i, beginToken.size()) == beginToken) {
                ++depth;
                i += beginToken.size();
                continue;
            }
            if (source.mid(i, endToken.size()) == endToken) {
                --depth;
                i += endToken.size();
                if (depth == 0)
                    return i - endToken.size();
                continue;
            }
            ++i;
            continue;
        }
        ++i;
    }
    return -1;
}

QString envNameAt(const QString& source, int beginPos, int* nameEnd)
{
    // beginPos points at the backslash of "\begin{".
    const int brace = source.indexOf(QLatin1Char('{'), beginPos);
    if (brace < 0)
        return QString();
    const int close = source.indexOf(QLatin1Char('}'), brace + 1);
    if (close < 0)
        return QString();
    if (nameEnd)
        *nameEnd = close + 1;
    return source.mid(brace + 1, close - brace - 1).trimmed();
}

void appendSpan(QVector<FormulaSpan>& spans, const QString& source, int start,
                int end, int latexStart, int latexEnd, bool display,
                bool checkStandalone)
{
    const QString latex = source.mid(latexStart, latexEnd - latexStart);
    if (latex.trimmed().isEmpty())
        return;
    FormulaSpan span;
    span.start = start;
    span.end = end;
    span.latex = latex.trimmed();
    span.display = display;
    span.standalone = display && checkStandalone
                      && onlyWhitespaceBeforeOnLine(source, start)
                      && onlyWhitespaceAfterOnLine(source, end);
    spans.append(span);
}

QVector<FormulaSpan> scanFormulas(const QString& source)
{
    QVector<FormulaSpan> spans;
    if (source.isEmpty())
        return spans;

    const QVector<bool> fenced = fencedCodeMask(source);
    const int n = source.size();

    for (int i = 0; i < n;) {
        if (fenced.at(i)) {
            ++i;
            continue;
        }
        const QChar c = source.at(i);

        if (c == QLatin1Char('`')) {
            int run = 0;
            while (i + run < n && source.at(i + run) == QLatin1Char('`'))
                ++run;
            int j = i + run;
            int close = -1;
            while (j < n) {
                if (source.at(j) == QLatin1Char('`')) {
                    int jrun = 0;
                    while (j + jrun < n
                           && source.at(j + jrun) == QLatin1Char('`')) {
                        ++jrun;
                    }
                    if (jrun == run) {
                        close = j + jrun;
                        break;
                    }
                    j += jrun;
                    continue;
                }
                ++j;
            }
            if (close > 0) {
                i = close;
                continue;
            }
            i += run;
            continue;
        }

        if (c == QLatin1Char('\\')) {
            if (i + 1 >= n) {
                ++i;
                continue;
            }
            const QChar next = source.at(i + 1);
            if (next == QLatin1Char('(')) {
                const int close = findClosingDelimiter(source, i + 2,
                                                       QStringLiteral("\\)"),
                                                       true);
                if (close >= 0) {
                    appendSpan(spans, source, i, close + 2, i + 2, close,
                               false, false);
                    i = close + 2;
                    continue;
                }
            } else if (next == QLatin1Char('[')) {
                const int close = findClosingDelimiter(source, i + 2,
                                                       QStringLiteral("\\]"),
                                                       true);
                if (close >= 0) {
                    appendSpan(spans, source, i, close + 2, i + 2, close,
                               true, true);
                    i = close + 2;
                    continue;
                }
            } else if (source.mid(i, 7) == QLatin1String("\\begin{")) {
                int nameEnd = 0;
                const QString env = envNameAt(source, i, &nameEnd);
                if (!env.isEmpty() && isMathEnvironment(env)) {
                    const int endPos = findEnvironmentEnd(source, nameEnd, env);
                    if (endPos >= 0) {
                        const QString endToken = QStringLiteral("\\end{")
                                                 + env + QStringLiteral("}");
                        const int spanEnd = endPos + endToken.size();
                        appendSpan(spans, source, i, spanEnd, i, spanEnd,
                                   env != QLatin1String("math"), true);
                        i = spanEnd;
                        continue;
                    }
                }
            }
            // Escaped character or unknown command: skip both characters so
            // an escaped backslash cannot start math on the next byte.
            i += 2;
            continue;
        }

        if (c == QLatin1Char('$')) {
            if (i + 1 < n && source.at(i + 1) == QLatin1Char('$')) {
                const int close = findClosingDelimiter(source, i + 2,
                                                       QStringLiteral("$$"),
                                                       false);
                if (close >= 0) {
                    appendSpan(spans, source, i, close + 2, i + 2, close,
                               true, true);
                    i = close + 2;
                    continue;
                }
                i += 2;
                continue;
            }
            // Inline $...$ follows MathJax's whitespace rule and stays on one
            // line, so a lone currency dollar does not swallow a paragraph.
            if (i + 1 >= n || source.at(i + 1).isSpace()
                || source.at(i + 1) == QLatin1Char('$')) {
                ++i;
                continue;
            }
            int lineEnd = source.indexOf(QLatin1Char('\n'), i + 1);
            if (lineEnd < 0)
                lineEnd = n;
            int close = -1;
            for (int j = i + 1; j < lineEnd; ++j) {
                if (source.at(j) == QLatin1Char('\\')) {
                    ++j;
                    continue;
                }
                if (source.at(j) == QLatin1Char('$')) {
                    if (j > i + 1 && !source.at(j - 1).isSpace()
                        && (j + 1 >= n || !source.at(j + 1).isDigit())) {
                        close = j;
                    }
                    break;
                }
            }
            if (close > i + 1) {
                appendSpan(spans, source, i, close + 1, i + 1, close,
                           false, false);
                i = close + 1;
                continue;
            }
            ++i;
            continue;
        }

        ++i;
    }

    return spans;
}

QString buildProtectedMarkdown(const QString& source,
                               const QVector<FormulaSpan>& spans,
                               QVector<QString>* tokens)
{
    QString out;
    out.reserve(source.size() + spans.size() * 4);
    int cursor = 0;
    for (int i = 0; i < spans.size(); ++i) {
        const FormulaSpan& span = spans.at(i);
        out += source.mid(cursor, span.start - cursor);
        const QString token = QStringLiteral("\uE000") + QString::number(i)
                              + QStringLiteral("\uE001");
        tokens->append(token);
        out += token;
        cursor = span.end;
    }
    out += source.mid(cursor);
    return out;
}

QString rawFormulaText(const FormulaSpan& span)
{
    if (span.latex.startsWith(QLatin1String("\\begin{")))
        return span.latex;
    if (span.display)
        return QStringLiteral("$$") + span.latex + QStringLiteral("$$");
    return QStringLiteral("$") + span.latex + QStringLiteral("$");
}

} // namespace

QVector<FormulaSpan> findFormulas(const QString& markdown)
{
    return scanFormulas(markdown);
}

void renderMarkdown(QTextDocument* document, const QString& markdown,
                    const QFont& baseFont, const QColor& textColor,
                    qreal maxDisplayWidth)
{
    if (!document)
        return;

    QFont mathFont = baseFont;
    qreal pixelSize = mathFont.pixelSize();
    if (pixelSize <= 0.0) {
        const qreal points = mathFont.pointSizeF();
        pixelSize = points > 0.0 ? points * 96.0 / 72.0 : 14.0;
    }
    pixelSize = qMax<qreal>(12.0, pixelSize);
    mathFont.setPixelSize(qRound(pixelSize));

    const QVector<FormulaSpan> spans = scanFormulas(markdown);
    QVector<QString> tokens;
    const QString protectedMarkdown =
        buildProtectedMarkdown(markdown, spans, &tokens);

    document->setMarkdown(protectedMarkdown);

    static quint64 resourceCounter = 0;

    for (int i = 0; i < spans.size(); ++i) {
        const FormulaSpan& span = spans.at(i);
        QTextCursor match = document->find(tokens.at(i));
        if (match.isNull())
            continue;

        const qreal widthLimit =
            (span.standalone && maxDisplayWidth > 0.0) ? maxDisplayWidth : -1.0;
        LatexMath::RenderResult rendered =
            LatexMath::render(span.latex, mathFont, textColor, span.display,
                              widthLimit, 3.0);

        QTextCursor cursor(document);
        cursor.setPosition(match.selectionStart());
        cursor.setPosition(match.selectionEnd(), QTextCursor::KeepAnchor);

        if (!rendered.ok) {
            cursor.insertText(rawFormulaText(span));
            continue;
        }

        const QString url = QStringLiteral("math://formula/%1")
                                .arg(++resourceCounter);
        document->addResource(QTextDocument::ImageResource, QUrl(url),
                              rendered.image);

        QTextImageFormat imageFormat;
        imageFormat.setName(url);
        imageFormat.setWidth(rendered.logicalSize.width());
        imageFormat.setHeight(rendered.logicalSize.height());
        if (span.standalone) {
            imageFormat.setVerticalAlignment(QTextCharFormat::AlignNormal);
        } else if (rendered.logicalSize.height() > pixelSize * 1.45) {
            // Tall inline constructs (fractions, matrices, big operators) are
            // vertically centred on the text line; short formulas sit on the
            // baseline like ordinary glyphs.
            imageFormat.setVerticalAlignment(QTextCharFormat::AlignMiddle);
        } else {
            imageFormat.setVerticalAlignment(QTextCharFormat::AlignNormal);
        }

        cursor.removeSelectedText();
        cursor.insertImage(imageFormat);

        if (span.standalone) {
            QTextBlock block = cursor.block();
            QTextBlockFormat blockFormat = block.blockFormat();
            blockFormat.setAlignment(Qt::AlignHCenter);
            blockFormat.setTopMargin(qMax<qreal>(blockFormat.topMargin(), 2.0));
            blockFormat.setBottomMargin(
                qMax<qreal>(blockFormat.bottomMargin(), 2.0));
            QTextCursor blockCursor(block);
            blockCursor.setBlockFormat(blockFormat);
        }
    }
}

} // namespace MarkdownMath
