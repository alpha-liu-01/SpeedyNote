#pragma once

// ============================================================================
// Tests of ink that knows its text (2.0.0, OCR Phase 2)
// ============================================================================
// What was read has to be the same wherever it is written, and however it came to be:
// reading only what has changed gives what reading everything from the beginning gives.
// And what a person typed is never lost as long as its ink is there.
//
// The engine here makes up words from the shape of the strokes. So the same ink always says
// the same, and other ink something else.
// ============================================================================

#include "InkCorrection.h"
#include "InkOnCanvas.h"
#include "InkReader.h"
#include "InkWords.h"
#include "NotebookText.h"
#include "OldRecognizedText.h"
#include "../core/Document.h"
#include "../core/DocumentSession.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../core/RandomEdits.h"
#include "../pdf/PdfSearchEngine.h"
#include "../strokes/Says.h"
#include "../sync/StrokeMerge.h"
#include "../viewport/TestCanvas.h"
#include "../viewport/tools/StrokeTiles.h"

#include <QClipboard>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>
#include <functional>
#include <map>
#include <random>

class InkTextTests {
    using Tile = InkText::Tile;
    using DocPtr = std::unique_ptr<Document>;

public:
    static bool runAll()
    {
        const struct { const char* name; void (*run)(); } tests[] = {
            {"words of a text", words},
            {"a line", line},
            {"kept beside the page", sidecar},
            {"the same on a page and anywhere on a canvas", anywhere},
            {"10,000 tiles are no more work than 10", manyTiles},
            {"a line that never ends", endless},
            {"typed", typed},
            {"typed on a canvas, over tiles", typedOnCanvas},
            {"typed, then moved, copied, erased", typedAndChanged},
            {"selecting", selecting},
            {"searching", searching},
            {"notebooks of before", oldNotebooks},
            {"a whole notebook", wholeNotebook},
            {"at random, pages", [] { random(false); }},
            {"at random, canvas", [] { random(true); }},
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
        printf("=== Ink that knows its text: %s ===\n", all ? "PASSED" : "FAILED");
        return all;
    }

private:
    static inline bool s_ok = true;

    static bool check(bool ok, const QString& what)
    {
        if (!ok) {
            printf("    FAILED: %s\n", qPrintable(what));
            s_ok = false;
        }
        return ok;
    }

    // ----- Ink, and what it says -----

    /// Letters from the size of each stroke, words from the gaps between them
    struct ShapeEngine final : OcrEngine {
        QVector<VectorStroke> strokes;
        int asked = 0;
        int* count = nullptr;
        QString engineId() const override { return QStringLiteral("shapes"); }
        bool isAvailable() const override { return true; }
        QStringList availableLanguages() const override { return {}; }
        void setLanguage(const QString&) override {}
        QString language() const override { return {}; }
        void addStrokes(const QVector<VectorStroke>& more) override { strokes += more; }
        void removeStrokes(const QVector<QString>&) override {}
        void clearStrokes() override { strokes.clear(); }
        QVector<Result> analyze() override
        {
            if (count) {
                ++*count;
            }
            std::sort(strokes.begin(), strokes.end(), [](const VectorStroke& a, const VectorStroke& b) { return box(a).left() < box(b).left(); });
            Result result;
            double reach = 0;
            for (const VectorStroke& stroke : std::as_const(strokes)) {
                const QRectF own = box(stroke);
                if (!result.text.isEmpty() && own.left() - reach > 14) {
                    result.text += QLatin1Char(' ');
                }
                result.text += QChar('a' + int(std::lround(own.width() * 4) + std::lround(own.height() * 4) * 7) % 26);
                reach = std::max(reach, own.right());
                result.boundingRect |= own;
            }
            return {result};
        }
        /// Only the line itself: bounding boxes are a pen's width larger
        static QRectF box(const VectorStroke& stroke)
        {
            QPolygonF points;
            for (const StrokePoint& point : stroke.points) {
                points.append(point.pos);
            }
            return points.boundingRect();
        }
    };

    /// Something like handwriting, always the same for the same number
    static QVector<VectorStroke> writing(quint64 number, int lines, int words, QPointF at, double slope = 0)
    {
        std::mt19937_64 random(number);
        const auto below = [&](int n) { return int(random() % quint64(n)); };
        QVector<VectorStroke> all;
        qint64 time = qint64(number % 1000) * 100000 + 1000;
        for (int l = 0; l < lines; ++l) {
            double x = 0;
            for (int w = 0; w < words; ++w) {
                for (int s = 0, n = 2 + below(5); s < n; ++s) {
                    VectorStroke stroke;
                    stroke.id = NewId::make();
                    stroke.baseThickness = 2;
                    const double high = 10 + below(10), wide = 5 + below(8);
                    for (int k = 0; k <= 6; ++k) {
                        StrokePoint point;
                        point.pos = at + QPointF(x + wide * k / 6, l * 46 + slope * (x + wide * k / 6) + (k % 2 ? high : below(5)));
                        point.pressure = 0.5;
                        point.timestamp = time += 8;
                        stroke.points.append(point);
                    }
                    stroke.updateBoundingBox();
                    all.append(stroke);
                    x += wide + 2 + below(3);
                    time += 120;
                }
                x += 20 + below(6);
                time += 300;
            }
        }
        return all;
    }

    static VectorStroke moved(VectorStroke stroke, QPointF by)
    {
        for (StrokePoint& point : stroke.points) {
            point.pos += by;
        }
        stroke.updateBoundingBox();
        return stroke;
    }

    /// As if it had been drawn, with a step that can be undone
    static void write(Document& doc, int page, const QVector<VectorStroke>& ink)
    {
        for (const VectorStroke& stroke : ink) {
            UndoAction action;
            action.type = UndoAction::AddStroke;
            if (doc.isEdgeless()) {
                for (const auto& [tile, piece] : StrokeTiles::addToEdgelessTiles(&doc, stroke, 0)) {
                    UndoAction::StrokeSegment segment;
                    segment.tileCoord = tile;
                    segment.stroke = piece;
                    action.segments.append(segment);
                }
            } else {
                Page* in = doc.page(page);
                VectorStroke copy = stroke;
                in->activeLayer()->addStroke(copy);
                doc.markPageDirty(page);
                action.layerIndex = in->activeLayerIndex;
                UndoAction::StrokeSegment segment;
                segment.pageIndex = page;
                segment.stroke = copy;
                action.segments.append(segment);
            }
            DocumentSession::of(&doc)->push(action);
        }
    }

    // ----- Reading -----

    struct Reading {
        InkReader reader;
        int asked = 0;      ///< Lines given to the engine
        int given = 0;      ///< Tiles it got

        Reading()
        {
            auto engine = std::make_unique<ShapeEngine>();
            engine->count = &asked;
            reader.setEngine(std::move(engine));
        }
        static InkReader::Source sourceOf(Document& doc, const Tile& tile, bool anew)
        {
            return [&doc, tile, anew] {
                const Page* page = doc.getTile(tile.first, tile.second);
                InkPieces::Container container = page ? InkPieces::Container::of(*page) : InkPieces::Container();
                if (anew) {
                    container.text = {};
                }
                return container;
            };
        }
        InkReader::Result tiles(Document& doc, const QVector<Tile>& changed, bool anew = false)
        {
            InkReader::Job job;
            job.isCanvas = true;
            job.changed = changed;
            const auto add = [&](std::map<Tile, InkReader::Source>& all, const Tile& tile) {
                if (doc.isTileLoaded(tile) || doc.tileExistsOnDisk(tile)) {
                    all[tile] = sourceOf(doc, tile, anew);
                    ++given;
                }
            };
            for (const Tile& tile : changed) {
                add(job.containers, tile);
            }
            return reader.readNow(job, [&](const QVector<Tile>& wanted) {
                std::map<Tile, InkReader::Source> more;
                for (const Tile& tile : wanted) {
                    add(more, tile);
                }
                return more;
            });
        }
        InkReader::Result page(Document& doc, int index, bool anew = false)
        {
            InkReader::Job job;
            job.page = doc.pageUuidAt(index);
            job.containers[{0, 0}] = [&doc, index, anew] {
                InkPieces::Container container = InkPieces::Container::of(*doc.page(index));
                if (anew) {
                    container.text = {};
                }
                return container;
            };
            return reader.readNow(job);
        }
        /// What was changed, like the app when one has looked at everything
        void update(Document& doc)
        {
            const auto session = DocumentSession::of(&doc);
            if (doc.isEdgeless()) {
                QVector<Tile> changed = session->takeTilesToRead();
                for (const Tile& tile : doc.allKnownTileCoords()) {
                    doc.getTile(tile.first, tile.second);  // loads it
                    if (doc.isInkOutdated(tile) && !changed.contains(tile)) {
                        changed.append(tile);
                    }
                }
                const InkReader::Result result = tiles(doc, changed);
                for (const InkReader::Read& read : result.read) {
                    if (Page* page = doc.getTile(read.tile.first, read.tile.second)) {
                        page->inkText = read.text;
                        doc.saveTileOcr(read.tile);
                    }
                }
                return;
            }
            session->takePagesToRead();
            for (int i = 0; i < doc.pageCount(); ++i) {
                if (!doc.page(i)->inkText.isOutdated(*doc.page(i))) {
                    continue;
                }
                const InkReader::Result result = page(doc, i);
                for (const InkReader::Read& read : result.read) {
                    doc.page(i)->inkText = read.text;
                    doc.savePageOcr(read.page, doc.page(i));
                }
            }
        }
    };

    static QString describe(const InkLine& line, QPointF by)
    {
        QString text = QStringLiteral("%1 | %2,%3 %4 %5..%6").arg(line.text()).arg(line.at.x() + by.x(), 0, 'f', 1).arg(line.at.y() + by.y(), 0, 'f', 1)
                           .arg(line.slope, 0, 'f', 3).arg(line.top, 0, 'f', 1).arg(line.bottom, 0, 'f', 1);
        for (const InkWord& word : line.words) {
            text += QStringLiteral(" [%1 %2%3]").arg(word.from, 0, 'f', 1).arg(word.to, 0, 'f', 1).arg(QLatin1String(word.typed ? " typed" : ""));
        }
        return text;
    }

    /// Each line with its place, in no order
    static QStringList textOf(Document& doc, QPointF by = {})
    {
        QStringList all;
        if (doc.isEdgeless()) {
            for (const Tile& tile : doc.allKnownTileCoords()) {
                if (const Page* page = doc.getTile(tile.first, tile.second)) {
                    for (const InkLine& line : page->inkText.lines) {
                        all += describe(line, by + QPointF(tile.first, tile.second) * 1024);
                    }
                }
            }
        } else {
            for (int i = 0; i < doc.pageCount(); ++i) {
                for (const InkLine& line : doc.page(i)->inkText.lines) {
                    all += QString::number(i) + QStringLiteral(": ") + describe(line, by);
                }
            }
        }
        all.sort();
        return all;
    }

    /// The same, read from the beginning
    static QStringList textFromTheBeginning(Document& doc)
    {
        Reading reading;
        QStringList all;
        if (doc.isEdgeless()) {
            const InkReader::Result result = reading.tiles(doc, doc.allKnownTileCoords(), true);
            for (const InkReader::Read& read : result.read) {
                for (const InkLine& line : read.text.lines) {
                    all += describe(line, QPointF(read.tile.first, read.tile.second) * 1024);
                }
            }
        } else {
            for (int i = 0; i < doc.pageCount(); ++i) {
                for (const InkReader::Read& read : reading.page(doc, i, true).read) {
                    for (const InkLine& line : read.text.lines) {
                        all += QString::number(i) + QStringLiteral(": ") + describe(line, {});
                    }
                }
            }
        }
        all.sort();
        return all;
    }

    /// The same but for a rounded digit
    static bool isClose(const QString& a, const QString& b)
    {
        static const QRegularExpression parts(QStringLiteral("[ ,\\]]|\\.\\."));
        const QStringList left = a.split(parts), right = b.split(parts);
        return left.size() == right.size() && std::equal(left.cbegin(), left.cend(), right.cbegin(), [](const QString& x, const QString& y) {
            bool isNumber = false, areNumbers = false;
            const double p = (x.startsWith(QLatin1Char('[')) ? x.mid(1) : x).toDouble(&isNumber), q = (y.startsWith(QLatin1Char('[')) ? y.mid(1) : y).toDouble(&areNumbers);
            return x == y || (isNumber && areNumbers && std::abs(p - q) < 0.11);
        });
    }

    static bool same(const QStringList& now, const QStringList& wanted, const QString& what)
    {
        if (now == wanted || (now.size() == wanted.size() && std::equal(now.cbegin(), now.cend(), wanted.cbegin(), &isClose))) {
            return true;
        }
        int shown = 0;
        for (const QString& line : now) {
            if (!wanted.contains(line) && shown++ < 4) {
                printf("      it has    %s\n", qPrintable(line));
            }
        }
        shown = 0;
        for (const QString& line : wanted) {
            if (!now.contains(line) && shown++ < 4) {
                printf("      it wants  %s\n", qPrintable(line));
            }
        }
        return check(false, what);
    }

    /// All lines that can be selected
    static QVector<InkOnCanvas::Line> linesOf(Document& doc, int page = 0)
    {
        if (doc.isEdgeless()) {
            return InkOnCanvas::linesOf(doc, doc.allKnownTileCoords());
        }
        QVector<InkOnCanvas::Line> all;
        for (const InkLine& line : doc.page(page)->inkText.linesOn(*doc.page(page))) {
            all.append({line, {}});
        }
        return all;
    }

    static DocPtr notebook(bool canvas)
    {
        return Document::createNew(QStringLiteral("Ink"), canvas ? Document::Mode::Edgeless : Document::Mode::Paged);
    }

    // ----- Small things -----

    static void words()
    {
        check(InkWords::split(QStringLiteral(" two  words ")) == QStringList{QStringLiteral("two"), QStringLiteral("words")}, "words");
        check(InkWords::split(QString::fromUtf8("\u4f60\u597d ok")) == QStringList{QString::fromUtf8("\u4f60"), QString::fromUtf8("\u597d "), QStringLiteral("ok")},
              "single characters, with the space that was typed");
        check(InkWords::split(QString()).isEmpty(), "nothing");
        const auto places = InkWords::guess({QStringLiteral("ab"), QStringLiteral("cd")}, {{0, 20}, {34, 60}}, {0, 60});
        check(places.size() == 2 && places[0].second == 20 && places[1].first == 34, "the gap is between them");
        check(InkWords::assign({{0, 20}, {34, 60}, {62, 64}}, places) == QVector<int>{0, 1, 1}, "each stroke has its word");
    }

    static void line()
    {
        InkLine line;
        line.at = {100, 50};
        line.slope = 0.5;
        line.top = -10;
        line.bottom = 12;
        for (const auto& [text, from, to] : {std::tuple{"one", 0.0, 30.0}, std::tuple{"two", 40.0, 80.0}}) {
            InkWord word;
            word.text = QLatin1String(text);
            word.from = from;
            word.to = to;
            line.words.append(word);
        }
        check(line.text() == QLatin1String("one two") && line.starts() == QVector<int>{0, 4}, "text");
        const QPointF end = line.band(0, 80).at(1);
        const QPointF back = line.place(end);
        check(std::abs(back.x() - 80) < 1e-9 && std::abs(back.y() + 10) < 1e-9, "places along it");
        check(line.reach(3) == std::pair(30.0, 40.0), "a space is the gap");
        check(std::abs(line.reach(1).first - 10) < 1e-9 && std::abs(line.reach(6).second - 80) < 1e-9, "characters");
        const QRectF box = line.box();
        check(box.height() > 50 && box.width() > 70, "a slanted one is as high as it goes");
    }

    static void sidecar()
    {
        const DocPtr doc = notebook(false);
        TestCanvas widget;
        widget.viewport().setDocument(doc.get());
        write(*doc, 0, writing(3, 3, 3, {80, 80}));
        Reading().update(*doc);
        const InkText text = doc->page(0)->inkText;
        check(text.lines.size() == 3 && !text.isOutdated(*doc->page(0)), "read");
        check(InkText::fromJson(QJsonDocument::fromJson(text.toData()).object()) == text, "the same after writing and reading it");
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("a.snb"));
        check(doc->saveBundle(path), "saved");
        doc->savePageOcr(doc->pageUuidAt(0), doc->page(0));
        const DocPtr again = Document::loadBundle(path);
        check(again->page(0)->inkText == text && !again->page(0)->inkText.isOutdated(*again->page(0)), "there when it is opened");
        check(QFile::rename(path, dir.filePath(QStringLiteral("b.snb"))) && !doc->savePageOcr(doc->pageUuidAt(0), doc->page(0))
                  && !QFile::exists(path), "nothing is left where it was before somebody moved it");
        VectorStroke more = writing(4, 1, 1, {80, 400}).first();
        again->page(0)->activeLayer()->addStroke(more);
        check(again->page(0)->inkText.isOutdated(*again->page(0)) && again->page(0)->inkText.linesOn(*again->page(0)).size() == 3, "one more stroke");
        const QString gone = again->page(0)->inkText.lines[1].strokes.first();
        again->page(0)->activeLayer()->removeStroke(gone);
        check(again->page(0)->inkText.linesOn(*again->page(0)).size() == 2, "a line that lost a stroke isn't shown until it is read");
    }

    // ----- The gate -----

    static void anywhere()
    {
        for (const double slope : {0.0, 0.18, -0.3}) {
            const QVector<VectorStroke> ink = writing(11, 5, 6, {60, 300}, slope) + writing(12, 2, 3, {80, 760}, 0);
            const DocPtr page = notebook(false);
            TestCanvas first;
            first.viewport().setDocument(page.get());
            write(*page, 0, ink);
            Reading().update(*page);
            QStringList wanted;
            for (const QString& line : textOf(*page)) {
                wanted += line.mid(3);
            }
            wanted.sort();
            check(wanted.size() >= 6, QStringLiteral("%1 lines").arg(wanted.size()));
            for (const QPointF by : {QPointF(0, 0), QPointF(700, 600), QPointF(-400, -500), QPointF(-51234.5, 20480.25), QPointF(1024 * 300 + 900, -1024 * 77 - 450)}) {
                const DocPtr canvas = notebook(true);
                TestCanvas second;
                second.viewport().setDocument(canvas.get());
                QVector<VectorStroke> there;
                for (const VectorStroke& stroke : ink) {
                    there.append(moved(stroke, by));
                }
                write(*canvas, 0, there);
                Reading().update(*canvas);
                same(textOf(*canvas, -by), wanted, QStringLiteral("the same at %1, %2 with slope %3, in %4 tiles").arg(by.x()).arg(by.y()).arg(slope).arg(canvas->tileCount()));
            }
        }
    }

    static void manyTiles()
    {
        int given[2], asked[2];
        double ms[2];
        for (const int tiles : {10, 10000}) {
            const int which = tiles > 10;
            const DocPtr doc = notebook(true);
            TestCanvas widget;
            widget.viewport().setDocument(doc.get());
            // A word in each tile, read already. The text is put there: reading isn't what is measured
            const QVector<VectorStroke> word = writing(5, 1, 1, {300, 300});
            const int wide = tiles > 10 ? 100 : 5;
            for (int i = 0; i < tiles; ++i) {
                Page* page = doc->getOrCreateTile(i % wide, i / wide);
                InkLine line;
                line.at = {300, 310};
                line.bottom = 20;
                line.words = {InkWord{QStringLiteral("x"), 0, 40}};
                for (VectorStroke stroke : word) {
                    stroke.id = NewId::make();
                    line.strokes.append(stroke.id);
                    page->layer(0)->addStroke(stroke);
                }
                page->inkText.lines = {line};
                page->inkText.engine = QStringLiteral("%1 shapes").arg(InkText::kGeneration);
                page->inkText.ink = InkText::inkOf(*page);
            }
            write(*doc, 0, writing(6, 1, 1, {420, 300}));
            const QVector<Tile> changed = DocumentSession::of(doc.get())->takeTilesToRead();
            check(changed == QVector<Tile>{{0, 0}}, "one tile has changed");
            Reading reading;
            QElapsedTimer time;
            double best = 1e9;
            for (int i = 0; i < 5; ++i) {
                reading.given = reading.asked = 0;
                reading.reader.forget();
                time.start();
                reading.tiles(*doc, changed);
                best = std::min(best, double(time.nsecsElapsed()) / 1e6);
            }
            ms[which] = best;
            given[which] = reading.given;
            asked[which] = reading.asked;
        }
        printf("    %d tiles and %d lines of 10, %d tiles and %d lines of 10,000; %.2f and %.2f ms\n", given[0], asked[0], given[1], asked[1], ms[0], ms[1]);
        check(given[0] == given[1] && asked[0] == asked[1] && given[1] <= 9, "no more tiles than there are around it");
        check(ms[1] < ms[0] * 3 + 2, "and no more time");
    }

    /// Writing that goes on over 120 tiles in a row: it is cut, and a change only concerns a part
    static void endless()
    {
        const DocPtr doc = notebook(true);
        TestCanvas widget;
        widget.viewport().setDocument(doc.get());
        const QVector<VectorStroke> ink = writing(100, 1, 900, {0, 400});
        write(*doc, 0, ink);
        Reading reading;
        reading.update(*doc);
        same(textOf(*doc), textFromTheBeginning(*doc), "as from the beginning");
        write(*doc, 0, writing(77, 1, 1, {30000, 470}));
        reading.given = reading.asked = 0;
        reading.update(*doc);
        printf("    %d tiles, %d of them looked at after a word, %d lines read\n", int(doc->tileCount()), reading.given, reading.asked);
        check(reading.given <= 64 && reading.asked < 12, "a limit to the work");
        same(textOf(*doc), textFromTheBeginning(*doc), "and the same as from the beginning");
    }

    // ----- Typed by a person -----

    static void typed()
    {
        const DocPtr doc = notebook(false);
        TestCanvas widget;
        DocumentViewport& view = widget.viewport();
        view.setDocument(doc.get());
        write(*doc, 0, writing(21, 3, 4, {80, 100}));
        Reading reading;
        reading.update(*doc);
        const QVector<InkOnCanvas::Line> lines = linesOf(*doc);
        if (!check(lines.size() == 3 && lines[1].line.words.size() == 4, "three lines of four words")) {
            return;
        }
        const InkLine before = lines[1].line;
        QStringList words;
        for (const InkWord& word : before.words) {
            words += word.text;
        }
        words[2] = QStringLiteral("right");
        check(!view.correctInk({0, lines[1]}, before.text()), "what it says already is no change");
        check(view.correctInk({0, lines[1]}, words.join(QLatin1Char(' '))), "typed");
        const auto shown = [&] { return linesOf(*doc)[1].line; };
        check(shown().text() == words.join(QLatin1Char(' ')) && shown().words[2].typed, "shown at once");
        check(std::abs(shown().words[2].from - before.words[2].from) < 1 && std::abs(shown().words[3].to - before.words[3].to) < 1, "where it was");
        const QStringList elsewhere{lines[0].line.text(), lines[2].line.text()};
        reading.update(*doc);
        check(shown().text() == words.join(QLatin1Char(' ')) && linesOf(*doc)[0].line.text() == elsewhere[0] && linesOf(*doc)[2].line.text() == elsewhere[1],
              "the same after reading, and the other lines too");
        same(textOf(*doc), textFromTheBeginning(*doc), "also from the beginning");

        view.undo();
        reading.update(*doc);
        check(shown().text() == before.text() && !shown().words[2].typed, "undone");
        view.redo();
        reading.update(*doc);
        check(shown().text() == words.join(QLatin1Char(' ')), "and done again");

        // More, fewer and no words
        for (const QString& text : {QStringLiteral("all in one"), QStringLiteral("x"), QStringLiteral("a b c d e f g h i j k l m n o p q r s t u v w x y z"), QString::fromUtf8("\u5b8c\u5168 \u4e0d\u540c")}) {
            check(view.correctInk({0, linesOf(*doc)[1]}, text) && shown().text() == text, "shown: " + text);
            reading.update(*doc);
            check(shown().text() == text, QStringLiteral("read: %1, not %2").arg(text, shown().text()));
        }
        check(view.correctInk({0, linesOf(*doc)[1]}, QString()) && linesOf(*doc).size() == 2, "not writing");
        reading.update(*doc);
        check(linesOf(*doc).size() == 2, "nor after reading");
        view.undo();
        reading.update(*doc);
        check(linesOf(*doc).size() == 3, "the way back");

        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("a.snb"));
        check(doc->saveBundle(path), "saved");
        const DocPtr again = Document::loadBundle(path);
        TestCanvas other;
        other.viewport().setDocument(again.get());
        again->page(0)->inkText = {};
        Reading().update(*again);
        same(textOf(*again), textOf(*doc), "it is in the strokes, so it needs no .ocr.json");
    }

    static void typedOnCanvas()
    {
        const DocPtr doc = notebook(true);
        TestCanvas widget;
        DocumentViewport& view = widget.viewport();
        view.setDocument(doc.get());
        write(*doc, 0, writing(31, 1, 6, {880, 1005}, 0.03));
        Reading reading;
        reading.update(*doc);
        check(doc->tileCount() >= 3, "over the corner of four tiles");
        const auto lines = linesOf(*doc);
        if (!check(lines.size() == 1 && !lines[0].line.beside.isEmpty(), textOf(*doc).join(QLatin1Char('\n')))) {
            return;
        }
        QStringList words = lines[0].line.text().split(QLatin1Char(' '));
        words[1] = QStringLiteral("Hello");
        words.last() = QStringLiteral("World");
        const QString text = words.join(QLatin1Char(' '));
        check(view.correctInk({-1, lines[0]}, text), "typed");
        check(linesOf(*doc).value(0).line.text() == text, "shown");
        reading.update(*doc);
        check(linesOf(*doc).value(0).line.text() == text && linesOf(*doc).size() == 1, "read");
        same(textOf(*doc), textFromTheBeginning(*doc), "also from the beginning");
        view.undo();
        reading.update(*doc);
        check(linesOf(*doc).value(0).line.text() == lines[0].line.text(), "undone");
        view.redo();

        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("a.snb"));
        check(doc->saveBundle(path), "saved");
        const DocPtr again = Document::loadBundle(path);
        TestCanvas other;
        other.viewport().setDocument(again.get());
        Reading().update(*again);
        check(linesOf(*again).value(0).line.text() == text, "there when it is opened");
    }

    static void typedAndChanged()
    {
        for (const bool canvas : {false, true}) {
            const QString where = QLatin1String(canvas ? " (canvas)" : " (page)");
            const DocPtr doc = notebook(canvas);
            TestCanvas widget;
            widget.resize(800, 600);
            DocumentViewport& view = widget.viewport();
            view.setDocument(doc.get());
            widget.grab();
            view.setZoomLevel(0.5);
            view.setPanOffset({0, 0});
            write(*doc, 0, writing(41, 2, 4, {100, 120}));
            Reading reading;
            reading.update(*doc);
            const int page = canvas ? -1 : 0;
            check(view.correctInk({page, linesOf(*doc)[0]}, QStringLiteral("one two three four")), "typed" + where);
            reading.update(*doc);
            const QString second = linesOf(*doc)[1].line.text();

            // Another word at its end
            const InkLine line = linesOf(*doc)[0].line;
            const QVector<VectorStroke> more = writing(42, 1, 1, line.at + QPointF(line.words.last().to + 24, -8));
            write(*doc, 0, more);
            reading.update(*doc);
            check(linesOf(*doc)[0].line.text().startsWith(QLatin1String("one two three four ")), "more is written behind it" + where);
            for (qsizetype i = 0; i < more.size(); ++i) {
                view.undo();
            }
            reading.update(*doc);

            // Copied: the copy says the same, and has words of its own
            view.setCurrentTool(ToolType::Highlighter);
            view.selectInkLine({page, linesOf(*doc)[0]});
            check(view.hasTextSelection() && view.selectedText() == QLatin1String("one two three four"), "selected" + where);
            check(view.selectInkStrokes() && view.hasLassoSelection(), "its ink" + where);
            view.handleCopyAction();
            view.pasteStrokes();
            view.setCurrentTool(ToolType::Pen);
            reading.update(*doc);
            int twice = 0;
            QSet<QString> ids;
            for (const auto& own : linesOf(*doc)) {
                twice += own.line.text() == QLatin1String("one two three four");
            }
            check(twice == 2, QStringLiteral("there are two now, not %1").arg(twice) + where);
            QHash<QString, int> strokesOf;
            const auto count = [&](const Page& in) {
                for (const VectorStroke& stroke : std::as_const(*in.layer(0)).strokes()) {
                    if (const Says says = Says::of(stroke); says.isValid()) {
                        ++strokesOf[says.word];
                    }
                }
            };
            if (canvas) {
                for (const Tile& tile : doc->allKnownTileCoords()) count(*doc->getTile(tile.first, tile.second));
            } else {
                count(*doc->page(0));
            }
            check(strokesOf.size() == 8, QStringLiteral("eight words, not %1").arg(strokesOf.size()) + where);
            view.undo();
            reading.update(*doc);

            // A stroke of "two" is erased: only that word is gone
            const InkLine now = linesOf(*doc)[0].line;
            QString victim;
            Tile in(0, 0);
            const auto find = [&](Page& there) {
                for (const VectorStroke& stroke : there.layer(0)->strokes()) {
                    if (Says::of(stroke).text == QLatin1String("two")) {
                        victim = stroke.id;
                    }
                }
            };
            find(canvas ? *doc->getTile(0, 0) : *doc->page(0));
            Page& there = canvas ? *doc->getTile(0, 0) : *doc->page(0);
            UndoAction erased;
            erased.type = UndoAction::RemoveMultiple;
            for (const VectorStroke& stroke : there.layer(0)->strokes()) {
                if (stroke.id == victim) {
                    UndoAction::StrokeSegment segment;
                    segment.pageIndex = canvas ? -1 : 0;
                    segment.stroke = stroke;
                    erased.segments.append(segment);
                }
            }
            there.layer(0)->removeStroke(victim);
            DocumentSession::of(doc.get())->push(erased);
            reading.update(*doc);
            const QString left = linesOf(*doc)[0].line.text();
            check(left.startsWith(QLatin1String("one ")) && left.endsWith(QLatin1String("three four")) && !left.contains(QLatin1String("two")),
                  QStringLiteral("erased: %1").arg(left) + where);
            view.undo();
            reading.update(*doc);
            check(linesOf(*doc)[0].line.text() == now.text(), "back with its stroke" + where);
            check(linesOf(*doc)[1].line.text() == second, "the other line never changed" + where);
            same(textOf(*doc), textFromTheBeginning(*doc), "as from the beginning" + where);
        }
    }

    // ----- Selecting and searching -----

    static void selecting()
    {
        for (const bool canvas : {false, true}) {
            const QString where = QLatin1String(canvas ? " (canvas)" : " (page)");
            const DocPtr doc = notebook(canvas);
            TestCanvas widget;
            widget.resize(900, 700);
            DocumentViewport& view = widget.viewport();
            view.setDocument(doc.get());
            widget.grab();
            view.setZoomLevel(1.0);
            // Slanted, and on a canvas over the border of two tiles
            const QPointF at(canvas ? 900 : 60, 200);
            view.setPanOffset(canvas ? QPointF(820, 100) : QPointF(0, 0));
            write(*doc, 0, writing(51, 2, 6, at, 0.25));
            Reading().update(*doc);
            view.setCurrentTool(ToolType::Highlighter);
            const auto lines = linesOf(*doc);
            if (!check(lines.size() == 2 && lines[0].line.words.size() >= 4, QStringLiteral("%1 lines").arg(lines.size()) + where)) {
                continue;
            }
            const InkLine& first = lines[0].line;
            const auto middle = [&](const InkLine& line, int word) {
                const QPointF point = line.box(line.words[word].from, line.words[word].to).center();
                return canvas ? view.documentToViewport(point) : view.pageToViewport(0, point);
            };
            const auto pointer = [&](PointerEvent::Type type, QPointF pos) {
                PointerEvent pe;
                pe.type = type;
                pe.source = PointerEvent::Stylus;
                pe.viewportPos = pos;
                pe.pageHit = view.viewportToPage(pos);
                pe.button = Qt::LeftButton;
                pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
                pe.pressure = type == PointerEvent::Release ? 0 : 0.5;
                view.handlePointerEvent(pe);
            };
            pointer(PointerEvent::Press, middle(first, 1));
            pointer(PointerEvent::Move, middle(first, 2));
            pointer(PointerEvent::Move, middle(first, 3));
            pointer(PointerEvent::Release, middle(first, 3));
            QStringList wanted;
            for (int i = 1; i <= 3; ++i) {
                wanted += first.words[i].text;
            }
            check(view.selectedText() == wanted.join(QLatin1Char(' ')), QStringLiteral("%1, not %2").arg(wanted.join(QLatin1Char(' ')), view.selectedText()) + where);
            check(view.selectedInk().has_value() && view.textSelectionEnds().size() == 2, "with its handles" + where);
            view.pullTextSelection(true, middle(lines[1].line, 0));
            check(view.selectedText().count(QLatin1Char('\n')) == 1 && view.selectedText().endsWith(lines[1].line.words[0].text), "pulled into the next line" + where);
            view.pullTextSelection(false, middle(first, 0));
            check(view.selectedText().startsWith(first.words[0].text), "and to the beginning" + where);
            QGuiApplication::clipboard()->clear();
            view.handleCopyAction();
            check(QGuiApplication::clipboard()->text() == view.selectedText(), "copied" + where);
            view.handleEscapeKey();
            check(!view.hasTextSelection(), "and let go" + where);

            // A tap selects a word. Erased ink can't stay selected
            pointer(PointerEvent::Press, middle(first, 2));
            pointer(PointerEvent::Release, middle(first, 2));
            check(view.selectedText() == first.words[2].text, "a tap" + where);
            view.undo();  // the last stroke of the second line: this one stays
            check(view.selectedText() == first.words[2].text, "other ink is gone" + where);
            while (view.canUndo()) {
                view.undo();
            }
            check(!view.hasTextSelection(), "its own ink is gone" + where);
        }
    }

    static void searching()
    {
        for (const bool canvas : {false, true}) {
            const QString where = QLatin1String(canvas ? " (canvas)" : " (page)");
            const DocPtr doc = notebook(canvas);
            TestCanvas widget;
            DocumentViewport& view = widget.viewport();
            view.setDocument(doc.get());
            write(*doc, 0, writing(61, 2, 5, {900, 300}, 0.1));
            Reading reading;
            reading.update(*doc);
            check(view.correctInk({canvas ? -1 : 0, linesOf(*doc)[0]}, QStringLiteral("a slanted needle in the")), "typed" + where);
            check(view.correctInk({canvas ? -1 : 0, linesOf(*doc)[1]}, QStringLiteral("hay and another Needle")), "typed" + where);
            reading.update(*doc);
            const auto find = [&](const QString& text, Document* in) {
                PdfSearchEngine engine;
                engine.setDocument(in);
                QVector<PdfSearchMatch> all;
                QObject::connect(&engine, &PdfSearchEngine::pageScanned, &engine, [&](int, const QVector<PdfSearchMatch>& matches) { all += matches; });
                QSignalSpy done(&engine, &PdfSearchEngine::scanComplete);
                engine.scanAllPages(text, false, false, 0);
                check(QTest::qWaitFor([&] { return done.size() > 0; }, 5000), "the search ends");
                return all;
            };
            auto matches = find(QStringLiteral("needle"), doc.get());
            check(matches.size() == 2, QStringLiteral("%1 found").arg(matches.size()) + where);
            if (!matches.isEmpty()) {
                const InkLine line = linesOf(*doc)[0].line;
                const QPointF tile = canvas ? QPointF(matches[0].tileX, matches[0].tileY) * 1024 : QPointF();
                const QPointF middle = matches[0].bands.value(0).boundingRect().center() + tile;
                const InkWord& word = line.words[2];
                check(word.text == QLatin1String("needle") && std::abs(line.place(middle).x() - (word.from + word.to) / 2) < 2 && std::abs(line.place(middle).y()) < 12, "on its ink" + where);
            }
            matches = find(QStringLiteral("in the hay"), doc.get());
            check(matches.size() == 1 && matches[0].bands.size() == 2, "over two lines" + where);

            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("a.snb"));
            check(doc->saveBundle(path), "saved");
            if (canvas) {
                for (const Tile& tile : doc->allKnownTileCoords()) doc->saveTileOcr(tile);
            } else {
                doc->savePageOcr(doc->pageUuidAt(0), doc->page(0));
            }
            const DocPtr again = Document::loadBundle(path);
            check(find(QStringLiteral("needle"), again.get()).size() == 2 && (canvas ? again->tileCount() == 0 : again->loadedPageCount() == 0), "without loading a page" + where);
        }
    }

    // ----- What there was before -----

    static void oldNotebooks()
    {
        const DocPtr doc = notebook(false);
        const QVector<VectorStroke> ink = writing(71, 4, 3, {80, 80});
        for (const VectorStroke& stroke : ink) {
            doc->page(0)->activeLayer()->addStroke(stroke);
        }
        QVector<InkLine> lines;
        {
            TestCanvas widget;
            widget.viewport().setDocument(doc.get());
            Reading().update(*doc);
            lines = doc->page(0)->inkText.lines;
        }
        if (!check(lines.size() == 4, "four lines")) {
            return;
        }
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("old.snb"));
        doc->markPageDirty(0);
        check(doc->saveBundle(path), "saved");
        const QString file = path + QStringLiteral("/pages/") + doc->pageUuidAt(0) + QStringLiteral(".json");
        const QString beside = path + QStringLiteral("/pages/") + doc->pageUuidAt(0) + QStringLiteral(".ocr.json");
        const auto box = [&](int line, const QString& text, bool locked) {
            QJsonArray ids;
            for (const QString& id : lines[line].strokes) ids.append(id);
            const QRectF at = lines[line].box();
            return QJsonObject{{QStringLiteral("type"), QStringLiteral("ocr_text")}, {QStringLiteral("id"), NewId::make()}, {QStringLiteral("x"), at.x()}, {QStringLiteral("y"), at.y()},
                               {QStringLiteral("width"), at.width()}, {QStringLiteral("height"), at.height()}, {QStringLiteral("text"), text}, {QStringLiteral("visible"), true},
                               {QStringLiteral("sourceStrokeIds"), ids}, {QStringLiteral("ocrLocked"), locked}};
        };
        QFile pageFile(file);
        check(pageFile.open(QIODevice::ReadOnly), "its file");
        QJsonObject page = QJsonDocument::fromJson(pageFile.readAll()).object();
        pageFile.close();
        QJsonObject lost = box(3, QStringLiteral("without ink"), true);
        lost[QStringLiteral("sourceStrokeIds")] = QJsonArray();
        page[QStringLiteral("objects")] = QJsonArray{box(0, QStringLiteral("locked words here"), true), box(1, QStringLiteral("only read"), false), lost};
        check(pageFile.open(QIODevice::WriteOnly) && pageFile.write(QJsonDocument(page).toJson(QJsonDocument::Compact)) > 0, "written as before");
        pageFile.close();
        QJsonArray quiet;
        for (const QString& id : lines[2].strokes) quiet.append(id);
        QFile sidecarFile(beside);
        const QJsonObject oldRead{{QStringLiteral("version"), 1}, {QStringLiteral("blocks"), QJsonArray()}, {QStringLiteral("suppressedStrokeIds"), quiet}};
        check(sidecarFile.open(QIODevice::WriteOnly) && sidecarFile.write(QJsonDocument(oldRead).toJson(QJsonDocument::Compact)) > 0, "and beside it");
        sidecarFile.close();

        const DocPtr again = Document::loadBundle(path);
        TestCanvas widget;
        widget.viewport().setDocument(again.get());
        Reading reading;
        reading.update(*again);
        QStringList says;
        for (const auto& line : linesOf(*again)) says += line.line.text();
        check(says.value(0) == QLatin1String("locked words here"), QStringLiteral("locked text is typed text now: %1").arg(says.value(0)));
        check(says.mid(1).join(QLatin1Char(' ')) == lines[1].text() + QLatin1Char(' ') + lines[3].text(), QStringLiteral("what was only read is read again: %1").arg(says.join(QStringLiteral(" / "))));
        check(!says.contains(lines[2].text()), "what wasn't to be read isn't");
        int boxes = 0;
        for (const auto& object : again->page(0)->objects) {
            check(object->type() != QLatin1String("ocr_text"), "no box is left");
            const auto* text = dynamic_cast<const TextBoxObject*>(object.get());
            boxes += text && text->text == QLatin1String("without ink");
        }
        check(boxes == 1, "without its ink, it is a text box");
        again->markPageDirty(0);
        check(again->saveBundle(path), "saved again");
        again->savePageOcr(again->pageUuidAt(0), again->page(0));
        const DocPtr third = Document::loadBundle(path);
        same(textOf(*third), textOf(*again), "and the same the next time");
    }

    // ----- For the command line -----

    static void wholeNotebook()
    {
        for (const bool canvas : {false, true}) {
            const QString where = canvas ? QStringLiteral(" (canvas)") : QString();
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("whole.snb"));
            {
                const DocPtr doc = notebook(canvas);
                for (int i = 0; i < 4; ++i) {
                    if (!canvas && i > 0) DocumentSession::of(doc.get())->appendPage();
                    if (i != 2) write(*doc, canvas ? 0 : i, writing(quint64(300 + i), 2, 3, canvas ? QPointF(900, 700 + 1400 * i) : QPointF(80, 100)));
                }
                check(doc->saveBundle(path), "saved" + where);
            }
            const DocPtr doc = Document::loadBundle(path);
            if (!canvas) {  // somebody has read one of them
                Reading reading;
                for (const InkReader::Read& read : reading.page(*doc, 1).read) {
                    doc->page(1)->inkText = read.text;
                    doc->savePageOcr(read.page, doc->page(1));
                }
            }
            const qsizetype before = canvas ? doc->allLoadedTileCoords().size() : doc->loadedPageIndices().size();
            QStringList read;
            QVector<int> pages;
            const auto take = [&](const NotebookText::Part& part) {
                for (const InkLine& line : part.lines) read += line.text();
                if (!part.lines.isEmpty()) pages.append(part.page);
                return true;
            };
            const NotebookText::Result known = NotebookText::of(*doc, nullptr, -1, take);
            check(known.notRead == (canvas ? int(doc->allKnownTileCoords().size()) : 2) && read.size() == (canvas ? 0 : 2), "what was read, and how much wasn't" + where);
            read.clear();
            pages.clear();
            Reading reading;
            const NotebookText::Result all = NotebookText::of(*doc, &reading.reader, -1, take);
            QStringList wanted;
            for (const QString& line : textFromTheBeginning(*doc)) {
                wanted += line.section(QStringLiteral(" | "), 0, 0).section(QStringLiteral(": "), canvas ? 0 : 1);
            }
            QStringList sorted = read;
            sorted.sort();
            wanted.sort();
            check(all.isComplete && all.notRead == 0 && read.size() == 6 && sorted == wanted, QStringLiteral("all of it is read: %1").arg(read.join(QStringLiteral(" / "))) + where);
            check(pages == (canvas ? QVector<int>{-1} : QVector<int>{0, 1, 3}), "page by page" + where);
            if (!canvas) {
                read.clear();
                NotebookText::of(*doc, &reading.reader, 3, take);
                check(read.size() == 2, "one page");
            }
            const DocPtr again = Document::loadBundle(path);
            read.clear();
            NotebookText::of(*again, nullptr, -1, take);
            check(read.size() == (canvas ? 0 : 2), "nothing is written to the notebook" + where);
            check((canvas ? again->allLoadedTileCoords().size() : again->loadedPageIndices().size()) <= std::max<qsizetype>(before, 1), "and it isn't kept in memory" + where);
        }
    }

    // ----- At random -----

    static QHash<QString, Says> allSays(Document& doc)
    {
        QHash<QString, Says> all;
        const auto add = [&](const Page* page) {
            for (const auto& layer : page->vectorLayers) {
                for (const VectorStroke& stroke : std::as_const(*layer).strokes()) {
                    all.insert(stroke.id, Says::of(stroke));
                }
            }
        };
        if (doc.isEdgeless()) {
            for (const Tile& tile : doc.allKnownTileCoords()) {
                if (const Page* page = doc.getTile(tile.first, tile.second)) add(page);
            }
        } else {
            for (int i = 0; i < doc.pageCount(); ++i) add(doc.page(i));
        }
        return all;
    }

    static void random(bool canvas)
    {
        const int seeds = qEnvironmentVariableIntValue("SN_INK_SEEDS") > 0 ? qEnvironmentVariableIntValue("SN_INK_SEEDS") : 6;
        const int from = qEnvironmentVariableIntValue("SN_INK_FROM") > 0 ? qEnvironmentVariableIntValue("SN_INK_FROM") : 1;
        int steps = 0, corrections = 0, asked = 0, standing = 0;
        for (int seed = from; seed < from + seeds && s_ok; ++seed) {
            std::mt19937_64 number{quint64(seed)};
            const auto below = [&](int n) { return int(number() % quint64(n)); };
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("r.snb"));
            DocPtr doc = notebook(canvas);
            auto edits = std::make_unique<RandomEdits>(*doc, quint64(seed));
            Reading reading;
            QStringList log;
            for (int step = 0; step < 70 && s_ok; ++step) {
                ++steps;
                const QHash<QString, Says> before = allSays(*doc);
                const int what = below(20);
                QString did;
                bool maySay = false;  // it may change what was typed for strokes that stay
                if (what < 5) {
                    const int page = canvas ? 0 : below(doc->pageCount());
                    const QPointF at = canvas ? QPointF(below(3000) - 1500, below(3000) - 1500) : QPointF(40 + below(200), 40 + below(700));
                    write(*doc, page, writing(quint64(below(100000)), 1 + below(3), 1 + below(5), at, (below(5) - 2) * 0.08));
                    did = QStringLiteral("write on %1 at %2,%3").arg(page + 1).arg(at.x()).arg(at.y());
                } else if (what < 9) {
                    const int page = canvas ? 0 : below(doc->pageCount());
                    const auto lines = linesOf(*doc, page);
                    if (!lines.isEmpty()) {
                        const auto& line = lines[below(int(lines.size()))];
                        const QString text = below(8) == 0 ? QString() : QStringList{QStringLiteral("typed %1"), QStringLiteral("%1"), QStringLiteral("a %1 and more of it")}[below(3)].arg(step);
                        auto action = InkCorrection::correct(*doc, canvas ? -1 : page, line, text);
                        if (action) {
                            DocumentSession::of(doc.get())->push(*action);
                            ++corrections;
                            maySay = true;
                            did = QStringLiteral("correct \"%1\" to \"%2\"").arg(line.line.text(), text);
                            reading.update(*doc);
                            bool there = text.isEmpty();
                            for (const auto& own : linesOf(*doc, page)) {
                                // In this order, but other ink may be between it, or on top of it
                                const QStringList wanted = InkWords::split(text);
                                qsizetype found = 0;
                                for (const InkWord& word : own.line.words) {
                                    for (const QString& part : InkWords::split(word.typed ? word.text : QString())) {
                                        found += found < wanted.size() && part.trimmed() == wanted[found].trimmed();
                                    }
                                }
                                there = there || found == wanted.size();
                            }
                            if (!check(there, QStringLiteral("seed %1, step %2: what was typed is read").arg(seed).arg(step))) {
                                printf("      %s, %d strokes, %s\n", qPrintable(did), int(action->segments.size()), qPrintable(describe(line.line, {})));
                                for (const auto& own : linesOf(*doc, page)) {
                                    printf("      now %s\n", qPrintable(describe(own.line, {})));
                                }
                                printf("      after: %s\n", qPrintable(log.mid(qMax<qsizetype>(0, log.size() - 8)).join(QStringLiteral("; "))));
                            }
                        }
                    }
                } else if (what == 9) {
                    check(doc->saveBundle(path), "saved");
                    did = QStringLiteral("save");
                    if (below(2)) {
                        edits.reset();
                        doc = Document::loadBundle(path);
                        edits = std::make_unique<RandomEdits>(*doc, quint64(seed * 1000 + step));
                        did = QStringLiteral("save and open again");
                    }
                } else {
                    did = edits->step();
                    maySay = did.startsWith(QLatin1String("undo")) || did.startsWith(QLatin1String("redo")) || did.startsWith(QLatin1String("correct"));
                }
                log += did;
                if (!maySay) {
                    const QHash<QString, Says> now = allSays(*doc);
                    for (auto it = now.cbegin(); it != now.cend(); ++it) {
                        if (const auto was = before.constFind(it.key()); was != before.cend() && *was != *it) {
                            check(false, QStringLiteral("seed %1, step %2, %3: a correction was lost").arg(seed).arg(step).arg(did));
                            break;
                        }
                    }
                }
                if (below(3) == 0 || step == 69) {
                    reading.update(*doc);
                    if (!same(textOf(*doc), textFromTheBeginning(*doc), QStringLiteral("seed %1, step %2: as from the beginning").arg(seed).arg(step))) {
                        printf("      after: %s\n", qPrintable(log.mid(qMax<qsizetype>(0, log.size() - 6)).join(QStringLiteral("; "))));
                    }
                }
            }
            reading.update(*doc);
            for (const QString& line : textOf(*doc)) {
                standing += line.contains(QLatin1String(" typed]"));
            }
            asked += reading.asked;
        }
        printf("    %d steps, %d corrections, %d lines read, %d typed lines at the end\n", steps, corrections, asked, standing);
    }
};
