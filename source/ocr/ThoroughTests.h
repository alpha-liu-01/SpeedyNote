#pragma once

// ============================================================================
// Tests of reading thoroughly (2.0.0, OCR Phase 5)
// ============================================================================
// Run with: speedynote --test-thorough (debug-output builds)
//
// The large model isn't needed: this program itself plays it (SN_FAKE_THOROUGH), with
// answers that real ones were like, and all that can go wrong: it dies, never answers,
// leaves lines out, repeats itself.
// ============================================================================

#include "InkReader.h"
#include "LargePicture.h"
#include "ThoroughReader.h"
#include "ThoroughText.h"
#include "../strokes/VectorStroke.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <cstdio>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

class ThoroughTests
{
public:
    static bool runAll()
    {
        const struct { const char* name; void (*run)(); } tests[] = {
            {"formulas", formulas},
            {"rows and lines", rowsAndLines},
            {"words get their places", places},
            {"pictures", pictures},
            {"asking", asking},
            {"trouble", trouble},
            {"held while the pen is down", held},
            {"a page", page},
        };
        const QString only = qEnvironmentVariable("SN_TEST_PART");
        bool all = true;
        for (const auto& test : tests) {
            if (!only.isEmpty() && !QString::fromLatin1(test.name).contains(only)) {
                continue;
            }
            s_ok = true;
            QElapsedTimer time;
            time.start();
            test.run();
            printf("  %s %s (%lld ms)\n", s_ok ? "PASS" : "FAIL", test.name, static_cast<long long>(time.elapsed()));
            fflush(stdout);
            all = all && s_ok;
        }
        printf("=== Reading thoroughly: %s ===\n", all ? "PASSED" : "FAILED");
        return all;
    }

    /// Instead of the large model. The file in SN_FAKE_THOROUGH has an answer in each line, | is a new row.
    /// SN_FAKE_ANSWERS: if the answers are in another one. SN_FAKE_DEVICES: what it says to --devices
    static int fake(bool devices = false)
    {
        if (devices) {
            say(qgetenv("SN_FAKE_DEVICES"));
            return 0;
        }
#ifdef Q_OS_WIN
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        QFile file(qEnvironmentVariable("SN_FAKE_ANSWERS", qEnvironmentVariable("SN_FAKE_THOROUGH")));
        if (!file.open(QIODevice::ReadWrite)) {
            return 9;
        }
        QList<QByteArray> answers = file.readAll().split('\n');
        if (answers.value(0) == "!mute") {
            QThread::sleep(100);
        }
        if (answers.value(0) == "!broken") {
            say("failed 0 7\nno good");
            return 1;
        }
        say("ready 0 0\n");
        char line[256];
        while (std::fgets(line, sizeof line, stdin)) {
            int number = 0, width = 0, height = 0, longest = 0;
            if (std::sscanf(line, "read %d %d %d %d", &number, &width, &height, &longest) != 4) {
                continue;
            }
            QByteArray picture(qsizetype(width) * height, 0);
            if (std::fread(picture.data(), 1, size_t(picture.size()), stdin) != size_t(picture.size())) {
                break;
            }
            QByteArray answer = answers.isEmpty() ? QByteArray() : answers.takeFirst();
            // What is left is for the next one, if this one dies
            file.resize(0);
            file.seek(0);
            file.write(answers.join('\n'));
            file.flush();
            if (answer == "!die") {
                return 7;
            }
            if (answer == "!fail") {
                say("failed " + QByteArray::number(number) + " 4\noops");
                continue;
            }
            if (answer == "!slow") {
                QThread::msleep(600);
                answer = answers.isEmpty() ? QByteArray() : answers.takeFirst();
            }
            const bool isCut = answer.startsWith('~');  // it didn't come to an end
            int sure = 990;
            if (answer.contains("?")) {
                sure = 300;
            }
            answer.replace('|', '\n').replace("~", "").replace("?", "");
            QByteArray pieces;
            for (qsizetype i = 0; i < answer.size(); i += 2) {  // cuts through characters as well
                const QByteArray piece = answer.mid(i, 2);
                pieces += QByteArray::number(piece.size()) + ' ' + QByteArray::number(sure) + ':' + piece;
            }
            say("text " + QByteArray::number(number) + ' ' + QByteArray::number(pieces.size()) + (isCut ? " 0 5 5\n" : " 1 5 5\n") + pieces);
        }
        return 0;
    }

private:
    static inline bool s_ok = true;
    static void say(const QByteArray& what)
    {
        std::fwrite(what.constData(), 1, size_t(what.size()), stdout);
        std::fflush(stdout);
    }
    static bool check(bool ok, const QString& what)
    {
        if (!ok) {
            printf("    FAILED: %s\n", qPrintable(what));
            s_ok = false;
        }
        return ok;
    }
    static QStringList cleaned(const char* answer)
    {
        QStringList list;
        for (const ThoroughText::Said& row : ThoroughText::rows({{QByteArray(answer), 0.9f}})) {
            check(row.sure.size() == row.text.size(), QStringLiteral("each character has its number: ") + row.text);
            list.append(row.text);
        }
        return list;
    }
    static void same(const char* answer, const QStringList& wanted)
    {
        const QStringList got = cleaned(answer);
        check(got == wanted, QStringLiteral("%1\n      wanted %2\n      got    %3").arg(QString::fromUtf8(answer), wanted.join(QStringLiteral(" ⏎ ")), got.join(QStringLiteral(" ⏎ "))));
    }

    static void formulas()
    {
        same("Only words, 50 % of them.", {QStringLiteral("Only words, 50 % of them.")});
        same(R"(so \(x = 2\) or \(x = 3\).)", {QStringLiteral("so $x=2$ or $x=3$.")});
        same(R"(\(\text{Solve } x^2 - 5x + 6 = 0\))", {QStringLiteral("Solve $x^2-5x+6=0$")});
        same(R"(\(x = \frac{1}{2}\))", {QStringLiteral("$$x=\\frac{1}{2}$$")});
        same(R"(\[E = mc^2\])", {QStringLiteral("$$E=mc^2$$")});
        same(R"(\(\lim_{x \to 0} \frac{\sin x}{x} = 1 \quad \text{面积} A = \pi r^2 \text{周长} C = 2\pi r\))",
             {QStringLiteral("$\\lim_{x\\to0}\\frac{\\sin x}{x}=1$ 面积$A=\\pi r^2$周长$C=2\\pi r$")});
        same(R"(\(a^2+b^2=c^2 \text{ 所以 } c=\sqrt{a^2+b^2} \quad A=\begin{pmatrix} 1 & 2 \\ 3 & 4 \end{pmatrix}\begin{pmatrix} x \\ y \end{pmatrix}\))",
             {QStringLiteral("$a^2+b^2=c^2$ 所以 $c=\\sqrt{a^2+b^2}$ $A=\\begin{pmatrix}1&2\\\\3&4\\end{pmatrix}\\begin{pmatrix}x\\\\y\\end{pmatrix}$")});
        same(R"(\(\begin{aligned} \text{Solve } x^2 = 4 \\ \text{so } x &= 2 \end{aligned}\))", {QStringLiteral("Solve $x^2=4$"), QStringLiteral("so $x=2$")});
        same(R"(\(\rightarrow\) next page)", {QStringLiteral("→ next page")});
        same(R"(about \(50\%\) of it)", {QStringLiteral("about 50% of it")});
        same(R"(times a column with } x \text{ and } y.)", {QStringLiteral("times a column with x and y.")});
        same("\\text{a column with } x\n\\text{two", {QStringLiteral("a column with x"), QStringLiteral("two")});
        same("a {set} and a }", {QStringLiteral("a {set} and a }")});
        same(R"(\(\underline{\text{Photosynthesis needs light}}\))", {QStringLiteral("Photosynthesis needs light")});
        same(R"(snake\_case \& more)", {QStringLiteral("snake_case & more")});
        same(R"(\(\frac{1}{2\) cut)", {QStringLiteral("\\frac{1}{2 cut")});
        same(R"(\(x_1)", {QStringLiteral("$$x_1$$")});
        same(R"(\(f(x) = \begin{cases} 1 & x > 0 \\ 0 & \text{otherwise} \end{cases}\))", {QStringLiteral("$$f(x)=\\begin{cases}1&x>0\\\\0&\\text{otherwise}\\end{cases}$$")});
        same("one\ntwo\n\n  three ", {QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")});
        same("", {});
        // Words that were taken for formulas, and formulas that look like words
        same(R"(明天的\(q_{Uiz}\)考\(^{ch}_{Pter}\)五)", {QStringLiteral("明天的$q_{Uiz}$考chPter五")});
        same(R"(call \(M_{n}d_{o}a_{yy}\) at two)", {QStringLiteral("call Mndoayy at two")});
        same(R"(\(ZW\ddot{O}_{i}f_{B}oxer\) jagen)", {QStringLiteral("ZWÖifBoxer jagen")});
        same(R"(\(HTP_{请求}^{404}\))", {QStringLiteral("HTP请求404")});
        same(R"(\(x_{i}y_{i}z_{i}\) and \(v_{max}\) and \(a_nb_n\) and \(F_1F_2\) and \(abc\))", {QStringLiteral("$x_{i}y_{i}z_{i}$ and $v_{max}$ and $a_nb_n$ and $F_1F_2$ and $abc$")});
        for (const char* odd : {R"(}}{ \end{x} \) \( $ \begin{ \text{ & \\ \)", R"(\()", R"(\text{\)\()", "\\", "$$$", "\xe4\xb8", R"(\begin{aligned)", R"(\(\underline{{{\)})"}) {
            cleaned(odd);  // whatever becomes of it, no crash
        }
        check(ThoroughText::plain(QStringLiteral("$x^{2}+\\frac{1}{2}\\pi$")) == QStringLiteral("x2+12π"), "for comparing");
        check(ThoroughText::split(QStringLiteral("so $x = 2$, or (see $y$) 面积$A$。")) == QStringList({QStringLiteral("so"), QStringLiteral("$x = 2$,"), QStringLiteral("or"),
                  QStringLiteral("(see"), QStringLiteral("$y$)"), QStringLiteral("面"), QStringLiteral("积"), QStringLiteral("$A$"), QStringLiteral("。")}), ThoroughText::split(QStringLiteral("so $x = 2$, or (see $y$) 面积$A$。")).join(u'|'));
        check(ThoroughText::split(QStringLiteral("$$a b$$")) == QStringList{QStringLiteral("$$a b$$")} && ThoroughText::split(QStringLiteral("5 $ and 6")).size() == 4, "a formula of its own; money");
    }

    static ThoroughText::Said said(const QString& text, float sure = 0.95f) { return {text, QVector<float>(text.size(), sure)}; }

    static void rowsAndLines()
    {
        const QStringList lines{QStringLiteral("the first lime"), QStringLiteral("a secnd one"), QStringLiteral("x2=4"), QStringLiteral("and a last")};
        using namespace ThoroughText;
        check(match({said(QStringLiteral("the first line")), said(QStringLiteral("a second one")), said(QStringLiteral("$x^2=4$")), said(QStringLiteral("and the last"))}, lines) == QVector<int>({0, 1, 2, 3}), "each has its own");
        check(match({said(QStringLiteral("the first line")), said(QStringLiteral("$x^2=4$")), said(QStringLiteral("and the last"))}, lines) == QVector<int>({0, -1, 1, 2}), "one was left out");
        check(match({said(QStringLiteral("the first line")), said(QStringLiteral("a second one")), said(QStringLiteral("something else entirely")), said(QStringLiteral("$x^2=4$")), said(QStringLiteral("and the last"))}, lines) == QVector<int>({0, 1, 3, 4}), "one was made up");
        const auto told = [&](const QVector<Said>& rows) {
            QStringList list;
            for (const Said& one : divide(rows, lines)) {
                check(one.sure.size() == one.text.size(), "each character has its number");
                list.append(one.text);
            }
            return list.join(QLatin1Char('|'));
        };
        check(told({said(QStringLiteral("the first line a second one")), said(QStringLiteral("$x^2=4$ and the last"))}) == QLatin1String("the first line|a second one|$x^2=4$|and the last"), "two in a row");
        check(told({said(QStringLiteral("the first line a second one $x^2=4$ and the last"))}) == QLatin1String("the first line|a second one|$x^2=4$|and the last"), "all in a row");
        check(told({said(QStringLiteral("the first line")), said(QStringLiteral("and the last"))}) == QLatin1String("the first line|||and the last"), "some left out");
        check(divide({said(QStringLiteral("今天去把PDF发email"))}, {QStringLiteral("今天去"), QStringLiteral("把PDF发emai1")}).value(1).text == QStringLiteral("把PDF发email"), "without spaces");
        check(isInvented(QStringLiteral("made いま いま いま いま")) && isInvented(QStringLiteral("بسم الله x = 2 what")) && isInvented(QStringLiteral("๒.๐๐๓๓๐๕")) && isInvented(QStringLiteral("مائارىپ"))
              && isInvented(QStringLiteral("$y_{i}$ $y_{i}$ $y_{i}$ $y_{i}$")), "made up");
        check(!isInvented(QStringLiteral("السلام عليكم")) && !isInvented(QStringLiteral("so....... 1000000000 hahaha $x_1 x_2 x_3$")), "not made up");
        check(match({}, lines) == QVector<int>({-1, -1, -1, -1}) && match({said(QStringLiteral("x"))}, {}).isEmpty(), "nothing");
        check(!isDoubtful(said(QStringLiteral("the first line")), lines[0]) && isDoubtful(said(QStringLiteral("the first line"), 0.4f), lines[0]) && isDoubtful(said(QStringLiteral("what is this")), lines[1]), "doubts");
        check(!isWorse(said(QStringLiteral("quite different")), lines[0]) && isWorse(said(QStringLiteral("quite different"), 0.4f), lines[0]) && isWorse(said(QString()), lines[0])
              && isWorse(said(QString(200, QLatin1Char('a'))), lines[0]), "better keep the old one");
        check(isWorse(said(QStringLiteral("$$F_{i,m}^{1}(x_{i},f_{i})$$"), 0.7f), QStringLiteral("Filmdosimeter:")) && !isWorse(said(QStringLiteral("$$F_{i,m}^{1}(x_{i},f_{i})$$"), 0.9f), QStringLiteral("Fim(xi,fi)")), "a formula that is none");
        check(isWorse(said(QStringLiteral("-")), QStringLiteral("FAusmsBund Folfen sins")) && !isWorse(said(QStringLiteral("$$\\sqrt{x}$$")), QStringLiteral("V_x__---")), "it gave up");
    }

    static InkWord word(const char* text, double from, double to, double sure = 0.9)
    {
        InkWord w;
        w.text = QString::fromUtf8(text);
        w.from = from;
        w.to = to;
        w.sure = sure;
        return w;
    }
    static QString shown(const QVector<InkWord>& words)
    {
        QStringList list;
        for (const InkWord& w : words) {
            list.append(QStringLiteral("%1[%2-%3]").arg(w.text).arg(qRound(w.from)).arg(qRound(w.to)));
        }
        return list.join(QLatin1Char(' '));
    }

    static void places()
    {
        using InkWords::Span;
        // solu  x2- 5x +6  = 0
        const QVector<Span> strokes{{0, 10}, {12, 20}, {22, 40}, {60, 70}, {72, 80}, {90, 100}, {110, 130}, {140, 150}, {155, 170}, {180, 190}, {200, 210}};
        const QVector<InkWord> small{word("Solu", 0, 40), word("x2-", 60, 100), word("5x", 110, 130), word("+6", 140, 170), word("=", 180, 190), word("0", 200, 210)};
        QVector<InkWord> got = ThoroughText::lay(said(QStringLiteral("Solve $x^2-5x+6=0$")), small, strokes, {0, 210});
        check(shown(got) == QLatin1String("Solve[0-40] $x^2-5x+6=0$[60-210]"), shown(got));
        check(!got.isEmpty() && got.first().sure > 0.9, "how sure");

        // A word that was left out stays, if it was sure
        const QVector<InkWord> five{word("one", 0, 40), word("two", 60, 90), word("three", 110, 170), word("four", 180, 210)};
        got = ThoroughText::lay(said(QStringLiteral("one three four")), five, strokes, {0, 210});
        check(shown(got) == QLatin1String("one[0-40] two[60-100] three[110-170] four[180-210]"), shown(got));
        // Nothing was read before
        got = ThoroughText::lay(said(QStringLiteral("$$x=1$$")), {}, strokes, {0, 210});
        check(shown(got) == QLatin1String("$$x=1$$[0-210]"), shown(got));
        got = ThoroughText::lay(said(QStringLiteral("两个 字")), {word("两", 0, 40), word("个", 60, 100), word("宇", 110, 210)}, strokes, {0, 210});
        check(shown(got) == QStringLiteral("两[0-40] 个 [60-100] 字[110-210]"), shown(got));
        // Where the small engine was surer
        const auto both = [&](const QString& large, float sure, const QVector<InkWord>& before) {
            InkLine line;
            line.words = ThoroughText::lay(said(large, sure), before, strokes, {0, 210});
            return line.text();
        };
        const QVector<InkWord> rank{word("矩", 0, 20, 1), word("阵", 20, 40, 1), word("A的", 40, 80, 0.9), word("rank", 90, 150, 0.95), word("是", 160, 180, 1), word("二", 190, 210, 1)};
        check(both(QStringLiteral("矩阵A的$r_{an}k$是二"), 0.95f, rank) == QStringLiteral("矩阵A的rank是二"), both(QStringLiteral("矩阵A的$r_{an}k$是二"), 0.95f, rank));
        const QVector<InkWord> exam{word("in", 0, 40, 1), word("the", 60, 100, 1), word("exam", 110, 210, 0.98)};
        check(both(QStringLiteral("in the example"), 0.5f, exam) == QLatin1String("in the exam") && both(QStringLiteral("in the example"), 0.97f, exam) == QLatin1String("in the example"), "the surer word");
        const QVector<InkWord> power{word("E", 0, 40, 1), word("=", 60, 100, 1), word("mc2", 110, 210, 0.7)};
        check(both(QStringLiteral("$$E=mc^2$$"), 0.9f, power) == QLatin1String("$$E=mc^2$$"), both(QStringLiteral("$$E=mc^2$$"), 0.9f, power));
        // All strokes are in words, in order, whatever it says
        quint32 random = 7;
        const auto next = [&random](int most) { random = random * 1664525 + 1013904223; return int((random >> 8) % quint32(most)); };
        for (int i = 0; i < 3000; ++i) {
            QVector<InkWord> before;
            double x = 0;
            for (int k = next(6); k > 0; --k) {
                const double wide = 5 + next(60);
                QString text;
                for (int c = 1 + next(6); c > 0; --c) {
                    text += QChar('a' + next(5));
                }
                before.append(word(qPrintable(text), x, x + wide, next(10) / 9.0));
                x += wide + next(20);
            }
            const Span whole(0, std::max(x, 10.0));
            QVector<Span> ink;
            for (int k = 1 + next(12); k > 0; --k) {
                const double from = next(1000) / 1000.0 * whole.second;
                ink.append({from, std::min(whole.second, from + next(40))});
            }
            QString text;
            for (int c = next(30); c > 0; --c) {
                text += QStringLiteral("abcde  $中2")[next(10)];
            }
            const QVector<InkWord> after = ThoroughText::lay(said(text), before, ink, whole);
            double from = 0;
            for (const InkWord& w : after) {
                if (w.from < from - 1e-6 || w.to < w.from || w.to > whole.second + 1e-6 || w.text.isEmpty() || (!w.cuts.isEmpty() && w.cuts.size() != w.text.size() + 1)) {
                    check(false, QStringLiteral("in order: ") + text + QStringLiteral(" | ") + shown(before) + QStringLiteral(" | ") + shown(after));
                    return;
                }
                from = w.from;
            }
        }
    }

    static std::vector<LinePicture::Stroke> letters(int count, double size = 20)
    {
        std::vector<LinePicture::Stroke> line;
        for (int i = 0; i < count; ++i) {
            const double x = i * size * 1.2;
            line.push_back({{x, 0}, {x + size / 2, size}, {x + size, 0}});
        }
        return line;
    }

    static void pictures()
    {
        const LargePicture one = LargePicture::of({letters(5)}, 14), same = LargePicture::of({letters(5, 300)}, 14), six = LargePicture::of(std::vector<std::vector<LinePicture::Stroke>>(6, letters(5)), 14);
        check(one.width % 28 == 0 && one.height % 28 == 0 && one.width > 28 && one.gray.size() == size_t(one.width) * size_t(one.height), "whole squares");
        check(one.width == same.width && one.height == same.height, "the size of the writing doesn't matter");
        check(six.width == one.width && six.height > 2 * one.height && six.height < 6 * one.height, "lines below each other");
        check(*std::min_element(one.gray.begin(), one.gray.end()) < 40 && one.gray.front() == 255, "dark on light");
        check(LargePicture::of({}, 14).width == 0 && LargePicture::of({{}, {{}}}, 14).width == 0, "nothing");
        const LargePicture dot = LargePicture::of({{{{5, 5}}}}, 14), dash = LargePicture::of({{{{0, 5}, {4000, 5}}}}, 14), huge = LargePicture::of({letters(3000)}, 20);
        check(dot.width == 28 && dash.width <= 1792 && huge.width <= 1820, QStringLiteral("odd ones: %1 %2 %3").arg(dot.width).arg(dash.width).arg(huge.width));
    }

    // ----- The program -----

    struct Program {
        QTemporaryDir dir;
        ThoroughReader reader;
        QVector<InkThorough> said;
        int answers = 0, finished = 0, failed = 0;
        ThoroughReader::Trouble trouble = ThoroughReader::Trouble::None;
        QString file = dir.filePath(QStringLiteral("answers"));

        explicit Program(const QByteArray& answers)
        {
            write(answers);
            qputenv("SN_FAKE_THOROUGH", QFile::encodeName(file));
            QObject::connect(&reader, &ThoroughReader::learned, &reader, [this](const QVector<InkThorough>& more) { said += more; ++this->answers; });
            QObject::connect(&reader, &ThoroughReader::finished, &reader, [this] { ++finished; });
            QObject::connect(&reader, &ThoroughReader::failed, &reader, [this](ThoroughReader::Trouble t) { trouble = t; ++failed; });
            reader.setUp({QCoreApplication::applicationFilePath(), file, file, {}, 0});
        }
        ~Program()
        {
            reader.end();
            qunsetenv("SN_FAKE_THOROUGH");
        }
        void write(const QByteArray& answers)
        {
            QFile out(file);
            check(out.open(QIODevice::WriteOnly) && out.write(answers) == answers.size(), "written");
        }
        QString all() const
        {
            QStringList list;
            for (const InkThorough& one : said) {
                list.append(one.ink + QLatin1Char('=') + one.text);
            }
            return list.join(QLatin1Char(';'));
        }
        bool wait(const std::function<bool()>& what, int ms = 15000) { return QTest::qWaitFor(what, ms); }
    };
    static QVector<InkReader::Wanted> wanted(const QStringList& lines)
    {
        QVector<InkReader::Wanted> list;
        for (const QString& line : lines) {
            list.append({QString::number(list.size()), letters(int(line.size())), line});
        }
        return list;
    }

    static void asking()
    {
        {
            Program p("one|two|three|four|five|six\nseven|eight\n");
            p.reader.read(wanted({"one", "two", "three", "four", "five", "six", "seven", "eighd"}));
            check(p.wait([&] { return p.finished == 1; }) && p.answers == 2, "in two pictures");
            check(p.all() == QLatin1String("0=one;1=two;2=three;3=four;4=five;5=six;6=seven;7=eight"), p.all());
            p.write("nine\n");
            p.reader.read(wanted({"nine"}));
            check(p.wait([&] { return p.finished == 2; }), "the same program goes on");
        }
        {
            // The second line is missing, the third in doubt: both once more. The third stays as it was
            Program p("one|three\ntwo\n?zzzzzzzz\n");
            p.reader.read(wanted({"one", "two", "third line"}));
            check(p.wait([&] { return p.finished == 1; }) && p.answers == 3, "once more by themselves");
            check(p.all().startsWith(QLatin1String("0=one;")) && p.all().contains(QLatin1String("1=two")) && p.all().contains(QLatin1String("2=")), p.all());
        }
        {
            Program p("~one|two two two two two two\ntwo\n");
            p.reader.read(wanted({"one", "two"}));
            check(p.wait([&] { return p.finished == 1; }) && p.all() == QLatin1String("0=one;1=two"), QStringLiteral("it repeats itself: ") + p.all());
        }
        {
            Program p("!slow\none\nthree\n");
            p.reader.read(wanted({"one"}));
            check(p.wait([&] { QTest::qWait(300); return true; }), "on its way");
            p.reader.stop();
            p.write("three\n");
            InkReader::Wanted other{QStringLiteral("x"), letters(5), QStringLiteral("three")};
            p.reader.read({other});
            check(p.wait([&] { return p.finished == 1; }) && p.all() == QLatin1String("x=three"), QStringLiteral("stopped, something else: ") + p.all());
        }
    }

    static void trouble()
    {
        {
            Program p("!die\none\n");
            p.reader.read(wanted({"one"}));
            check(p.wait([&] { return p.finished == 1; }) && p.failed == 0 && p.all() == QLatin1String("0=one"), "it dies once: nobody notices");
        }
        {
            Program p("one|two|three|four|five|six\n!die\n!die\n!die\n");
            p.reader.read(wanted({"one", "two", "three", "four", "five", "six", "seven"}));
            check(p.wait([&] { return p.failed == 1; }) && p.trouble == ThoroughReader::Trouble::Ended && p.said.size() == 6, "it dies again and again: what it said stays");
        }
        {
            Program p("!broken\n");
            p.reader.read(wanted({"one"}));
            check(p.wait([&] { return p.failed == 1; }) && p.trouble == ThoroughReader::Trouble::CantStart, "a broken model");
        }
        {
            Program p("!fail\n");
            p.reader.read(wanted({"one"}));
            check(p.wait([&] { return p.failed == 1; }) && p.trouble == ThoroughReader::Trouble::Failed, "it can't");
        }
        {
            Program p("one\n");
            p.reader.setUp({p.dir.filePath(QStringLiteral("nothing")), p.file, p.file, {}, 0});
            p.reader.read(wanted({"one"}));
            check(p.wait([&] { return p.failed == 1; }) && p.trouble == ThoroughReader::Trouble::CantStart, "no program");
        }
    }

    static void held()
    {
#if defined(Q_OS_MACOS)
        return;
#endif
        Program p("one\ntwo\n");
        p.reader.read(wanted({"one"}));
        check(p.wait([&] { return p.finished == 1; }), "begun");
        p.reader.rest(true);
        p.reader.read({{QStringLiteral("b"), letters(3), QStringLiteral("two")}});
        QTest::qWait(400);
        check(p.finished == 1, "nothing while the pen is down");
        p.reader.rest(false);
        check(p.wait([&] { return p.finished == 2; }), "and then it goes on");
        p.reader.rest(true);
        QElapsedTimer time;
        time.start();
        p.reader.end();
        check(time.elapsed() < 1000, "ended while it is held");
        // Started while the pen is down
        p.write("one\n");
        p.reader.read(wanted({"one"}));
        QTest::qWait(400);
        check(p.finished == 2, "still nothing");
        p.reader.rest(false);
        check(p.wait([&] { return p.finished == 3; }), "now");
    }

    // ----- All of it, with the small engine -----

    static void page()
    {
        InkPieces::Container container;
        QVector<VectorStroke> ink;
        for (int l = 0; l < 3; ++l) {
            for (const auto& letter : letters(6)) {
                VectorStroke stroke;
                stroke.id = QStringLiteral("s%1").arg(ink.size());
                stroke.baseThickness = 2;
                for (const auto& p : letter) {
                    StrokePoint point;
                    point.pos = {100 + p.x, 100 + p.y + l * 70};
                    point.pressure = 0.5;
                    point.timestamp = 1000 + ink.size() * 300;
                    stroke.points.append(point);
                }
                stroke.updateBoundingBox();
                ink.append(stroke);
            }
        }
        container.layers = {ink};
        container.ink = QStringLiteral("now");
        InkReader reader;
        reader.initEngine();
        const auto read = [&](bool thorough, const QSet<QString>& only = {}) {
            InkReader::Job job;
            job.page = QStringLiteral("p");
            job.thorough = thorough;
            job.only = only;
            job.containers[{0, 0}] = [&container] { return container; };
            InkReader::Result result = reader.readNow(job);
            if (!result.read.isEmpty()) {
                container.text = result.read.first().text;
            }
            return result;
        };
        const auto saved = [&] { container.text = InkText::fromJson(QJsonDocument::fromJson(container.text.toData()).object()); };
        check(read(false).wanted.isEmpty() && container.text.lines.size() == 3, QStringLiteral("read, %1 lines").arg(container.text.lines.size()));
        check(read(true, {QStringLiteral("s7")}).wanted.size() == 1, "only what was chosen");
        InkReader::Result result = read(true);
        if (!check(result.wanted.size() == 3 && result.read.isEmpty(), "all three are wanted")) {
            return;
        }
        reader.learn({{result.wanted[0].ink, QStringLiteral("$x=1$ wwww"), QByteArray(10, '9')}, {result.wanted[1].ink, {}, {}}});
        result = read(true);
        check(result.wanted.size() == 1 && container.text.lines[0].text() == QLatin1String("$x=1$ wwww"), QStringLiteral("one is left: ") + container.text.lines[0].text());
        check(container.text.lines[0].thorough.size() == 1 && container.text.lines[1].thorough.size() == 1, "kept");
        saved();
        reader.forget();
        const QByteArray before = container.text.toData();
        result = read(true);
        check(result.wanted.size() == 1 && container.text.lines[0].text() == QLatin1String("$x=1$ wwww"), "after saving and opening as well");
        check(container.text.toData() == before, QStringLiteral("nothing is different:\n%1\n%2").arg(QString::fromUtf8(before), QString::fromUtf8(container.text.toData())));
        // Another stroke: only that line is asked for anew
        ink[0].id = QStringLiteral("new");
        container.layers = {ink};
        check(read(true).wanted.size() == 2 && !container.text.lines[0].text().contains(QLatin1Char('$')), "ink that was changed is another ink");
    }
};
