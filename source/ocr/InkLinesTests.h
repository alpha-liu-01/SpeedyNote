#pragma once

// ============================================================================
// InkLinesTests - Which strokes are one line of writing?
// ============================================================================
// Run with:  speedynote --test-ink-lines   (debug builds)
//
// Whether the lines are right is tested with the pages of tests/ocr/pages. The rest is
// about what has to hold for any ink: no stroke is lost or in two lines, the order in
// which strokes are added changes nothing, step by step gives the same as from the
// beginning, and every processor calculates the same bits.
// ============================================================================

#include "InkLineFinder.h"
#include "OcrBench.h"
#include "OcrWorker.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QRandomGenerator>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace InkLinesTests {

inline bool check(bool ok, const char* what)
{
    if (!ok)
        qDebug() << "  FAIL:" << what;
    return ok;
}

struct Stroke {
    std::vector<InkLines::Point> points;
    double order = 0;
};

/// Something like writing, out of whole numbers only, so that it is the same everywhere
inline std::vector<Stroke> scribbles(int count, quint32 seed, double size = 1)
{
    QRandomGenerator random(seed);
    std::vector<Stroke> all;
    double x = 0, y = 0;
    for (int i = 0; i < count; ++i) {
        Stroke s;
        double px = x + random.bounded(6), py = y + random.bounded(10);
        for (int k = 0, n = 2 + random.bounded(9); k < n; ++k) {
            s.points.push_back({px * size, py * size});
            px += random.bounded(9) - 3;
            py += random.bounded(13) - 6;
        }
        s.order = i;
        all.push_back(s);
        x += 8 + random.bounded(9);
        if (x > 500 + random.bounded(200)) {
            x = random.bounded(40);
            y += 24 + random.bounded(20);
        }
    }
    return all;
}

using Lines = std::vector<std::pair<int, std::vector<std::vector<int>>>>;  // kind, its words, or its strokes
/// What was found, in the caller's numbers
inline Lines plain(InkLines& ink, const std::map<int, int>& name)
{
    Lines result;
    for (const InkLines::Line& line : ink.lines()) {
        std::vector<std::vector<int>> parts;
        const auto named = [&](const std::vector<int>& strokes) {
            std::vector<int> out;
            for (const int i : strokes)
                out.push_back(name.at(i));
            return out;
        };
        parts.push_back(named(line.strokes));
        for (const auto& word : line.words)
            parts.push_back(named(word.strokes));
        result.push_back({int(line.kind), parts});
    }
    return result;
}
inline Lines fromScratch(const std::map<int, Stroke>& strokes, bool backwards = false)
{
    InkLines ink(InkLineFinder::model());
    std::map<int, int> name;
    if (backwards) {
        for (auto it = strokes.rbegin(); it != strokes.rend(); ++it)
            name[ink.add(it->second.points.data(), it->second.points.size(), it->second.order)] = it->first;
    } else {
        for (const auto& s : strokes)
            name[ink.add(s.second.points.data(), s.second.points.size(), s.second.order)] = s.first;
    }
    return plain(ink, name);
}
/// Every stroke in exactly one line, and words hold exactly the strokes of their line
inline bool complete(const Lines& lines, size_t strokes)
{
    std::set<int> seen;
    size_t count = 0;
    for (const auto& line : lines) {
        count += line.second[0].size();
        seen.insert(line.second[0].begin(), line.second[0].end());
        if (line.first == InkLines::Writing || line.first == InkLines::Math) {
            std::vector<int> words, all = line.second[0];
            for (size_t w = 1; w < line.second.size(); ++w)
                words.insert(words.end(), line.second[w].begin(), line.second[w].end());
            std::sort(words.begin(), words.end());
            std::sort(all.begin(), all.end());
            if (words != all)
                return false;
        }
    }
    return count == strokes && seen.size() == strokes;
}

inline bool testModel()
{
    qDebug() << "=== Test: The network in the program ===";
    QFile file(QStringLiteral(":/ocr/inklines.bin"));
    bool ok = check(file.open(QIODevice::ReadOnly), "it isn't in the program");
    QByteArray data = file.readAll();
    ok &= check(InkLines::Model::read(data.constData(), size_t(data.size())) != nullptr, "it can't be read");
    ok &= check(!InkLines::Model::read(data.constData(), size_t(data.size()) - 2), "one that is too short was taken");
    ok &= check(!InkLines::Model::read(nullptr, 0), "nothing was taken for a network");
    QByteArray other = data;
    other[3] = 'x';
    ok &= check(!InkLines::Model::read(other.constData(), size_t(other.size())), "another file was taken for it");
    other = data;
    other[101] = char(0x7f);  // not a number
    other[100] = char(0xff);
    ok &= check(!InkLines::Model::read(other.constData(), size_t(other.size())), "a broken weight was taken");
    InkLines without(nullptr);
    const InkLines::Point p[2] = {{0, 0}, {5, 5}};
    without.add(p, 2, 0);
    ok &= check(without.lines().empty(), "lines without a network");
    qDebug() << (ok ? "PASS" : "FAIL") << "- the network in the program";
    return ok;
}

inline bool testPages()
{
    qDebug() << "=== Test: Lines of the small pages ===";
    bool ok = true;
#ifdef SPEEDYNOTE_SOURCE_DIR
    const QDir folder(QString::fromUtf8(SPEEDYNOTE_SOURCE_DIR "/tests/ocr/pages"));
    for (const QString& file : folder.entryList({QStringLiteral("*.json")}, QDir::Files)) {
        OcrBench::Page page;
        if (!check(OcrBench::loadPage(folder.filePath(file), page), "a page can't be read")) {
            ok = false;
            continue;
        }
        InkLineFinder finder;
        QVector<QSet<QString>> found;
        for (const StrokeLineGroup& group : finder.linesOf(page.strokes)) {
            QSet<QString> ids;
            for (const int i : group.strokeIndices)
                ids.insert(page.strokes[i].id);
            found.append(ids);
        }
        int right = 0;
        for (const OcrBench::Line& line : std::as_const(page.lines))
            right += found.contains(line.strokes);
        if (right != page.lines.size() || found.size() != page.lines.size()) {
            qDebug() << "  FAIL:" << file << right << "of" << page.lines.size() << "lines are right," << found.size() << "found";
            ok = false;
        }
    }
#endif
    qDebug() << (ok ? "PASS" : "FAIL") << "- lines of the small pages";
    return ok;
}

inline bool testOddInk()
{
    qDebug() << "=== Test: Odd ink ===";
    bool ok = true;
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    {
        InkLines ink(InkLineFinder::model());
        const InkLines::Point bad[3] = {{nan, 0}, {inf, 1}, {0, -1e300}};
        ok &= check(ink.add(bad, 3, 0) == -1 && ink.add(nullptr, 0, 0) == -1, "a stroke without a usable point");
        ok &= check(ink.lines().empty(), "lines without strokes");
        ink.remove(-1);
        ink.remove(7);
        const InkLines::Point some[3] = {{nan, 0}, {3, 4}, {inf, 1}};
        const int i = ink.add(some, 3, nan);
        ok &= check(i >= 0 && ink.lines().size() == 1, "one usable point is enough");
        ink.remove(i);
        ink.remove(i);
        ok &= check(ink.lines().empty() && ink.size() == 0, "taken away twice");
    }
    QRandomGenerator random(42);
    for (int round = 0; round < 1500 && ok; ++round) {
        std::map<int, Stroke> strokes;
        const int n = 1 + random.bounded(round % 50 ? 24 : 300);
        const int sort = random.bounded(8);
        for (int i = 0; i < n; ++i) {
            Stroke s;
            const double wide = std::pow(10.0, random.bounded(10) - 3);
            double x = (random.generateDouble() - .5) * (sort == 0 ? 1e9 : sort == 1 ? 0 : 400), y = (random.generateDouble() - .5) * (sort == 0 ? 1e9 : sort == 1 ? 0 : 300);
            for (int k = 0, m = 1 + random.bounded(sort == 2 ? 1 : 12); k < m; ++k) {
                s.points.push_back({x, y});
                const double step = sort == 3 ? wide : sort == 4 ? 0 : 8;
                x += (random.generateDouble() - .5) * step;
                y += (random.generateDouble() - .5) * step;
            }
            s.order = sort == 5 ? 0 : sort == 6 ? random.generateDouble() * 1e300 : sort == 7 ? -i : i;
            strokes[i] = s;
        }
        if (n > 3 && random.bounded(3) == 0)
            strokes[1] = strokes[2];  // the same twice
        const Lines lines = fromScratch(strokes);
        ok &= check(complete(lines, size_t(n)), "a stroke is lost, or in two lines or words");
        ok &= check(fromScratch(strokes, true).size() == lines.size(), "another order of adding gives other lines");
    }
    qDebug() << (ok ? "PASS" : "FAIL") << "- odd ink";
    return ok;
}

inline bool testStepByStep()
{
    qDebug() << "=== Test: Step by step gives the same as from the beginning ===";
    bool ok = true;
    for (quint32 seed = 1; seed <= 6 && ok; ++seed) {
        QRandomGenerator random(seed);
        const std::vector<Stroke> ink = scribbles(260, seed);
        std::map<int, Stroke> there;
        std::map<int, int> name, number;
        InkLines lines(InkLineFinder::model());
        size_t next = 0;
        int id = 0;
        const auto add = [&](Stroke s) {
            const int i = lines.add(s.points.data(), s.points.size(), s.order);
            there[id] = s;
            name[i] = id;
            number[id++] = i;
        };
        const auto drop = [&](int which) {
            lines.remove(number.at(which));
            name.erase(number.at(which));
            there.erase(which);
            number.erase(which);
        };
        for (int step = 0; step < 90 && ok; ++step) {
            const int what = random.bounded(10);
            if (what < 6 || there.size() < 8) {
                for (int k = 0, n = random.bounded(4) ? 1 + random.bounded(3) : 30; k < n && next < ink.size(); ++k)
                    add(ink[next++]);
            } else if (what < 9) {  // erased: some here and there, or some beside each other
                int from = random.bounded(int(there.size()));
                const int n = random.bounded(5);
                for (int k = 0; k <= n && there.size() > 1; ++k) {
                    auto it = there.begin();
                    std::advance(it, std::min(int(there.size()) - 1, from));
                    drop(it->first);
                }
            } else {  // moved, or written between others
                auto it = there.begin();
                std::advance(it, random.bounded(int(there.size())));
                Stroke s = it->second;
                drop(it->first);
                for (auto& p : s.points)
                    p.x += 30, p.y += 12;
                s.order += random.bounded(3) - 1 + 0.5;
                add(s);
            }
            const Lines now = plain(lines, name);
            ok &= check(complete(now, there.size()), "a stroke is lost, or in two lines or words");
            ok &= check(now == fromScratch(there), "not the same as from the beginning");
            ok &= check(now == fromScratch(there, true), "the order of adding matters");
            if (!ok)
                qDebug() << "  seed" << seed << "step" << step << "what" << what;
        }
    }
    qDebug() << (ok ? "PASS" : "FAIL") << "- step by step";
    return ok;
}

/// As a stroke of the app
inline VectorStroke stroke(const Stroke& from, int i)
{
    VectorStroke s;
    s.id = QString::number(i);
    s.baseThickness = 2;
    s.color = Qt::black;
    for (const auto& p : from.points) {
        StrokePoint q;
        q.pos = QPointF(p.x, p.y);
        q.pressure = 0.5;
        s.points.append(q);
    }
    s.updateBoundingBox();
    return s;
}

inline bool testFinder()
{
    qDebug() << "=== Test: Strokes of a page ===";
    bool ok = true;
    const std::vector<Stroke> ink = scribbles(900, 9);
    QVector<VectorStroke> all;
    for (size_t i = 0; i < ink.size(); ++i)
        all.append(stroke(ink[i], int(i)));
    const auto same = [&](InkLineFinder& finder, const QVector<VectorStroke>& strokes) {
        InkLineFinder fresh;
        const auto a = finder.linesOf(strokes), b = fresh.linesOf(strokes);
        bool equal = a.size() == b.size();
        for (qsizetype i = 0; equal && i < a.size(); ++i)
            equal = a[i].strokeIndices == b[i].strokeIndices && a[i].boundingRect == b[i].boundingRect;
        return equal;
    };
    InkLineFinder finder;
    ok &= check(same(finder, all.mid(0, 800)), "the first strokes");
    ok &= check(same(finder, all.mid(0, 801)) && finder.lines().lastWork() < 500, "one more, and only looked around it");
    QVector<VectorStroke> now = all.mid(0, 151);
    now.remove(40, 6);
    ok &= check(same(finder, now), "some erased");
    now.insert(40, all[180]);
    ok &= check(same(finder, now), "one put between others, as undo does it");
    for (auto& p : now[20].points)
        p.pos += QPointF(0, 50);
    now[20].updateBoundingBox();
    ok &= check(same(finder, now), "one moved, with the same id");
    std::reverse(now.begin(), now.end());
    ok &= check(same(finder, now), "another order");
    for (int i = 0; i < 60; ++i) {  // always at the same place
        now.insert(10, all[181]);
        now[10].id = QStringLiteral("x%1").arg(i);
        finder.linesOf(now);
    }
    ok &= check(same(finder, now), "many between two others");

    // A marker over the writing has nothing to do with lines; writing with a marker has
    VectorStroke marker = all[3];
    marker.id = QStringLiteral("m");
    marker.color = QColor(255, 230, 0, 128);
    QVector<VectorStroke> marked = all.mid(0, 30);
    marked.append(marker);
    ok &= check(InkLineFinder::markersIn(marked).count(true) == 1, "a marker");
    for (auto& s : marked)
        s.color.setAlpha(128);
    ok &= check(InkLineFinder::markersIn(marked).count(true) == 0, "writing with a marker");
    ok &= check(finder.linesOf({}).isEmpty(), "nothing");
    qDebug() << (ok ? "PASS" : "FAIL") << "- strokes of a page";
    return ok;
}

/// Reads nothing, only counts how often it is asked
class CountingEngine : public OcrEngine {
public:
    explicit CountingEngine(int* asked) : m_asked(asked) {}
    QString engineId() const override { return QStringLiteral("count"); }
    bool isAvailable() const override { return true; }
    QStringList availableLanguages() const override { return {QStringLiteral("a"), QStringLiteral("b")}; }
    void setLanguage(const QString& name) override { m_language = name; }
    QString language() const override { return m_language; }
    void addStrokes(const QVector<VectorStroke>& strokes) override { m_strokes += strokes; }
    void removeStrokes(const QVector<QString>&) override {}
    void clearStrokes() override { m_strokes.clear(); }
    QVector<Result> analyze() override
    {
        ++*m_asked;
        Result result;
        result.text = QString::number(m_strokes.size());
        for (const VectorStroke& s : std::as_const(m_strokes)) {
            result.sourceStrokeIds.append(s.id);
            result.boundingRect = result.boundingRect.united(s.boundingBox);
        }
        return {result};
    }

private:
    int* m_asked;
    QString m_language = QStringLiteral("a");
    QVector<VectorStroke> m_strokes;
};

inline bool testWorker()
{
    qDebug() << "=== Test: Only changed lines are read again ===";
    bool ok = true;
    const QByteArray before = qgetenv("SPEEDYNOTE_INK_LINES");
    qputenv("SPEEDYNOTE_INK_LINES", "1");
    const std::vector<Stroke> ink = scribbles(500, 12);
    QVector<VectorStroke> page;
    for (size_t i = 0; i < 480; ++i)
        page.append(stroke(ink[i], int(i)));
    int asked = 0;
    OcrWorker worker;
    worker.setEngine(std::make_unique<CountingEngine>(&asked));
    QVector<OcrTextBlock> blocks;
    QObject::connect(&worker, &OcrWorker::resultsReady, &worker, [&](const QString&, const QVector<OcrTextBlock>& all) { blocks = all; });
    const auto asks = [&](const auto& run) {
        asked = 0;
        blocks.clear();
        run();
        return asked;
    };
    const auto read = [&] { worker.processPageIncremental(QStringLiteral("p"), page, {}); };
    InkLineFinder finder;
    const int lines = int(finder.linesOf(page).size());
    ok &= check(asks(read) == lines && blocks.size() == lines && lines > 8, "each line once");
    QSet<QString> seen;
    int strokes = 0;
    for (const auto& block : std::as_const(blocks)) {
        strokes += int(block.sourceStrokeIds.size());
        for (const QString& id : block.sourceStrokeIds)
            seen.insert(id);
    }
    ok &= check(seen.size() == strokes, "a stroke is in two lines");
    ok &= check(asks(read) == 0 && blocks.size() == lines, "nothing changed, nothing to read");
    page.append(stroke(ink[480], 480));
    const int one = asks(read);
    ok &= check(one >= 1 && one <= 3, "one more stroke: only its line, or one next to it");
    ok &= check(asks([&] { worker.processPage(QStringLiteral("p"), page, {QStringLiteral("7")}); }) <= 3, "one left out");
    const int now = int(finder.linesOf(page).size());
    ok &= check(asks([&] { worker.setLanguage(QStringLiteral("b")); read(); }) == now, "another language: everything again");
    ok &= check(asks([&] { worker.processBatch({QStringLiteral("p"), QStringLiteral("q")}, {page, page.mid(0, 50)}, {{}, {}}); }) > 0, "several pages");
    if (before.isNull())
        qunsetenv("SPEEDYNOTE_INK_LINES");
    else
        qputenv("SPEEDYNOTE_INK_LINES", before);
    qDebug() << (ok ? "PASS" : "FAIL") << "- only changed lines";
    return ok;
}

/// Changes only if the network is trained again. tools/inklines/README.md says how to get it
constexpr quint64 Fingerprint = 0x975981e52776b554ull;

inline bool testSameBits()
{
    qDebug() << "=== Test: The same bits on every processor ===";
    InkLines ink(InkLineFinder::model());
    for (const Stroke& s : scribbles(400, 77, 1.25))
        ink.add(s.points.data(), s.points.size(), s.order);
    ink.lines();
    const quint64 is = ink.fingerprint();
    const bool ok = is == Fingerprint;
    if (!ok)
        qDebug().noquote() << QStringLiteral("  FAIL: 0x%1ull instead of 0x%2ull").arg(is, 16, 16, QLatin1Char('0')).arg(Fingerprint, 16, 16, QLatin1Char('0'));
    qDebug() << (ok ? "PASS" : "FAIL") << "- the same bits";
    return ok;
}

inline bool testTime()
{
    qDebug() << "=== Test: Time ===";
    const std::vector<Stroke> ink = scribbles(5000, 3);
    InkLines lines(InkLineFinder::model());
    for (const Stroke& s : ink)
        lines.add(s.points.data(), s.points.size(), s.order);
    QElapsedTimer timer;
    timer.start();
    lines.lines();
    const double all = double(timer.nsecsElapsed()) / 1e6;
    Stroke more = ink.back();
    for (auto& p : more.points)
        p.x += 14;
    timer.start();
    lines.add(more.points.data(), more.points.size(), 5001);
    lines.lines();
    const double one = double(timer.nsecsElapsed()) / 1e6;
    qDebug().noquote() << QStringLiteral("  5,000 strokes %1 ms, one more %2 ms, %3 looked at again").arg(all, 0, 'f', 1).arg(one, 0, 'f', 2).arg(lines.lastWork());
    // The times are only told: a busy computer is no mistake. What counts is how much it looks at
    const bool ok = check(lines.lastWork() < 1000, "one more stroke on a full page makes it look at too many");
    qDebug() << (ok ? "PASS" : "FAIL") << "- time";
    return ok;
}

inline bool runAllTests()
{
    bool ok = testModel();
    ok &= testPages();
    ok &= testOddInk();
    ok &= testStepByStep();
    ok &= testFinder();
    ok &= testWorker();
    ok &= testSameBits();
    ok &= testTime();
    qDebug() << (ok ? "ALL TESTS PASSED!" : "SOME TESTS FAILED!");
    return ok;
}

} // namespace InkLinesTests
