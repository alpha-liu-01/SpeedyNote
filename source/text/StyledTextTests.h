#pragma once

// Tests of StyledText and of text boxes that have it (beta1 4.1, 4.2)

#include "StyledText.h"
#include "Formula.h"
#include "../objects/TextBoxObject.h"

#include <QAbstractTextDocumentLayout>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTextList>
#include <QThread>

#include <cmath>
#include <cstdio>

namespace StyledTextTests {

inline int failures = 0;

inline StyledText withFormula(const QString& latex, TextPiece::Formula kind, const QString& before = {}, const QString& after = {});

inline void check(bool good, const char* what, const QString& more = {})
{
    if (!good) {
        ++failures;
        printf("  FAIL %s %s\n", what, qPrintable(more));
    }
}

inline QString show(const StyledText& t)
{
    return QString::fromUtf8(QJsonDocument(t.toJson(QString())).toJson(QJsonDocument::Compact));
}

inline StyledText parsed(const char* paragraphs)
{
    const QString text = QStringLiteral("x");
    QJsonObject json = StyledText({TextParagraph()}).toJson(text);
    json[QStringLiteral("paragraphs")] = QJsonDocument::fromJson(paragraphs).array();
    return StyledText::fromJson(json, text);
}

inline TextBase base()
{
    return {QString(), 16.0, QColor(60, 60, 60), TextAlignment::Left};
}

struct Box : TextBoxObject {
    explicit Box(const QString& markdown, qreal width = 260)
    {
        text = markdown;
        fontSize = 16;
        textLayoutVersion = CURRENT_TEXT_LAYOUT_VERSION;
        reflowToWidth(width);
    }
};

/// Where each line of a document is, and what is on it. In visual order.
inline QStringList linesOf(const QTextDocument& document)
{
    QStringList lines;
    for (QTextBlock b = document.begin(); b.isValid(); b = b.next()) {
        const QRectF at = document.documentLayout()->blockBoundingRect(b);
        for (int i = 0; i < b.layout()->lineCount(); ++i) {
            const QTextLine line = b.layout()->lineAt(i);
            QString words = b.text().mid(line.textStart(), line.textLength()).trimmed();
            words.remove(QChar::LineSeparator).remove(QChar(0x00A0));
            lines.append(QStringLiteral("%1 %2").arg(qRound(at.top() + line.y())).arg(words));
        }
    }
    return lines;
}

inline void testStored()
{
    const StyledText t = parsed(R"([
        {"heading": 1, "pieces": [{"text": "Pythagoras"}]}, {},
        {"align": "center", "pieces": [{"text": "In a "}, {"text": "right", "bold": true, "color": "#ffda4453", "glow": 3},
            {"text": " triangle", "italic": true, "underline": true, "strike": true, "size": 22, "font": "Noto Serif",
             "background": "#ffffee00", "link": "https://example.org/a b"}]},
        {"list": "numbers", "start": 3, "pieces": [{"text": "three"}]},
        {"list": "numbers", "pieces": [{"text": "four"}]},
        {"list": "points", "indent": 1, "pieces": [{"text": "below"}]},
        {"list": "numbers", "pieces": [{"text": "five"}]},
        {"list": "boxes", "done": true, "pieces": [{"text": "learn\u2028it"}]},
        {"list": "roman", "music": {"a": 1}, "pieces": [{"text": "new", "formula": "chem"}]},
        {"heading": 9, "align": "justify", "indent": 2}
    ])");
    check(t.paragraphs().size() == 10, "all paragraphs are read");
    const TextPiece& word = t.paragraphs()[2].pieces[1];
    check(word.bold && word.color == QColor(0xda, 0x44, 0x53) && word.other.value("glow").toInt() == 3, "a piece is read");
    const TextParagraph& roman = t.paragraphs()[8];
    check(roman.list == TextParagraph::List::No && roman.other.value("list") == QLatin1String("roman")
              && roman.pieces[0].other.value("formula") == QLatin1String("chem"), "unknown values are kept");

    const QString text = t.toMarkdown();
    check(StyledText::fromJson(t.toJson(text), text) == t, "it reads what it writes");
    check(StyledText::fromJson(t.toJson(text), text + QLatin1Char(' ')).isNull(), "out of date once the text is another");

    QTextDocument document;
    t.fill(document, base());
    const StyledText back = StyledText::of(document);
    check(back == t, "the document has everything", show(back) + QStringLiteral("\n    instead of ") + show(t));
    check(!document.isUndoAvailable(), "filling is nothing to undo");
    const QTextBlock four = document.findBlockByNumber(4), five = document.findBlockByNumber(6);
    check(four.textList() && four.textList()->itemText(four) == QLatin1String("4."), "numbers start where they should");
    check(five.textList() && five.textList()->itemText(five) == QLatin1String("5."), "and go on after a list inside");

    // A part of it
    const QTextBlock second = document.findBlockByNumber(2);
    const StyledText part = StyledText::of(document, second.position() + 3, second.position() + 7);
    check(part.paragraphs().size() == 1 && part.paragraphs()[0].pieces.size() == 2
              && part.paragraphs()[0].pieces[1].text == QLatin1String("ri"), "a part of a paragraph", show(part));

    check(StyledText::fromJson({}, text).isNull(), "nothing there");
    QJsonObject broken = t.toJson(text);
    broken["paragraphs"] = 3;
    check(StyledText::fromJson(broken, text).isNull(), "something broken");
}

inline void testBox()
{
    Box b{QString()};
    b.setStyled(parsed(R"([{"pieces": [{"text": "a "}, {"text": "red", "bold": true, "color": "#ffff0000"}]}])"));
    b.reflowToWidth(200);
    check(b.text == QLatin1String("a **red**"), "the old field has it, too", b.text);
    const QJsonObject json = b.toJson();
    TextBoxObject back;
    back.loadFromJson(json);
    check(back.styled == b.styled && back.toJson() == json, "stored and read");
    check(back.pictureKey() == b.pictureKey(), "the same picture");

    // A program that doesn't know `styled` changes the text
    QJsonObject changed = json;
    changed["text"] = QStringLiteral("a blue");
    TextBoxObject older;
    older.loadFromJson(changed);
    check(older.styled.isNull() && older.plainText() == QLatin1String("a blue"), "the newer text counts");
    check(!older.toJson().contains("styled"), "what is out of date goes");

    QImage image(220, 60, QImage::Format_RGB32);
    const auto reds = [&](const TextBoxObject& of) {
        image.fill(Qt::white);
        QPainter p(&image);
        of.render(p, 1.0);
        p.end();
        int n = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QRgb c = image.pixel(x, y);
                n += qRed(c) > 200 && qGreen(c) < 90;
            }
        }
        return n;
    };
    check(reds(b) > 20, "its colours are drawn");
    check(b.captureState().styled == b.styled, "undo has it");
    TextBoxObject restored;
    restored.applyState(b.captureState());
    check(restored.styled == b.styled, "and brings it back");
    // On white paper light letters would be gone
    TextBoxObject light;
    light.fontColor = QColor(250, 250, 250);
    light.size = QSizeF(200, 40);
    StyledText pale = withFormula(QStringLiteral("x^2"), TextPiece::Formula::Line, QStringLiteral("light "));
    light.setStyled(pale.changed([](TextPiece& piece) { piece.color = QColor(255, 255, 160); }));
    const auto exported = light.exportCopy(true);
    const auto& dark = static_cast<const TextBoxObject&>(*exported);
    bool dim = !dark.styled.isNull() && dark.fontColor.lightness() < 200;
    for (const TextPiece& piece : dark.styled.paragraphs().first().pieces) {
        dim = dim && piece.color.lightness() < 200;
    }
    check(dim && dark.styled.paragraphs().first().pieces.last().formula == TextPiece::Formula::Line, "darker for paper, formulas too");
    const auto same = light.exportCopy(false);
    check(static_cast<const TextBoxObject&>(*same).styled == light.styled, "or as it is");
    b.setText(QStringLiteral("a **red**"));
    check(!b.styled.isNull(), "the same text changes nothing");
    b.setText(QStringLiteral("other"));
    check(b.styled.isNull(), "another text does");
}

/// An old box that is edited must not jump.
inline void testOldBoxes()
{
    const char* const samples[] = {
        "Plain words that are long enough to need more than one line in this box",
        "# Heading\nsome *words* below, **bold** and ~~gone~~\n\n\nafter two empty lines",
        "- one\n- two, which goes on for so long that it needs another line\n- three\n\nand after",
        "1. one\n2. two\n3. three",
        "- [ ] open\n- [x] done",
        "### Small heading\n- a\n    - b\n- c",
        "[a link](https://example.org) in words",
        "\xe4\xb8\xad\xe6\x96\x87 and \xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7\nline two",
        "5 * 3 = 15 and a_b_c",
    };
    for (const char* sample : samples) {
        Box before(QString::fromUtf8(sample));
        Box after(QString::fromUtf8(sample));
        const StyledText t = after.asStyled();
        check(!t.isNull(), "can be converted", QString::fromUtf8(sample));
        after.setStyled(t);
        after.reflowToWidth(260);
        const QStringList a = linesOf(*before.ensureLayout()->document), b = linesOf(*after.ensureLayout()->document);
        check(a == b, "the lines stay where they are",
              a.join(QLatin1String(" / ")) + QStringLiteral("\n    then ") + b.join(QLatin1String(" / ")));
        check(before.size == after.size, "the box keeps its size");
        // What older versions read from it
        Box older(after.text);
        check(linesOf(*older.ensureLayout()->document).join(QString()).remove(QRegularExpression("[\\d ]"))
                  == a.join(QString()).remove(QRegularExpression("[\\d ]")), "the old field says the same", after.text);
    }
    for (const char* sample : {"| a | b |\n|---|---|\n| 1 | 2 |", "```\ncode\n```", "some `code` here", "> quoted",
                               "    indented code", "![](a.png)", "a\n\n---\n\nb"}) {
        const Box b(QString::fromUtf8(sample));
        check(b.asStyled().isNull(), "stays Markdown", QString::fromUtf8(sample));
    }
}

/// Words that look like Markdown stay words, for those that only read `text`.
inline void testMarkdown()
{
    const char* const lines[] = {"# no heading", "- no list", "1. no list", "12) neither", "a * b * c", "_a_ __b__",
                                 "[x](y)", "> no quote", "`no code`", "a | b", "~~a~~", "<b>no</b>", "\\", "+ a", "===",
                                 "costs $5 and $6", "2*3*4", "   three spaces before"};
    QList<TextParagraph> all;
    for (const char* line : lines) {
        const StyledText t = StyledText::fromPlain(QString::fromUtf8(line));
        all.append(t.paragraphs());
        const Box older(t.toMarkdown());
        const QString shown = older.ensureLayout()->document->toPlainText().trimmed();
        check(shown == QString::fromUtf8(line).trimmed(), "words stay words", shown + QStringLiteral(" from ") + t.toMarkdown());
        check(t.toPlain() == QString::fromUtf8(line), "plain text is what it was");
    }
    const Box older(StyledText(all).toMarkdown());
    const QTextDocument& d = *older.ensureLayout()->document;
    for (QTextBlock b = d.begin(); b.isValid(); b = b.next()) {
        check(!b.textList() && b.blockFormat().headingLevel() == 0, "nor do they become something together", b.text());
    }
}

/// What once got lost, or was read as something else, between StyledText and its Markdown
inline void testAsWritten()
{
    // All of the words of a box from before are there, and can be written on
    for (const char* old : {"vector<int> v = {1, 2};\nmore", "one<br>two", "a <b>bold</b> <i>word", "x < y and y > z", "5 <!-- note",
                            "[1]: the first source\n[2]: the second", "---\ntitle: x\n---\nwords", "<div>\nwords in it"}) {
        const Box box(QString::fromUtf8(old));
        const StyledText read = box.asStyled();
        const QString shown = box.ensureLayout()->document->toPlainText();
        QStringList words = QString::fromUtf8(old).split(QRegularExpression(QStringLiteral("[^a-z0-9]+")), Qt::SkipEmptyParts);
        for (const char* tag : {"b", "i", "br", "div", "title", "x"}) {
            words.removeAll(QString::fromLatin1(tag));
        }
        for (const QString& word : std::as_const(words)) {
            check(read.isNull() || read.toPlain().contains(word), "nothing is lost when it is written on", QString::fromUtf8(old) + QStringLiteral(": ") + word);
            if (!QString::fromUtf8(old).startsWith(QLatin1Char('[')) && !QString::fromUtf8(old).startsWith(QLatin1String("---"))) {
                check(shown.contains(word), "nor is it when it is shown", shown + QStringLiteral(": ") + word);
            }
        }
    }
    const auto again = [](const StyledText& text) {
        const Box box(text.toMarkdown());
        return box.asStyled();
    };
    const auto bolds = [](const StyledText& text) {
        QString all;
        for (const TextParagraph& p : text.paragraphs()) {
            for (const TextPiece& piece : p.pieces) {
                all += piece.bold ? piece.text : QString();
            }
        }
        return all;
    };
    const StyledText marks = parsed(R"x([{"pieces": [{"text": "结论：", "bold": true}, {"text": "成立"}]},
                                        {"pieces": [{"text": "so"}, {"text": "(here)", "bold": true}, {"text": "it is"}]}])x");
    const StyledText read = again(marks);
    check(read.toPlain() == marks.toPlain() && bolds(read).contains(QStringLiteral("结论")) && bolds(read).contains(QLatin1String("here")),
          "bold beside a colon or a bracket", marks.toMarkdown());
    const StyledText links = parsed(R"x([{"pieces": [{"text": "wiki", "link": "https://a.org/Ring_(algebra)"}, {"text": " (see)"}]}])x");
    check(again(links).paragraphs()[0].pieces[0].link == QLatin1String("https://a.org/Ring_(algebra)")
              || again(links).paragraphs()[0].pieces[0].link == QLatin1String("https://a.org/Ring_%28algebra%29"), "brackets in an address", show(again(links)));
    check(again(links).toPlain() == QLatin1String("wiki (see)"), "and beside it");
    const StyledText deep = parsed(R"x([{"list": "points", "indent": 2, "pieces": [{"text": "deep"}]}, {"list": "points", "pieces": [{"text": "top"}]},
                                       {"list": "numbers", "indent": 1, "pieces": [{"text": "one"}]}, {"list": "numbers", "indent": 1, "pieces": [{"text": "two"}]}])x");
    const StyledText lists = again(deep);
    bool all = lists.paragraphs().size() == 4;
    for (const TextParagraph& p : lists.paragraphs()) {
        all = all && p.list != TextParagraph::List::No;
    }
    check(all && lists.toPlain() == deep.toPlain(), "a list that begins further in is one", deep.toMarkdown());
    const StyledText entity = StyledText::fromPlain(QStringLiteral("AT&amp;T, &lt;b&gt; & co"));
    check(again(entity).toPlain() == entity.toPlain(), "an & is one", entity.toMarkdown());
}

inline void testForeign()
{
    QTextDocument html;
    html.setHtml(QStringLiteral("<h2>Title</h2><p>Some <b>bold</b> and <a href='https://a.b'>a link</a><br>next line</p>"
                                "<ul><li>x</li><li>y</li></ul><table><tr><td>1</td><td>2</td></tr></table>"));
    const StyledText t = StyledText::ofForeign(html, true);
    check(t.paragraphs().size() >= 7 && t.paragraphs()[0].heading == 2 && t.paragraphs()[1].pieces.size() == 4
              && t.paragraphs()[1].pieces[1].bold && t.paragraphs()[1].pieces[3].link == QLatin1String("https://a.b")
              && t.paragraphs()[2].pieces[0].text == QLatin1String("next line")
              && t.paragraphs()[3].list == TextParagraph::List::Points, "a page from the web", show(t));
    for (const TextParagraph& p : t.paragraphs()) {
        for (const TextPiece& piece : p.pieces) {
            check(!piece.color.isValid() && piece.size == 0 && piece.font.isEmpty(), "without its colours and fonts");
        }
    }
}

inline void testInsert()
{
    const auto doc = [](QTextDocument& d, const char* json) { parsed(json).fill(d, base()); };
    {
        QTextDocument d;
        doc(d, R"([{"heading": 1, "pieces": [{"text": "Title"}]}, {"pieces": [{"text": "end"}]}])");
        QTextCursor c(&d);
        c.setPosition(2);
        parsed(R"([{"pieces": [{"text": "X", "italic": true}]}])").insert(c, base());
        const StyledText t = StyledText::of(d);
        check(t.paragraphs().size() == 2 && t.paragraphs()[0].heading == 1 && t.toPlain() == QLatin1String("TiXtle\nend"),
              "words go into the line", show(t));
        const QTextCharFormat f = [&] { QTextCursor k(&d); k.setPosition(3); return k.charFormat(); }();
        check(f.intProperty(QTextFormat::FontPixelSize) == 26 && f.fontItalic(), "and look like the heading there");
    }
    {
        QTextDocument d;
        doc(d, R"([{"pieces": [{"text": "ab"}]}])");
        QTextCursor c(&d);
        c.setPosition(1);
        parsed(R"([{"pieces": [{"text": "1"}]}, {"list": "points", "pieces": [{"text": "2"}]}, {"pieces": [{"text": "3"}]}])")
            .insert(c, base());
        const StyledText t = StyledText::of(d);
        check(t.toPlain() == QLatin1String("a1\n2\n3b") && t.paragraphs()[1].list == TextParagraph::List::Points
                  && t.paragraphs()[2].list == TextParagraph::List::No, "lines go between", show(t));
        d.undo();
        check(StyledText::of(d).toPlain() == QLatin1String("ab"), "one step back");
    }
}

inline void testRandom(int rounds)
{
    QRandomGenerator r(4711);
    const auto one = [&](int of) { return r.bounded(of) == 0; };
    for (int round = 0; round < rounds; ++round) {
        QList<TextParagraph> all;
        QList<int> kinds;
        for (int n = r.bounded(1, 9); n > 0; --n) {
            TextParagraph p;
            p.heading = one(5) ? r.bounded(1, 7) : 0;
            p.list = one(2) ? TextParagraph::List(r.bounded(4)) : TextParagraph::List::No;
            p.done = p.list == TextParagraph::List::Boxes && one(2);
            p.indent = one(3) ? r.bounded(4) : 0;
            if (one(4)) {
                p.align = TextAlignment(r.bounded(3));
            }
            for (int m = r.bounded(4); m > 0; --m) {
                TextPiece piece;
                piece.text = QStringList{"word ", "a*b", "\u4e2d\u6587", "\u0645\u0631", "x\u2028y", " ", "\U0001f600"}[r.bounded(7)];
                piece.bold = one(3);
                piece.italic = one(3);
                piece.underline = one(5);
                piece.strike = one(5);
                piece.size = one(5) ? r.bounded(8, 40) : 0;
                piece.color = one(4) ? QColor(r.bounded(255), 10, 20) : QColor();
                piece.background = one(6) ? QColor(250, r.bounded(255), 20) : QColor();
                piece.link = one(6) ? QStringLiteral("https://e.org/%1").arg(r.bounded(9)) : QString();
                if (!p.pieces.isEmpty() && p.pieces.last().sameLook(piece)) {
                    continue;
                }
                p.pieces.append(piece);
                if (one(6)) {
                    TextPiece formula = piece;
                    formula.formula = one(2) ? TextPiece::Formula::Line : TextPiece::Formula::Own;
                    formula.text = QStringList{"x^2", "\\frac{1}{2}", "\\frac{a", "\\nothing"}[r.bounded(4)];
                    p.pieces.append(formula);
                }
            }
            all.append(p);
        }
        const StyledText t(all);
        QTextDocument d;
        t.fill(d, base());
        const StyledText back = StyledText::of(d);
        check(back == t, "any text", show(back) + QStringLiteral("\n    instead of ") + show(t));
        d.setTextWidth(200);
        StyledText::joinLists(d);
        check(StyledText::of(d) == t, "joining lists again changes nothing", show(t));
        const QString text = t.toMarkdown();
        check(StyledText::fromJson(t.toJson(text), text) == t, "stored");
        if (failures > 5) {
            return;
        }
    }
}

inline StyledText withFormula(const QString& latex, TextPiece::Formula kind, const QString& before, const QString& after)
{
    TextParagraph p;
    TextPiece a, f, b;
    a.text = before;
    f.text = latex;
    f.formula = kind;
    b.text = after;
    p.pieces = {a, f, b};
    p.pieces.removeIf([](const TextPiece& piece) { return piece.text.isEmpty(); });
    return StyledText({p});
}

inline void testFormulas()
{
    static const char* const all[] = {
#include "FormulaSamples.inc"
    };
    QElapsedTimer time;
    time.start();
    qreal slowest = 0;
    int made = 0;
    for (const char* latex : all) {
        const qint64 before = time.nsecsElapsed();
        const auto formula = Formula::of(QString::fromUtf8(latex), true);
        if (made++ > 0) {
            slowest = qMax(slowest, (time.nsecsElapsed() - before) / 1e6);
        }
        check(formula->isGood() && formula->width() > 0.2 && formula->height() > 0.2 && formula->depth() > -0.5, latex);
    }
    printf("  %d formulas in %lld ms, slowest %.1f ms\n", made, (long long)time.elapsed(), slowest);
    check(Formula::of(QStringLiteral("x"), false) == Formula::of(QStringLiteral("x"), false), "each is made once");
    check(Formula::of(QStringLiteral("\\sum_1^2 x"), true)->height() > Formula::of(QStringLiteral("\\sum_1^2 x"), false)->height(), "larger on a line of its own");
    check(Formula::of(QString::fromUtf8("\\text{速度 é я}"), false)->width() > 2, "letters that its fonts don't have");
    check(!Formula::of(QStringLiteral("\\color{red}{x}+y"), false)->shapes().isEmpty()
          && Formula::of(QStringLiteral("\\color{red}{x}+y"), false)->shapes().first().color == QColor(Qt::red), "colours of its own");

    // One doesn't change the next
    const qreal width = Formula::of(QStringLiteral("a+b=c"), false)->width();
    for (const char* bad : {"\\frac{a", "x}", "\\nosuch", "\\newcommand{\\x}{y}", "\\definecolor{red}{rgb}{0,1,0}", "\\left(", "&", "\\begin{matrix}", "{+}{=}\\frac{", "^", "_", ""}) {
        check(!Formula::of(QString::fromUtf8(bad), false)->isGood() || !qstrcmp(bad, "^") || !qstrcmp(bad, "_"), "can't be read:", QString::fromUtf8(bad));
    }
    Formula::of(QStringLiteral("a{+}b{=}c \\mathord{+}"), false);
    check(qFuzzyCompare(Formula::of(QStringLiteral("a+b=c "), false)->width(), width), "the same afterwards");

    // From somebody who means harm. In a thread, which has little stack.
    const std::unique_ptr<QThread> thread(QThread::create([] {
        QElapsedTimer t;
        const auto look = [&t](const QString& latex, const char* what) {
            t.start();
            Formula::of(latex, true);
            if (t.elapsed() > 400) {
                check(false, "too slow:", QStringLiteral("%1 %2 ms").arg(QLatin1String(what)).arg(t.elapsed()));
            }
        };
        look(QStringLiteral("{").repeated(2000) + QStringLiteral("x") + QStringLiteral("}").repeated(1990), "braces");
        look(QStringLiteral("\\sqrt{").repeated(500) + QStringLiteral("x") + QStringLiteral("}").repeated(500), "roots");
        look(QStringLiteral("x^{").repeated(900) + QStringLiteral("x") + QStringLiteral("}").repeated(900), "powers");
        look(QStringLiteral("x") + QStringLiteral("'").repeated(3900), "primes");
        look(QStringLiteral("x") + QStringLiteral("^1").repeated(1900), "one after the other");
        look(QStringLiteral("a\\over ").repeated(400), "over");
        look(QStringLiteral("\\left(").repeated(600) + QStringLiteral("\\right)").repeated(600), "brackets");
        look(QStringLiteral("\\begin{array}{*{99999999}{c}}a\\end{array}"), "columns");
        look(QStringLiteral("\\begin{array}{*{99}{*{99}{*{99}{c}}}}a\\end{array}"), "columns of columns");
        look(QStringLiteral("\\begin{matrix}") + QStringLiteral("&").repeated(1000) + QStringLiteral("\\\\ ").repeated(900) + QStringLiteral("\\end{matrix}"), "cells");
        look(QStringLiteral("\\begin{matrix}\\hdotsfor{999999999}\\end{matrix}"), "dots");
        look(QStringLiteral("\\begin{matrix}\\multicolumn{999999999}{c}{x}\\end{matrix}"), "many columns");
        look(QStringLiteral("\\romannumeral{999999999}"), "Roman");
        look(QStringLiteral("\\rule{99999999em}{99999999em}"), "a large box");
        look(QStringLiteral("\\scalebox{99999999}{x}"), "large letters");
        look(QStringLiteral("\\begin{matrix}").repeated(100) + QStringLiteral("x") + QStringLiteral("\\end{matrix}").repeated(100), "matrices");
        look(QStringLiteral("x").repeated(4000), "long");
        look(QStringLiteral("\\int").repeated(1300), "integrals");
        // Everything mixed
        QRandomGenerator r(7);
        const QStringList parts{"\\frac", "{", "}", "{", "}", "x", "1", "^", "_", "\\sqrt", "[", "]", "\\left", "\\right", "(", ")", "|", ".", "\\begin{matrix}",
                                "\\end{matrix}", "&", "\\\\", "\\begin{array}{c|c}", "\\end{array}", "\\sum", "\\limits", "\\over", "'", "$", " ", "\\text", "\\hat", "\\color{red}",
                                "\\mathbf", "\\overline", "\\hline", "\\stackrel", "\\rotatebox{30}", "\\multicolumn{2}{c}", "\\binom", "%", "~", "\\,", "#", "\\ ", "\\char", "\\hspace{1em}",
                                "\\begin{cases}", "\\end{cases}", "\u03b1", "\u4e2d", "\\big", "\\middle", "*", "@", "\\prescript", "\\sideset", "\\underbrace", "\\cancel", "\\longdiv", "\\multirow{2}{1em}"};
        t.start();
        QElapsedTimer all;
        all.start();
        int good = 0, tried = 0;
        const int most = qEnvironmentVariableIntValue("SN_TEST_FORMULAS") > 0 ? qEnvironmentVariableIntValue("SN_TEST_FORMULAS") : 20000;
        for (; tried < most; ++tried) {
            QString latex;
            for (int n = r.bounded(1, 14); n > 0; --n) {
                latex += parts[r.bounded(int(parts.size()))];
            }
            t.start();
            good += Formula::of(latex, r.bounded(2) == 1)->isGood();
            if (t.elapsed() > 300) {
                check(false, "too slow:", latex);
            }
        }
        printf("  %d mixed ones, %d can be read, %lld ms\n", tried, good, (long long)all.elapsed());
    }));
    thread->setStackSize(1024 * 1024);
    thread->start();
    thread->wait();

    // In a line: on the base line of the letters, and never outside of its line
    for (const char* latex : {"x", "\\frac{a}{b}", "x_{y_z}", "\\begin{pmatrix}a\\\\b\\\\c\\end{pmatrix}", "\\int_a^b", "\\sqrt{g}"}) {
        for (const int heading : {0, 1}) {
            QTextDocument d;
            StyledText t = withFormula(QString::fromUtf8(latex), TextPiece::Formula::Line, QStringLiteral("Ax "), QStringLiteral(" xA"));
            QList<TextParagraph> p = t.paragraphs();
            p[0].heading = heading;
            t = StyledText(p);
            t.fill(d, base());
            d.setTextWidth(400);
            check(StyledText::of(d) == t && d.toPlainText().size() == 7, "one letter of the document", show(StyledText::of(d)));
            const qreal size = heading ? 16 * 1.6 : 16;
            const auto formula = Formula::of(QString::fromUtf8(latex), false);
            const QTextLine line = d.begin().layout()->lineAt(0);
            QTextDocument plain;
            StyledText({p[0]}).changed([](TextPiece& piece) { piece.formula = TextPiece::Formula::No; piece.text = QStringLiteral("x"); }).fill(plain, base());
            plain.setTextWidth(400);
            const QTextLine letters = plain.begin().layout()->lineAt(0);
            check(line.ascent() + 0.6 >= formula->height() * size && line.descent() + 0.6 >= formula->depth() * size, "there is room for it",
                  QStringLiteral("%1: %2 %3, %4 %5").arg(QLatin1String(latex)).arg(line.ascent()).arg(line.descent()).arg(formula->height() * size).arg(formula->depth() * size));
            check(formula->depth() * size > letters.descent() || line.descent() <= letters.descent() + 0.6, "no more room below than letters need", QLatin1String(latex));

            QImage image(420, 160, QImage::Format_RGB32);
            image.fill(Qt::white);
            QPainter painter(&image);
            painter.translate(5, 5);
            QAbstractTextDocumentLayout::PaintContext context;
            context.palette.setColor(QPalette::Text, Qt::black);
            d.documentLayout()->draw(&painter, context);
            painter.end();
            // The lowest dot of the formula is where it should be
            const qreal left = line.cursorToX(3), right = line.cursorToX(4);
            int low = -1, high = -1;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = int(5 + left) + 1; x < int(5 + right) - 1; ++x) {
                    if (qGray(image.pixel(x, y)) < 160) {
                        low = y;
                        high = high < 0 ? y : high;
                    }
                }
            }
            QRectF box;
            for (const Formula::Shape& shape : formula->shapes()) {
                box |= shape.path.boundingRect();
            }
            const qreal baseline = 5 + line.y() + line.ascent();
            check(qAbs(low + 1 - (baseline + box.bottom() * size)) < 1.6 && qAbs(high - (baseline + box.top() * size)) < 1.6, "drawn on the base line",
                  QStringLiteral("%1: %2 to %3 instead of %4 to %5").arg(QLatin1String(latex)).arg(high).arg(low + 1).arg(baseline + box.top() * size).arg(baseline + box.bottom() * size));
        }
    }

    // One that is too wide becomes smaller
    QTextDocument narrow;
    withFormula(QStringLiteral("a+b+c+d+e+f+g+h+i+j+k+l+m+n+o+p+q+r+s+t+u+v+w+x+y+z"), TextPiece::Formula::Own).fill(narrow, base());
    narrow.setTextWidth(120);
    StyledText::refit(narrow);
    check(narrow.begin().layout()->lineAt(0).naturalTextWidth() <= 120.5, "it fits the box",
          QStringLiteral("%1, document %2").arg(narrow.begin().layout()->lineAt(0).naturalTextWidth()).arg(narrow.textWidth()));

    // Colour of the text, stored, found
    const StyledText t = withFormula(QStringLiteral("\\frac{1}{2}"), TextPiece::Formula::Line, QStringLiteral("half "));
    check(t.toMarkdown() == QLatin1String("half $\\frac{1}{2}$") && t.toPlain() == t.toMarkdown(), "as Markdown");
    Box box{QString()};
    box.setStyled(t);
    const auto layout = TextBoxObject::buildLayout(box.layoutInput(1.0));
    check(layout && layout->findTextRects(QStringLiteral("FRAC"), false, false).size() == 1 && layout->findTextRects(QStringLiteral("half"), false, false).size() == 1, "found by its LaTeX");
    check(StyledText::words(*layout->document).contains(QLatin1String("half \\frac{1}{2}")), "with words around it");
    // What can't be read is there as it was typed, and is still a formula
    const StyledText broken = withFormula(QStringLiteral("\\frac{1"), TextPiece::Formula::Line);
    QTextDocument d;
    broken.fill(d, base());
    check(d.toPlainText() == QLatin1String("$\\frac{1$") && StyledText::of(d) == broken, "one that can't be read is text");
}

/// How far the line furthest from the paper's is away from it, for a box whose upper edge is on one
inline qreal offTheLines(const QTextDocument& document, qreal top, qreal lines)
{
    qreal worst = 0.0;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const qreal y = block.layout()->position().y();
        if (block.length() == 2 && StyledText::isFormula(block.begin().fragment().charFormat())) {
            continue;  // alone it is in the middle of its lines
        }
        for (int i = 0; i < block.layout()->lineCount(); ++i) {
            const QTextLine line = block.layout()->lineAt(i);
            const qreal base = top + y + line.y() + line.ascent() + 0.5;  // it stands on the line, not in it
            worst = qMax(worst, qAbs(base - lines * std::round(base / lines)));
        }
    }
    return worst;
}

/// Text on the lines of the paper (4.11)
inline void testOnLines()
{
    const StyledText all = parsed(R"([
        {"heading": 1, "pieces": [{"text": "Heading that is long enough to go on in the next line"}]},
        {"pieces": [{"text": "Only Latin gypq, "}, {"text": "bold", "bold": true}, {"text": " 速度等于距离 ภาษาไทย עברית and more so that it goes on for some lines of the paper"}]},
        {},
        {"heading": 2, "pieces": [{"text": "二"}]},
        {"list": "points", "pieces": [{"text": "a point that is long enough to go on in the next line of it"}]},
        {"list": "numbers", "indent": 1, "pieces": [{"text": "one"}]},
        {"list": "boxes", "done": true, "pieces": [{"text": "done"}]},
        {"pieces": [{"text": "a line with "}, {"text": "\\frac{1}{2}", "formula": "line"}, {"text": " in it"}]},
        {"pieces": [{"text": "\\sum_{i=1}^{n} \\frac{\\sqrt{x_i}}{1+\\frac{a}{b}}", "formula": "own"}]},
        {"pieces": [{"text": "words, "}, {"text": "\\begin{pmatrix}a&b\\\\c&d\\\\e&f\\end{pmatrix}", "formula": "line"}, {"text": " and a lot of other words around it, for more than one line"}]},
        {"pieces": [{"text": "large ", "size": 48}, {"text": "and small", "size": 9}]},
        {"heading": 3, "pieces": [{"text": "End"}]},
        {"pieces": [{"text": "$\\frac{1"}]}
    ])");
    check(all.paragraphs().size() == 13, "text for the lines");
    const QString pictures = qEnvironmentVariable("SN_TEST_SHOT");
    for (const qreal lines : {8.0, 16.0, 24.0, 32.0, 45.0, 64.0}) {
        for (const char* font : {"", "Carlito", "Liberation Serif", "DejaVu Sans"}) {
            Box box{QString(), 420};
            box.setStyled(all);
            box.fontFamily = QString::fromLatin1(font);
            box.fontSize = StyledText::sizeForLines(lines);
            box.lineStep = lines;
            box.reflowToWidth(420);
            const TextBoxLayoutResult* layout = box.ensureLayout();
            const QString which = QStringLiteral("%1 apart, \"%2\"").arg(lines).arg(QLatin1String(font));
            const qreal off = offTheLines(*layout->document, layout->contentRect.top(), lines);
            check(off < 0.1, "every line on one of the paper", QStringLiteral("%1: off by %2").arg(which).arg(off));
            // In a box that ends below the last one
            const QTextBlock last = layout->document->lastBlock();
            const QTextLine line = last.layout()->lineAt(last.layout()->lineCount() - 1);
            const qreal base = layout->contentRect.top() + last.layout()->position().y() + line.y() + line.ascent();
            check(box.size.height() - base > 0.25 * lines && box.size.height() - base < 0.45 * lines + 2, "as high as it needs",
                  QStringLiteral("%1: %2 below the last base line").arg(which).arg(box.size.height() - base));
            check(StyledText::of(*layout->document) == all, "it is the same text", which);
            // The same when it is laid out again, and by an editor that changes it
            const StyledText::OnLines before = StyledText::putOnLines(*layout->document, box.textBase());
            check(qAbs(before.top - layout->contentRect.top()) < 0.01 && before.height == box.size.height(), "again the same", which);
            QTextCursor typing(layout->document.get());
            for (const int at : {0, 60, 130, 200}) {
                typing.setPosition(at);
                typing.insertText(QStringLiteral("速 more\nand"));
            }
            const StyledText::OnLines now = StyledText::putOnLines(*layout->document, box.textBase());
            const qreal typed = offTheLines(*layout->document, now.top, lines);
            check(typed < 0.1, "also after typing", QStringLiteral("%1: off by %2").arg(which).arg(typed));

            if (!pictures.isEmpty() && (lines == 32.0 || lines == 24.0) && qstrlen(font) == 0) {
                box.invalidateLayoutCache();
                QImage image(480, int(box.size.height()) + 2 * int(lines), QImage::Format_RGB32);
                image.fill(Qt::white);
                QPainter p(&image);
                p.setPen(QColor(185, 200, 225));
                for (qreal y = lines; y < image.height(); y += lines) {
                    p.drawLine(QPointF(0, y), QPointF(480, y));
                }
                box.position = QPointF(lines, lines);
                box.backgroundColor = QColor(255, 255, 255, 0);
                box.showBorder = false;
                box.render(p, 1.0);
                p.end();
                image.save(pictures + QStringLiteral("/onlines-%1.png").arg(int(lines)));
            }
        }
    }

    // A formula alone touches neither the words above nor those below
    for (const char* latex : {"\\frac{1}{2}", "\\frac{\\frac{a}{b}}{c}", "\\sum_{i=1}^{n} i", "\\int_0^1 x", "\\begin{pmatrix}a&b\\\\c&d\\\\e&f\\end{pmatrix}", "\\sqrt{\\frac{\\frac{a}{b}}{\\frac{c}{d}}}"}) {
        for (const qreal lines : {16.0, 24.0, 32.0, 45.0}) {
            Box box{QString()};
            TextParagraph words, own;
            words.pieces = {[] { TextPiece p; p.text = QStringLiteral("速gyp"); return p; }()};
            own.pieces = {[&] { TextPiece p; p.text = QString::fromLatin1(latex); p.formula = TextPiece::Formula::Own; return p; }()};
            box.setStyled(StyledText({words, own, words}));
            box.fontSize = StyledText::sizeForLines(lines);
            box.lineStep = lines;
            box.backgroundColor = QColor(255, 255, 255, 0);
            box.showBorder = false;
            box.reflowToWidth(200);
            const auto layout = box.ensureLayout();
            const qreal first = layout->contentRect.top() + layout->document->begin().layout()->lineAt(0).ascent() + layout->document->begin().layout()->lineAt(0).y();
            const QTextBlock end = layout->document->lastBlock();
            const qreal last = layout->contentRect.top() + end.layout()->position().y() + end.layout()->lineAt(0).y() + end.layout()->lineAt(0).ascent();
            constexpr int kFine = 4;
            QImage image((box.size * kFine).toSize(), QImage::Format_Grayscale8);
            image.fill(Qt::white);
            {
                QPainter p(&image);
                box.render(p, kFine);
            }
            // Rows without any ink between the first words and the last
            const auto white = [&](qreal from, qreal to) {
                int most = 0, run = 0;
                for (int y = int(from * kFine); y < int(to * kFine); ++y) {
                    bool ink = false;
                    for (int x = 0; x < image.width() && !ink; ++x) {
                        ink = image.constScanLine(y)[x] < 200;
                    }
                    run = ink ? 0 : run + 1;
                    most = qMax(most, run);
                }
                return most / qreal(kFine);
            };
            const qreal above = white(first, (first + last) / 2 - lines * 0.2), below = white((first + last) / 2 + lines * 0.2, last);
            check(above >= 0.75 && below >= 0.75, "a formula alone touches nothing",
                  QStringLiteral("%1, %2 apart: %3 above, %4 below, %5 lines").arg(QLatin1String(latex)).arg(lines).arg(above).arg(below).arg((last - first) / lines - 1));
            check(qAbs((last - first) / lines - std::round((last - first) / lines)) < 0.01, "and takes whole lines");
            if (lines == 32) printf("  %s: %g lines, %.1f free above, %.1f below\n", latex, (last - first) / lines - 1, above, below);
        }
    }

    // As fast as other text, also at every key
    {
        TextParagraph words;
        words.pieces = {[] { TextPiece p; p.text = QStringLiteral("Some words that go on until they need another line of the paper, or two"); return p; }()};
        const StyledText much(QList<TextParagraph>(1000, words));
        for (const qreal lines : {0.0, 32.0}) {
            Box box{QString(), 400};
            box.setStyled(much);
            box.fontSize = 20;
            box.lineStep = lines;
            QElapsedTimer time;
            time.start();
            box.reflowToWidth(400);
            const qreal made = time.nsecsElapsed() / 1e6;
            QTextDocument& document = *box.ensureLayout()->document;
            QTextCursor c(&document);
            c.setPosition(5000);
            time.restart();
            for (int i = 0; i < 20; ++i) {
                c.insertText(QStringLiteral("a"));
                if (lines > 0) {
                    StyledText::putOnLines(document, box.textBase());
                }
                document.documentLayout()->documentSize();
            }
            printf("  1000 paragraphs, %s: made in %.1f ms, a key %.2f ms\n", lines > 0 ? "on lines" : "as before", made, time.nsecsElapsed() / 20e6);
        }
    }

    // One line and nothing in it
    for (const char* text : {"", "a"}) {
        Box box{QString()};
        box.setStyled(StyledText::fromPlain(QString::fromLatin1(text)));
        box.fontSize = 20;
        box.lineStep = 32;
        box.reflowToWidth(200);
        check(box.size.height() == 42 && offTheLines(*box.ensureLayout()->document, box.ensureLayout()->contentRect.top(), 32) < 0.1, "a single line", QString::number(box.size.height()));
    }

    // Stored; and without it nothing is different
    Box box{QStringLiteral("some **words**")};
    box.lineStep = 32;
    box.reflowToWidth(260);
    check(offTheLines(*box.ensureLayout()->document, box.ensureLayout()->contentRect.top(), 32) < 0.1, "Markdown too");
    const auto back = InsertedObject::fromJson(box.toJson());
    check(back && static_cast<TextBoxObject&>(*back).lineStep == 32 && back->size == box.size, "stored");
    check(static_cast<TextBoxObject&>(*box.pictureCopy()).lineStep == 32 && static_cast<TextBoxObject&>(*box.exportCopy(true)).lineStep == 32, "in copies");
    const size_t key = box.pictureKey();
    box.lineStep = 0;
    box.reflowToWidth(260);
    check(!box.toJson().contains(QLatin1String("lineStep")) && box.pictureKey() != key && box.size.height() < 40, "turned off it is as before");
    QJsonObject odd = box.toJson();
    odd[QStringLiteral("lineStep")] = -3;
    check(static_cast<TextBoxObject&>(*InsertedObject::fromJson(odd)).lineStep == 0, "nonsense is nothing");
    check(StyledText::sizeForLines(32) == 20 && StyledText::sizeForLines(10) == 13 && StyledText::sizeForLines(100) == 30, "sizes that fit");
}

/// Notes are only Markdown: what is between dollars is a formula there
inline void testNotes()
{
    const auto read = [](const QString& markdown) {
        QStringList formulas;
        TextBoxObject box;
        box.textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
        box.setText(StyledText::withoutFormulas(markdown, formulas));
        return box.asStyled().withFormulas(formulas);
    };
    const auto count = [](const StyledText& text) {
        int all = 0;
        for (const TextParagraph& p : text.paragraphs()) {
            all += int(std::count_if(p.pieces.cbegin(), p.pieces.cend(), [](const TextPiece& piece) { return piece.formula != TextPiece::Formula::No; }));
        }
        return all;
    };
    const StyledText text = read(QStringLiteral("For $n > 2$ and **$a_1*b_2*c$** use\n\n$$\\det A = \\sum_{i=1}^{n} a_{ij}$$\n\n- [ ] $\\frac{a}{b}$"));
    check(count(text) == 4, "four formulas");
    check(text.toPlain().contains(QLatin1String("a_1*b_2*c")) && text.toPlain().contains(QLatin1String("\\sum_{i=1}^{n} a_{ij}")), "Markdown leaves them alone");
    check(read(text.toMarkdown()) == text && read(text.toMarkdown()).toMarkdown() == text.toMarkdown(), "written and read again");
    for (const char* mixed : {"**a$x$b** c", "*$x$* and ~~d $y$~~", "[$x$](https://a.b/c)", "see [the $x$](https://a.b/c) there", "**$x$**$y$**z**"}) {
        const StyledText once = read(QString::fromUtf8(mixed)), twice = read(once.toMarkdown());
        check(count(once) >= 1 && count(twice) == count(once) && twice.toPlain() == once.toPlain() && twice.toMarkdown() == once.toMarkdown(), mixed, once.toMarkdown());
    }
    check(read(QStringLiteral("[$x$](https://a.b/c)")).toMarkdown() == QLatin1String("[$x$](https://a.b/c)"), "a formula stays a link");
    for (const char* plain : {"$5 or $6", "5$ or 6$", "US$ and $", "\\$x\\$", "$ x $", "a $b\nc$ d", "$$", "$$$$", "$"}) {
        check(count(read(QString::fromUtf8(plain))) == 0, plain);
    }
    const StyledText money = read(QStringLiteral("costs $5 or $6"));
    check(money.toPlain() == QLatin1String("costs $5 or $6") && read(money.toMarkdown()) == money, "dollars stay dollars");
    for (const char* odd : {"\\", "$\\", "$a\\$", "\uE000 $x$", "$$a\n\nb$$"}) {
        read(QString::fromUtf8(odd));
    }
    check(count(read(QStringLiteral("$$a\nb$$"))) == 1, "over two lines");

    // What `$$` stands around has its own line
    const auto lines = [&](const char* markdown) {
        QStringList all;
        const StyledText text = read(QString::fromUtf8(markdown));
        for (const TextParagraph& p : text.paragraphs()) {
            QString line;
            for (const TextPiece& piece : p.pieces) {
                line += piece.formula == TextPiece::Formula::Own ? QStringLiteral("[%1]").arg(piece.text) : piece.text;
            }
            all += line.replace(QChar(QChar::LineSeparator), QLatin1Char('|'));
        }
        return all.join(QLatin1Char('/'));
    };
    const std::pair<const char*, const char*> own[] = {
        {"$$x$$", "[x]"}, {"so $$x$$", "so/[x]"}, {"$$x$$ so", "[x]/so"}, {"a $$x$$ b $$y$$ c", "a/[x]/b/[y]/c"}, {"$$x$$ $$y$$", "[x]/[y]"},
        {"- a $$x$$ b", "a|[x]|b"}, {"- $$x$$ $$y$$", "[x]|[y]"}, {"a $x$ b", "a x b"}, {"# a $$x$$ b", "a|[x]|b"},
    };
    for (const auto& [markdown, wanted] : own) {
        check(lines(markdown) == QLatin1String(wanted), markdown, lines(markdown));
        const StyledText once = read(QString::fromUtf8(markdown));
        const StyledText twice = read(once.toMarkdown());
        check(twice == once && once.withOwnLines() == once, "again the same", QString::fromUtf8(QJsonDocument(twice.toJson({})).toJson(QJsonDocument::Compact) + "\n" + QJsonDocument(once.toJson({})).toJson(QJsonDocument::Compact)));
    }

    // Two high ones, one below the other: in two paragraphs, and in the lines of one
    for (const char* latex : {"\\frac{\\frac{a}{b}}{\\frac{c}{d}}", "\\begin{matrix}a\\\\b\\\\c\\end{matrix}"}) {
        TextPiece formula, words;
        formula.text = QString::fromLatin1(latex);
        words.text = QStringLiteral(" and some more words that need a line ");
        for (const auto kind : {TextPiece::Formula::Line, TextPiece::Formula::Own}) {
            formula.formula = kind;
            TextParagraph one, wrapped;
            one.pieces = {formula};
            wrapped.pieces = {formula, words, formula, words, formula};
            for (const StyledText& styled : {StyledText({one, one, one}), StyledText(QList<TextParagraph>{wrapped})}) {
                TextBoxObject box;
                box.textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
                box.setStyled(styled);
                box.lineStep = 32;
                box.fontSize = StyledText::sizeForLines(32);
                box.reflowToWidth(260);
                const QTextDocument& document = *box.ensureLayout()->document;
                const std::shared_ptr<const Formula> drawn = Formula::of(formula.text, kind == TextPiece::Formula::Own);
                QList<qreal> bases;
                for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
                    for (int i = 0; i < block.layout()->lineCount(); ++i) {
                        const QTextLine line = block.layout()->lineAt(i);
                        if (block.text().mid(line.textStart(), line.textLength()).contains(QChar::ObjectReplacementCharacter)) {
                            bases += block.layout()->position().y() + line.y() + line.ascent();
                        }
                    }
                }
                check(bases.size() >= 2, "several lines with formulas");
                for (int i = 1; i < bases.size(); ++i) {
                    check(bases[i] - bases[i - 1] >= (drawn->height() + drawn->depth()) * box.fontSize, "formulas don't touch each other",
                          QStringLiteral("%1: %2 apart").arg(QLatin1String(latex)).arg(bases[i] - bases[i - 1]));
                }
            }
        }
    }
}

inline bool runAllTests()
{
    failures = 0;
    testOnLines();
    testFormulas();
    testStored();
    testBox();
    testOldBoxes();
    testMarkdown();
    testAsWritten();
    testNotes();
    testForeign();
    testInsert();
    testRandom(400);
    printf("styled text: %d failures\n", failures);
    return failures == 0;
}

} // namespace StyledTextTests
