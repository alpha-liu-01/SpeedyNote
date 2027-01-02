#pragma once

// ============================================================================
// LineReaderTests - Our own engine for handwriting
// ============================================================================
// Run with:  speedynote --test-line-reader   (debug builds)
//
// That the pictures of a line are the same on every processor, that the pages of
// tests/ocr/pages are read, also slanted, and that words have their places. And that odd
// ink does no harm. That words are found in what the network says, and broken lists refused.
// How well it reads is measured with --bench-ocr.
// ============================================================================

#include "InkReader.h"
#include "LineReader.h"
#include "LineWords.h"
#include "OcrBench.h"
#include "engines/LineOcrEngine.h"
#include "../core/Page.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QRandomGenerator>

#include <cmath>
#include <limits>

namespace LineReaderTests {

using Line = std::vector<LinePicture::Stroke>;

inline bool check(bool ok, const char* what)
{
    if (!ok) {
        qDebug() << "  FAIL:" << what;
    }
    return ok;
}

/// Something like writing, out of whole numbers only, so that it is the same everywhere
inline Line scribble(quint32 seed, int strokes, double tails = 1)
{
    QRandomGenerator random(seed);
    Line line;
    double x = 0;
    for (int i = 0; i < strokes; ++i) {
        LinePicture::Stroke stroke;
        for (int k = 0, n = 3 + random.bounded(12); k < n; ++k) {
            const bool isTail = random.bounded(7) == 0;
            stroke.push_back({x, (random.bounded(20) - 10) * (isTail ? 1 + 2 * tails : 1)});
            x += random.bounded(7) - 2;
        }
        line.push_back(stroke);
        x += 2 + random.bounded(12);
    }
    return line;
}

inline quint64 fingerprint(const std::vector<LinePicture>& pictures)
{
    quint64 hash = 0xcbf29ce484222325ULL;
    for (const LinePicture& picture : pictures) {
        for (const float ink : picture.ink) {
            hash = (hash ^ quint64(ink * 255 + 0.5f)) * 0x100000001b3ULL;
        }
    }
    return hash;
}

inline bool testPictures()
{
    qDebug() << "=== Test: The same picture everywhere ===";
    bool ok = true;
    quint64 all = 0;
    for (quint32 seed = 1; seed <= 20; ++seed) {
        for (const double reach : {LinePicture::kReach, LinePicture::kCloser}) {
            all = all * 31 + fingerprint(LinePicture::of(scribble(seed, 10 + int(seed) * 3, seed % 4), reach));
        }
    }
    qDebug().noquote() << "  fingerprint" << QString::number(all, 16);
    ok &= check(all == 0xce5d3ed6caf0bf84ULL, "another picture than on other processors");

    // Long tails don't make the letters smaller, and a long line comes in parts with all strokes
    const Line plain = scribble(5, 30, 0);
    Line tails = plain;
    tails.push_back({{40, 0}, {40, -200}});
    const auto of = [](const Line& line) { return LinePicture::of(line).front().scale; };
    ok &= check(of(tails) > 0.6 * of(plain), "a tail makes all smaller");
    size_t strokes = 0;
    const Line lengthy = scribble(6, 600);
    const std::vector<LinePicture> parts = LinePicture::of(lengthy);
    for (const LinePicture& part : parts) {
        strokes += part.strokes.size();
        ok &= check(part.width <= 2000, "a part is too wide");
    }
    ok &= check(parts.size() > 1 && strokes == lengthy.size(), "in parts, and nothing is lost");
    qDebug() << (ok ? "PASS" : "FAIL") << "- pictures";
    return ok;
}

inline bool testOddInk()
{
    qDebug() << "=== Test: Odd ink ===";
    bool ok = true;
    LineReader reader;
    ok &= check(!reader.isLoaded(), "loaded only when something is read");
    ok &= check(reader.read({}).isEmpty() && reader.read({{}, {}}).isEmpty() && !reader.failed(), "nothing");
    const Line odd[] = {
        {{{5, 5}}},                                     // a point
        {{{5, 5}, {5, 5}, {5, 5}}},
        {{{0, 0}, {100, 0}}},                           // a dash
        {{{0, 0}, {0, 100}}},
        {{{0, 0}, {1e6, 3}}, {{5e5, -4}, {5e5, 9}}},    // very long
        {{{1e9, 1e9}, {1e9 + 50, 1e9 + 40}}},           // far away
        {{{0, 0}, {1e-7, 1e-7}}, {{2e-7, 0}, {3e-7, 1e-7}}},
        scribble(3, 400),
    };
    for (const Line& line : odd) {
        for (const LinePicture& picture : LinePicture::of(line)) {
            ok &= check(picture.width >= 16 && picture.width <= 4096 && picture.ink.size() == size_t(picture.width) * LinePicture::kHeight, "the size of a picture");
            ok &= check(std::all_of(picture.ink.begin(), picture.ink.end(), [](float ink) { return ink >= 0 && ink <= 1; }), "ink between 0 and 1");
        }
        double least = -std::numeric_limits<double>::max();
        const QVector<LineReader::Word> words = reader.read(line);
        ok &= check(!reader.failed(), "it fails");
        for (const LineReader::Word& word : words) {
            ok &= check(!word.text.isEmpty() && word.sure >= 0 && word.sure <= 1 && !word.others.contains(word.text), "a word");
            for (const LineReader::Character& character : word.characters) {
                ok &= check(character.from <= character.to && character.from >= least - 1e-6 * std::abs(least), "from left to right");
                least = character.from;
            }
        }
    }
    qDebug() << (ok ? "PASS" : "FAIL") << "- odd ink";
    return ok;
}

inline QString textOf(const QVector<LineReader::Word>& words)
{
    QString text;
    for (const LineReader::Word& word : words) {
        text += (word.apart ? QStringLiteral(" ") : QString()) + word.text;
    }
    return text;
}

inline Line lineOf(const OcrBench::Page& page, int n)
{
    Line line;
    for (const VectorStroke& stroke : page.strokes) {
        if (page.lineOf.value(stroke.id, -1) == n) {
            LinePicture::Stroke points;
            for (const StrokePoint& point : stroke.points) {
                points.push_back({point.pos.x(), point.pos.y()});
            }
            line.push_back(points);
        }
    }
    return line;
}

inline bool testReading()
{
    qDebug() << "=== Test: Reading ===";
    bool ok = true;
    LineReader reader;
    const QString folder = QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/ocr/pages/");
    int umlauts = 0, found = 0;
    for (const char* name : {"en-usual", "de-usual", "zh-neat"}) {
        OcrBench::Page page;
        if (!check(OcrBench::loadPage(folder + QLatin1String(name) + QStringLiteral(".json"), page), "the page is there")) {
            return false;
        }
        int wrong = 0, letters = 0;
        QElapsedTimer timer;
        timer.start();
        for (int n = 0; n < page.lines.size(); ++n) {
            const Line line = lineOf(page, n);
            const QString text = textOf(reader.read(line));
            const QString want = OcrBench::plain(page.lines[n].text, false);
            wrong += OcrBench::distance(OcrBench::plain(text, false), want);
            letters += int(want.size());
            for (const QChar sign : QStringLiteral("äöüÄÖÜ")) {
                umlauts += int(page.lines[n].text.count(sign));
                found += std::min(int(page.lines[n].text.count(sign)), int(text.count(sign)));
            }
            if (n == 0) {
                // Its memory can be taken away at any time
                reader.unload();
                ok &= check(!reader.isLoaded() && textOf(reader.read(line)) == text, "the same after a rest");
                // It asks before each picture, and can be stopped there
                int asked = 0, upTo = 1000;
                reader.setPause([&] { return ++asked <= upTo; });
                ok &= check(textOf(reader.read(line)) == text && asked >= 1, "the same with pauses");
                upTo = std::exchange(asked, 0) - 1;
                ok &= check(reader.read(line).isEmpty() && asked == upTo + 1 && !reader.failed(), "stopped halfway");
                reader.setPause({});
                ok &= check(textOf(reader.read(line)) == text, "and again");
            }
        }
        qDebug() << "  " << name << wrong << "of" << letters << "wrong," << timer.elapsed() / std::max<qsizetype>(1, page.lines.size()) << "ms a line";
        ok &= check(wrong * 100 <= letters * 4, "too much is wrong");
    }
    qDebug() << "   umlauts" << found << "of" << umlauts;
    ok &= check(umlauts > 3 && found * 10 >= umlauts * 7, "dots get lost");
    qDebug() << (ok ? "PASS" : "FAIL") << "- reading";
    return ok;
}

/// As the app does it: the lines are found, turned, read, and each word has its ink
inline bool testWithInkReader()
{
    qDebug() << "=== Test: A page, level and slanted ===";
    bool ok = true;
    OcrBench::Page source;
    if (!check(OcrBench::loadPage(QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/ocr/pages/en-usual.json"), source), "the page is there")) {
        return false;
    }
    InkReader reader;
    reader.setEngine(std::make_unique<LineOcrEngine>());
    for (const double angle : {0.0, 0.17, -0.12}) {
        Page page;
        for (VectorStroke stroke : source.strokes) {
            for (StrokePoint& point : stroke.points) {
                point.pos = {point.pos.x() * std::cos(angle) - point.pos.y() * std::sin(angle), point.pos.x() * std::sin(angle) + point.pos.y() * std::cos(angle)};
            }
            stroke.updateBoundingBox();
            page.activeLayer()->addStroke(stroke);
        }
        InkReader::Job job;
        job.page = page.uuid;
        job.containers[{0, 0}] = [&] { return InkPieces::Container::of(page); };
        const InkReader::Result result = reader.readNow(job);
        if (!check(result.failure.isEmpty() && result.read.size() == 1, "it is read")) {
            return false;
        }
        int wrong = 0, letters = 0, misplaced = 0, words = 0;
        QHash<QString, const VectorStroke*> byId;
        for (const VectorStroke& stroke : page.activeLayer()->strokes()) {
            byId.insert(stroke.id, &stroke);
        }
        for (const InkLine& line : result.read.first().text.lines) {
            QMap<int, int> votes;
            for (const QString& id : line.strokes) {
                ++votes[source.lineOf.value(id, -1)];
            }
            const int n = std::max_element(votes.begin(), votes.end()).key();
            const QString want = OcrBench::plain(source.lines.value(n).text, false);
            wrong += OcrBench::distance(OcrBench::plain(line.text(), false), want);
            letters += int(want.size());
            for (const InkWord& word : line.words) {
                // In the middle of a word there is ink
                ++words;
                bool inked = false;
                for (const QString& id : line.strokes) {
                    for (const StrokePoint& point : byId.value(id)->points) {
                        const QPointF place = line.place(point.pos);
                        inked = inked || (place.x() >= word.from - 1 && place.x() <= word.to + 1);
                    }
                }
                misplaced += !inked || word.to <= word.from;
                ok &= check(word.sure > 0 && word.sure <= 1 && (word.cuts.isEmpty() || word.cuts.size() == word.text.size() + 1), "a word");
            }
        }
        qDebug() << "   turned by" << angle << ":" << wrong << "of" << letters << "wrong," << words << "words";
        ok &= check(letters > 100 && wrong * 100 <= letters * 5, "too much is wrong");
        ok &= check(words > 20 && misplaced == 0, "words without ink");
    }
    qDebug() << (ok ? "PASS" : "FAIL") << "- with InkReader";
    return ok;
}

/// Columns as the network gives them: each sign with others that it may be, and nothing between
inline std::vector<std::vector<LineWords::Choice>> columnsOf(const QStringList& signs, const QVector<QVector<QPair<QString, float>>>& said)
{
    std::vector<std::vector<LineWords::Choice>> columns;
    for (const auto& one : said) {
        std::vector<LineWords::Choice> choices;
        float rest = 1;
        for (const auto& [sign, sure] : one) {
            choices.push_back({int(signs.indexOf(sign)), sure});
            rest -= sure;
        }
        if (rest > 0.0001f) {
            choices.push_back({0, rest});
        }
        columns.push_back(choices);
        if (std::any_of(one.cbegin(), one.cend(), [](const auto& own) { return own.first == QLatin1String(" ") && own.second < 0.9f; })) {
            columns.push_back(choices);  // what may be a space goes over two
        }
        columns.push_back({{0, 1.f}});
    }
    return columns;
}

inline bool testWords()
{
    qDebug() << "=== Test: Words ===";
    bool ok = true;
    QStringList signs{QString()};
    for (const QChar sign : QStringLiteral("abcdefghijklmnopqrstuvwxyzäöüßćABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 .,'中文鸡鸣蛋呈星期二はİ")) {
        signs.append(sign);
    }
    const LineWords words(signs);
    // Each letter of `text` is sure, but for those in `others`, which come right after it in brackets: a(o0.3)
    double sure = 1;
    const auto read = [&](const QString& text) {
        sure = 1;
        QVector<QVector<QPair<QString, float>>> said;
        for (qsizetype i = 0; i < text.size(); ++i) {
            QVector<QPair<QString, float>> column{{QString(text[i]), 0.999f}};
            if (i + 1 < text.size() && text[i + 1] == QLatin1Char('(')) {
                const qsizetype end = text.indexOf(QLatin1Char(')'), i);
                const float sure = text.mid(i + 3, end - i - 3).toFloat();
                column[0].second = 1 - sure;
                column.append({QString(text[i + 2]), sure});
                i = end;
            }
            said.append(column);
        }
        const auto columns = columnsOf(signs, said);
        LineWords::Part part{&columns, {}};
        for (size_t t = 0; t < columns.size(); ++t) {
            const LineWords::Choice best = *std::max_element(columns[t].begin(), columns[t].end(), [](const auto& a, const auto& b) { return a.sure < b.sure; });
            if (best.sign != 0 && !part.signs.empty() && part.signs.back().last + 1 == int(t) && part.signs.back().text == signs[best.sign]) {
                part.signs.back().last = int(t);
            } else if (best.sign != 0) {
                part.signs.push_back({signs[best.sign], int(t), int(t), double(best.sure)});
            }
        }
        QString out;
        int at = 0;
        for (const LineWords::Word& word : words.of({part})) {
            const auto add = [&](const std::vector<LineWords::Sign>& from, int first, int end) {
                for (int i = first; i < end; ++i) {
                    out += from[size_t(i)].text;
                }
            };
            add(part.signs, at, word.from);
            word.isNew ? add(word.signs, 0, int(word.signs.size())) : add(part.signs, word.from, word.to);
            at = word.to;
            int last = -1;
            for (const LineWords::Sign& sign : word.signs) {
                ok &= check(sign.first >= last && sign.last >= sign.first && sign.last < int(columns.size()), "where its letters are");
                last = sign.last;
            }
            ok &= check(word.sure >= 0 && word.sure <= 1, "how sure");
            sure = std::min(sure, word.sure);
            ok &= check(QSet<QString>(word.others.cbegin(), word.others.cend()).size() == word.others.size(), "the same twice");
        }
        for (; at < int(part.signs.size()); ++at) {
            out += part.signs[size_t(at)].text;
        }
        return out;
    };
    const QPair<QString, QString> lines[] = {
        {QStringLiteral("the weathen(r0.1) is good"), QStringLiteral("the weather is good")},
        {QStringLiteral("Weathen(r0.1)"), QStringLiteral("Weather")},
        {QStringLiteral("WEATHEN(R0.1)"), QStringLiteral("WEATHER")},
        {QStringLiteral("wir müssen abt(z0.05)iehen"), QStringLiteral("wir müssen abziehen")},
        {QStringLiteral("I asked Xanrubel again"), QStringLiteral("I asked Xanrubel again")},   // a name
        {QStringLiteral("today we .( 0.3)mustgo"), QStringLiteral("today we .mustgo")},          // nothing says that there is a space
        {QStringLiteral("we mustx( 0.4)go home"), QStringLiteral("we must go home")},
        {QStringLiteral("the lan (g0.1)guage"), QStringLiteral("the language")},
        {QStringLiteral("jutrb(o0.02) trzeba oddaćt(h0.01)"), QStringLiteral("jutrb trzeba oddaćt")},  // no list for Polish
        {QStringLiteral("中文 the cah(t0.2) 文"), QStringLiteral("中文 the cat 文")},
        {QStringLiteral("鸣(鸡0.1)蛋"), QStringLiteral("鸡蛋")},
        {QStringLiteral("the 呈(星0.05)期二,"), QStringLiteral("the 星期二,")},
        {QStringLiteral("鸣(鸡0.1)は蛋"), QStringLiteral("鸣は蛋")},    // Japanese
        {QStringLiteral("鸣(鸡0.1) 蛋"), QStringLiteral("鸣 蛋")},      // not side by side
        {QStringLiteral("we go to İ(i0.01)zmir"), QStringLiteral("we go to İzmir")},
        {QStringLiteral("F6 and 12ab"), QStringLiteral("F6 and 12ab")},
        {QString(), QString()},
    };
    for (const auto& [said, want] : lines) {
        const QString got = read(said);
        if (got != want) {
            qDebug().noquote() << "  " << said << "became" << got << "instead of" << want;
            ok = false;
        }
    }

    read(QStringLiteral("we mustx( 0.4)go home"));
    ok &= check(sure > 0.6, "sure of two words that were one");

    // ----- A list, and broken ones -----
    QFile file(QStringLiteral(":/ocr/words/de.words"));
    ok &= check(file.open(QIODevice::ReadOnly), "a list");
    const QByteArray bytes = file.readAll();
    const auto make = [](const QByteArray& data) { return WordList::make(reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size())); };
    const std::unique_ptr<WordList> german = make(bytes);
    if (!check(german != nullptr, "it is read")) {
        return false;
    }
    ok &= check(german->usual(u"und") < 0 && german->usual(u"und") > german->usual(u"bundesrat") && german->usual(u"bundesrat") < 0, "usual words");
    ok &= check(german->usual(u"undd") > 0 && german->usual(u"un") > german->usual(u"und") - 30 && german->usual(u"") > 0 && german->usual(u"中") > 0, "no words");
    QRandomGenerator random(5);
    int refused = 0;
    const std::vector<WordList::Column> any(40, WordList::Column{{0, 0.2f}, {u'e', 0.3f}, {u'n', 0.3f}, {u's', 0.2f}});
    for (int i = 0; i < 60; ++i) {
        QByteArray broken = i < 10 ? bytes.left(random.bounded(int(bytes.size()))) : bytes;
        for (int k = 0; i >= 10 && k < 1 + i / 4; ++k) {
            broken[random.bounded(i % 2 ? 2000 : int(broken.size()))] = char(random.bounded(256));
        }
        const std::unique_ptr<WordList> list = make(broken);
        refused += !list;
        if (list) {
            list->find(any);  // a wrong word is no harm, but it must end
            list->usual(u"bundesrat");
        }
    }
    ok &= check(refused >= 30, "broken lists are refused");
    qDebug() << "   " << refused << "of 60 broken lists refused";
    QFile second(QStringLiteral(":/ocr/words/zh.pairs"));
    ok &= check(second.open(QIODevice::ReadOnly), "the pairs");
    const QByteArray good = second.readAll();
    ok &= check(SignPairs::make(reinterpret_cast<const unsigned char*>(good.constData()), size_t(good.size())) != nullptr, "they are read");
    for (int i = 0; i < 40; ++i) {
        QByteArray broken = i < 10 ? good.left(random.bounded(int(good.size()))) : good;
        for (int k = 0; i >= 10 && k < 20; ++k) {
            broken[random.bounded(i % 2 ? 60000 : int(broken.size()))] = char(random.bounded(256));
        }
        if (const std::unique_ptr<SignPairs> pairs = SignPairs::make(reinterpret_cast<const unsigned char*>(broken.constData()), size_t(broken.size()))) {
            for (char16_t sign = 0x4e00; sign < 0x5000; ++sign) {
                ok &= check(pairs->usual(sign, u'一') <= 0, "a share");
            }
        }
    }
    qDebug() << (ok ? "PASS" : "FAIL") << "- words";
    return ok;
}

inline bool runAllTests()
{
    bool ok = testPictures();
    ok = testWords() && ok;
    ok = testOddInk() && ok;
    ok = testReading() && ok;
    ok = testWithInkReader() && ok;
    qDebug() << (ok ? "All tests of the line reader passed" : "Some tests of the line reader FAILED");
    return ok;
}

} // namespace LineReaderTests
