#pragma once

// ============================================================================
// LineReaderTests - Our own engine for handwriting
// ============================================================================
// Run with:  speedynote --test-line-reader   (debug builds)
//
// That the pictures of a line are the same on every processor, that the pages of
// tests/ocr/pages are read, also slanted, and that words have their places. And that odd
// ink does no harm. How well it reads is measured with --bench-ocr.
// ============================================================================

#include "InkReader.h"
#include "LineReader.h"
#include "OcrBench.h"
#include "engines/LineOcrEngine.h"
#include "../core/Page.h"

#include <QDebug>
#include <QElapsedTimer>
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

inline bool runAllTests()
{
    bool ok = testPictures();
    ok = testOddInk() && ok;
    ok = testReading() && ok;
    ok = testWithInkReader() && ok;
    qDebug() << (ok ? "All tests of the line reader passed" : "Some tests of the line reader FAILED");
    return ok;
}

} // namespace LineReaderTests
