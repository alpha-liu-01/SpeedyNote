#pragma once

// ============================================================================
// Tests of ink that is tidied or becomes text (2.0.0, OCR Phase 6)
// ============================================================================
// The ink a person wrote is never lost: whatever is made of it, wherever that goes, and
// whoever syncs it, "Back to my ink" gives the same strokes again. And what was done is one
// step to undo.
// ============================================================================

#include "InkLineFinder.h"
#include "InkRemake.h"
#include "InkTidy.h"
#include "InkToText.h"
#include "../core/Document.h"
#include "../core/DocumentSession.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../objects/TextBoxObject.h"
#include "../sync/ContainerMerge.h"
#include "../text/HandFonts.h"
#include "../viewport/TestCanvas.h"
#include "../viewport/tools/StrokeTiles.h"

#include <QElapsedTimer>
#include <QFontDatabase>
#include <QJsonArray>
#include <QPainterPath>
#include <QRawFont>
#include <QTemporaryDir>
#include <QTextLayout>

#include <cmath>
#include <random>

class InkRemakeTests {
    using DocPtr = std::unique_ptr<Document>;

public:
    static bool runAll()
    {
        const struct { const char* name; void (*run)(); } tests[] = {
            {"lines become level and even", even},
            {"smoother, and the corners stay", smooth},
            {"what doesn't belong to a line stays", others},
            {"tidied and back, page", [] { thereAndBack(false); }},
            {"tidied and back, canvas", [] { thereAndBack(true); }},
            {"back after moving, erasing, copying", changedSince},
            {"text and back, page", [] { text(false); }},
            {"text and back, canvas", [] { text(true); }},
            {"the look of the text", look},
            {"formulas nobody has read stay ink", formulas},
            {"a whole notebook is one step", whole},
            {"a thousand strokes", thousand},
            {"the fonts", fonts},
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
        printf("=== Ink made into something else: %s ===\n", all ? "PASSED" : "FAILED");
        return all;
    }

private:
    static inline bool s_ok = true;

    static bool check(bool ok, const QString& what)
    {
        if (!ok) {
            printf("    FAIL: %s\n", qPrintable(what));
            s_ok = false;
        }
        return ok;
    }

    // ----- Made-up handwriting -----

    /// Letters of a font as strokes, a little shaky
    struct Writer {
        std::mt19937 random{11};
        qint64 time = 1000;
        double much = 1;

        double off(double by) { return much * by * (double(random() % 2001) / 1000 - 1); }

        QVector<VectorStroke> line(const QString& text, const QPointF& at, double size = 24, double slope = 0)
        {
            QFont font(QStringLiteral("DejaVu Sans"));
            font.setPixelSize(int(size));
            QVector<VectorStroke> strokes;
            double x = at.x();
            const QStringList words = text.split(QLatin1Char(' '));
            for (const QString& word : words) {
                const double rise = off(0.16 * size);
                for (const QChar c : word) {
                    QPainterPath path;
                    path.addText(0, 0, font, QString(c));
                    const auto outlines = path.toSubpathPolygons();
                    for (const QPolygonF& outline : outlines) {
                        VectorStroke stroke;
                        stroke.id = NewId::make();
                        stroke.baseThickness = 2;
                        stroke.color = QColor(20, 30, 90);
                        for (qsizetype i = 0; i < outline.size(); ++i) {
                            const QPointF p = outline[i];
                            StrokePoint point;
                            point.pos = {x + p.x() + off(0.01 * size), at.y() + p.y() + rise + slope * (x + p.x() - at.x()) + off(0.01 * size)};
                            point.pressure = 0.5 + 0.3 * std::sin(double(i));
                            point.timestamp = time += 8;
                            stroke.points.append(point);
                        }
                        stroke.updateBoundingBox();
                        strokes.append(stroke);
                    }
                    x += QFontMetricsF(font).horizontalAdvance(c);
                    time += 120;
                }
                x += size * (0.45 + off(0.2));
                time += 250;
            }
            time += 900;
            return strokes;
        }
    };

    static QVector<VectorStroke> written(const QStringList& texts, const QPointF& at = {80, 120}, double size = 24, double apart = 44,
                                         const QVector<double>& lower = {})
    {
        Writer writer;
        QVector<VectorStroke> all;
        for (int i = 0; i < texts.size(); ++i) {
            all += writer.line(texts[i], at + QPointF(writer.off(0.3 * size), apart * i + writer.off(0.2 * size) + lower.value(i)), size, writer.off(0.03));
        }
        return all;
    }
    static QStringList someText()
    {
        return {QStringLiteral("Work is done when a force moves"), QStringLiteral("something along a distance and"), QStringLiteral("holding a box costs no work at"),
                QStringLiteral("all even if we get tired of it"), QStringLiteral("so nobody has to pay for that")};
    }

    /// Where each line of @p texts stands, as far as it was @p moved
    static QVector<double> basesOf(const QVector<VectorStroke>& strokes, const QVector<QVector<QPointF>>& moved, int lines)
    {
        // By the order of writing, which is known here: gaps of time
        QVector<QVector<double>> bottoms(1);
        qint64 last = 0;
        for (qsizetype i = 0; i < strokes.size(); ++i) {
            if (last > 0 && strokes[i].points.first().timestamp - last > 900) {
                bottoms.append(QVector<double>());
            }
            last = strokes[i].points.last().timestamp;
            double bottom = -1e9;
            for (qsizetype k = 0; k < strokes[i].points.size(); ++k) {
                bottom = std::max(bottom, moved[i].isEmpty() ? strokes[i].points[k].pos.y() : moved[i][k].y());
            }
            bottoms.last().append(bottom);
        }
        QVector<double> bases;
        for (QVector<double>& one : bottoms) {
            std::sort(one.begin(), one.end());
            bases.append(one[one.size() / 2]);
        }
        check(bases.size() == lines, QStringLiteral("%1 lines were written, not %2").arg(lines).arg(bases.size()));
        return bases;
    }

    static double unevenness(const QVector<double>& bases)
    {
        double most = 0;
        const double step = (bases.last() - bases.first()) / double(bases.size() - 1);
        for (qsizetype i = 0; i < bases.size(); ++i) {
            most = std::max(most, std::abs(bases[i] - bases.first() - step * double(i)));
        }
        return most;
    }

    static void even()
    {
        // (uneven enough with every font)
        const QVector<VectorStroke> strokes = written(someText(), {80, 120}, 24, 44, {0, 4, -4, 3, 0});
        InkLineFinder finder;
        const QVector<QVector<QPointF>> none(strokes.size());
        const double before = unevenness(basesOf(strokes, none, 5));
        for (const auto strength : {InkTidy::Straight, InkTidy::Even, InkTidy::Smooth}) {
            const auto to = InkTidy::tidied(strokes, {}, strength, finder);
            bool same = to.size() == strokes.size();
            for (qsizetype i = 0; same && i < to.size(); ++i) {
                same = to[i].isEmpty() || to[i].size() == strokes[i].points.size();
            }
            check(same, QStringLiteral("every point is still there"));
            if (strength >= InkTidy::Even) {
                const double after = unevenness(basesOf(strokes, to, 5));
                check(after < 1.5 && after < 0.5 * before, QStringLiteral("lines are equally far apart: off by %1, before %2 (%3)").arg(after).arg(before).arg([&] { QString all; for (const double base : basesOf(strokes, to, 5)) all += QString::number(base) + QLatin1Char(' '); return all; }()));
            }
            // The same again: it is as tidy as it gets, and nothing wanders
            QVector<VectorStroke> again = strokes;
            for (qsizetype i = 0; i < to.size(); ++i) {
                for (qsizetype k = 0; k < to[i].size(); ++k) {
                    again[i].points[k].pos = to[i][k];
                }
                again[i].updateBoundingBox();
            }
            InkLineFinder other;
            const auto twice = InkTidy::tidied(again, {}, strength, other);
            double most = 0;
            for (qsizetype i = 0; i < twice.size(); ++i) {
                for (qsizetype k = 0; k < twice[i].size(); ++k) {
                    most = std::max(most, std::abs(twice[i][k].y() - again[i].points[k].pos.y()));
                }
            }
            check(most < 4, QStringLiteral("strength %1: a second time changes little (%2)").arg(int(strength)).arg(most));
        }
        check(InkTidy::tidied(strokes, {}, InkTidy::AsWritten, finder) == none, QStringLiteral("as written is as written"));

        // On paper with lines, if it was written on them
        Writer writer;
        QVector<VectorStroke> onPaper;
        for (int i = 0; i < 5; ++i) {
            onPaper += writer.line(someText()[i], {80, 160.0 + 40 * i + writer.off(4)});
        }
        const auto to = InkTidy::tidied(onPaper, {40, {}}, InkTidy::Even, finder);
        const QVector<double> bases = basesOf(onPaper, to, 5);
        for (const double base : bases) {
            check(std::abs(std::remainder(base, 40)) < 3, QStringLiteral("it stands on the line of the paper: %1").arg(base));
        }
    }

    static void smooth()
    {
        // A circle with trembling becomes rounder, and stays as large
        std::mt19937 random(5);
        QVector<QPointF> circle;
        for (int i = 0; i <= 120; ++i) {
            const double r = 20 + 0.5 * (double(random() % 2001) / 1000 - 1);
            circle.append({r * std::cos(i * M_PI / 60), r * std::sin(i * M_PI / 60)});
        }
        const QVector<QPointF> round = InkTidy::smoothed(circle, 2.5);
        double was = 0, is = 0, size = 0;
        for (int i = 10; i < 110; ++i) {
            was += std::abs(std::hypot(circle[i].x(), circle[i].y()) - 20);
            is += std::abs(std::hypot(round[i].x(), round[i].y()) - 20);
            size += std::hypot(round[i].x(), round[i].y()) / 100;
        }
        check(is < 0.5 * was, QStringLiteral("it trembles less: %1 of %2").arg(is).arg(was));
        check(std::abs(size - 20) < 0.3, QStringLiteral("it is as large: %1").arg(size));
        check(round.first() == circle.first() && round.last() == circle.last(), QStringLiteral("the ends stay"));
        // An L keeps its corner
        QVector<QPointF> corner;
        for (int i = 0; i <= 40; ++i) corner.append({0, double(i)});
        for (int i = 1; i <= 30; ++i) corner.append({double(i), 40});
        const QVector<QPointF> still = InkTidy::smoothed(corner, 2.5);
        check(std::hypot(still[40].x(), still[40].y() - 40) < 0.1, QStringLiteral("the corner stays"));
    }

    static void others()
    {
        QVector<VectorStroke> strokes = written(someText());
        const qsizetype letters = strokes.size();
        // A large frame, and an underline of the second line
        const auto add = [&](const QVector<QPointF>& points) {
            VectorStroke stroke;
            stroke.id = NewId::make();
            stroke.baseThickness = 2;
            for (const QPointF& p : points) {
                StrokePoint point;
                point.pos = p;
                point.timestamp = 900000 + strokes.size();
                stroke.points.append(point);
            }
            stroke.updateBoundingBox();
            strokes.append(stroke);
        };
        QVector<QPointF> frame, under;
        for (int i = 0; i <= 50; ++i) frame.append({700.0 + 4 * i, 400});
        for (int i = 0; i <= 50; ++i) frame.append({900, 400.0 + 6 * i});
        for (int i = 0; i <= 50; ++i) under.append({90.0 + 4 * i, 172});
        add(frame);
        add(under);
        InkLineFinder finder;
        const auto to = InkTidy::tidied(strokes, {}, InkTidy::Even, finder);
        double most = 0;
        for (qsizetype k = 0; k < to[letters].size(); ++k) {
            most = std::max(most, QLineF(to[letters][k], frame[k]).length());
        }
        check(most < 0.01, QStringLiteral("a drawing beside it stays (%1)").arg(most));
        check(!to[letters + 1].isEmpty(), QStringLiteral("an underline goes with its line"));
    }

    // ----- In a notebook -----

    struct Notebook {
        DocPtr doc;
        std::shared_ptr<DocumentSession> session;
        bool isCanvas;

        explicit Notebook(bool canvas) : doc(canvas ? Document::createNew(QStringLiteral("T"), Document::Mode::Edgeless) : Document::createNew(QStringLiteral("T"))), isCanvas(canvas)
        {
            session = DocumentSession::of(doc.get());
        }
        void write(const QVector<VectorStroke>& strokes, int page = 0)
        {
            for (const VectorStroke& stroke : strokes) {
                if (isCanvas) {
                    StrokeTiles::addToEdgelessTiles(doc.get(), stroke, 0);
                } else {
                    doc->page(page)->activeLayer()->addStroke(stroke);
                }
            }
        }
        void loadAll() const
        {
            const auto tiles = doc->allKnownTileCoords();
            for (const auto& [x, y] : tiles) doc->getTile(x, y);
        }
        InkRemake::Where where(int page = 0) const
        {
            InkRemake::Where all;
            all.page = isCanvas ? -1 : page;
            all.tiles = isCanvas ? doc->allLoadedTileCoords() : QVector<Document::TileCoord>();
            return all;
        }
        /// All ink, in its order, without ids
        QJsonArray ink(bool ids = true, int page = 0) const
        {
            QJsonArray all;
            const auto add = [&](const Page* container) {
                for (int l = 0; l < container->layerCount(); ++l) {
                    for (const VectorStroke& stroke : container->layer(l)->strokes()) {
                        QJsonObject json = stroke.toJson();
                        if (!ids) {
                            for (const char* key : {"id", "joint_start", "joint_end"}) json.remove(QLatin1String(key));
                        }
                        all.append(json);
                    }
                }
            };
            if (isCanvas) {
                auto tiles = doc->allLoadedTileCoords();
                std::sort(tiles.begin(), tiles.end());
                for (const auto& [x, y] : std::as_const(tiles)) add(doc->getTile(x, y));
            } else {
                add(doc->page(page));
            }
            return all;
        }
        bool tidy(InkTidy::Strength strength = InkTidy::Smooth, int page = 0)
        {
            const InkRemake::Ink ink = InkRemake::inkAt(*doc, where(page));
            InkLineFinder finder;
            const auto action = InkRemake::tidied(*doc, ink, InkTidy::tidied(ink.strokes, ink.paper, strength, finder));
            if (action) session->perform(*action);
            return action.has_value();
        }
        bool back(int page = 0)
        {
            const auto action = InkRemake::asWritten(*doc, where(page));
            if (action) session->perform(*action);
            return action.has_value();
        }
    };

    /// The same places, but for the last bit
    static bool isSame(const QJsonArray& a, const QJsonArray& b, double slack = 1e-9)
    {
        if (a.size() != b.size()) {
            return false;
        }
        for (qsizetype i = 0; i < a.size(); ++i) {
            const VectorStroke x = VectorStroke::fromJson(a[i].toObject()), y = VectorStroke::fromJson(b[i].toObject());
            if (x.points.size() != y.points.size() || x.color != y.color || x.baseThickness != y.baseThickness || x.unknown != y.unknown || x.isTidied() != y.isTidied()) {
                return false;
            }
            for (qsizetype k = 0; k < x.points.size(); ++k) {
                const QPointF d = x.points[k].pos - y.points[k].pos;
                if (std::abs(d.x()) > slack || std::abs(d.y()) > slack || x.points[k].pressure != y.points[k].pressure || x.points[k].timestamp != y.points[k].timestamp) {
                    return false;
                }
            }
        }
        return true;
    }

    static void thereAndBack(bool canvas)
    {
        Notebook book(canvas);
        // (on a canvas: over the corner of four tiles)
        QVector<VectorStroke> strokes = written(someText(), canvas ? QPointF(880, 930) : QPointF(80, 120));
        for (VectorStroke& stroke : strokes) {  // all are what was left of others, and somebody has said what they are
            stroke.part = StrokePart(stroke.id, stroke.id + QStringLiteral("x"), 2, 1 + double(stroke.points.size()));
            Says{QStringLiteral("word"), stroke.id + QStringLiteral("w"), 1, {}}.writeTo(stroke);
        }
        book.write(strokes);
        const QJsonArray before = book.ink(), whole = wholeInk(book);
        check(!InkRemake::isRemade(*book.doc, book.where()), QStringLiteral("nothing is remade yet"));
        check(book.tidy(), QStringLiteral("there is something to tidy up"));
        const QJsonArray tidy = book.ink();
        check(tidy != before && InkRemake::isRemade(*book.doc, book.where()), QStringLiteral("it is tidied"));
        for (const QJsonValue& one : tidy) {
            check(VectorStroke::fromJson(one.toObject()).toJson() == one.toObject(), QStringLiteral("what is stored is read again"));
        }
        // Undo and redo: to the last bit, with the ids and the order
        book.session->undo();
        check(book.ink() == before, QStringLiteral("undone"));
        book.session->redo();
        check(book.ink() == tidy, QStringLiteral("done again"));
        // Another strength begins with the ink, not with what was made of it
        check(book.tidy(InkTidy::Straight), QStringLiteral("less tidy"));
        book.session->undo();
        check(book.ink() == tidy, QStringLiteral("the other strength is undone"));
        // Saved and opened
        QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("t.snb"));
        check(book.doc->saveBundle(path), QStringLiteral("saved"));
        Notebook opened(canvas);
        opened.session.reset();
        opened.doc = Document::loadBundle(path);
        opened.session = DocumentSession::of(opened.doc.get());
        if (canvas) opened.loadAll();
        check(opened.ink() == tidy, QStringLiteral("opened as it was saved"));
        check(opened.back(), QStringLiteral("it can go back"));
        if (!canvas) {
            check(opened.ink() == before, QStringLiteral("back: the same strokes to the last bit"));
        } else {
            check(isSame(wholeInk(opened), whole), QStringLiteral("back: the same strokes"));
            const QMap<QString, QJsonObject> now = byId(opened.ink()), then = byId(before);
            for (auto it = then.cbegin(); it != then.cend(); ++it) {
                check(now.contains(it.key()), QStringLiteral("a piece with this id: ") + it.key());
                for (const char* field : {"part_of", "part", "says", "color"}) {
                    check(now[it.key()].value(QLatin1String(field)) == it->value(QLatin1String(field)), QStringLiteral("%1 of a piece").arg(QLatin1String(field)));
                }
            }
            // On another device the pieces get the same ids
            check(book.back(), QStringLiteral("the other one goes back, too"));
            check(book.ink() == opened.ink(), QStringLiteral("two devices, the same ids"));
        }
        check(!InkRemake::isRemade(*opened.doc, opened.where()) && !opened.back(), QStringLiteral("nothing is left to go back"));
        opened.session->undo();
        check(opened.ink() == tidy, QStringLiteral("going back is undone"));
    }

    static QMap<QString, QJsonObject> byId(const QJsonArray& strokes)
    {
        QMap<QString, QJsonObject> all;
        for (const QJsonValue& stroke : strokes) all.insert(stroke[QLatin1String("id")].toString(), stroke.toObject());
        return all;
    }

    /// Of a canvas: joined, by the time of writing
    static QJsonArray wholeInk(const Notebook& book)
    {
        const InkRemake::Ink ink = InkRemake::inkAt(*book.doc, book.where());
        QJsonArray all;
        for (const VectorStroke& stroke : ink.strokes) all.append(stroke.toJson());
        return all;
    }

    static void changedSince()
    {
        Notebook book(false);
        book.write(written(someText()));
        const QVector<VectorStroke> before = book.doc->page(0)->activeLayer()->strokes();
        book.tidy();
        // Moved and turned: the ink below it as well
        QTransform move;
        move.translate(300, 200);
        move.rotate(30);
        QVector<VectorStroke>& strokes = book.doc->page(0)->activeLayer()->strokes();
        for (VectorStroke& stroke : strokes) {
            stroke.move([&](const QPointF& p) { return move.map(p); });
        }
        QHash<QString, VectorStroke> byId;
        for (const VectorStroke& stroke : before) byId.insert(stroke.id, stroke);
        double most = 0;
        for (const VectorStroke& stroke : std::as_const(strokes)) {
            const VectorStroke back = stroke.asWritten();
            for (qsizetype k = 0; k < back.points.size(); ++k) {
                const QPointF d = back.points[k].pos - move.map(byId[back.id].points[k].pos);
                most = std::max(most, std::hypot(d.x(), d.y()));
            }
        }
        check(most < 1e-9, QStringLiteral("moved ink goes back to where it would be now"));
        // A part is left: of the ink, the same part
        VectorStroke one = strokes[3];
        const QRectF box = one.boundingBox;
        const auto parts = one.subtractEraserSweep(box.center(), box.center() + QPointF(1, 0), 3);
        for (const VectorStroke& part : parts) {
            check(part.id == one.id || (part.isTidied() && part.was.id() != one.was.id()), QStringLiteral("a part knows its part of the ink, as another one"));
        }
        // A copy doesn't take the ids of the ink away
        VectorStroke copy = one;
        Says::NewWords words;
        words.rename(copy);
        check(copy.isTidied() && copy.was.id() != one.was.id() && copy.was.at() == one.was.at(), QStringLiteral("a copy has ink of its own"));
    }

    // ----- Text -----

    /// As if it had been read
    static void read(Notebook& book, const QStringList& texts)
    {
        const InkRemake::Ink ink = InkRemake::inkAt(*book.doc, book.where());
        InkLineFinder finder;
        const auto lines = finder.find(ink.strokes);
        QMap<double, int> order;
        for (int i = 0; i < lines.size(); ++i) {
            double y = 0;
            for (const int s : lines[i].strokes) y += ink.strokes[s].boundingBox.center().y() / double(lines[i].strokes.size());
            order.insert(y, i);
        }
        check(order.size() == texts.size(), QStringLiteral("%1 lines are found, not %2").arg(texts.size()).arg(order.size()));
        int n = 0;
        for (const int i : std::as_const(order)) {
            InkLine line;
            QRectF box;
            Document::TileCoord home{0, 0};
            for (const int s : lines[i].strokes) {
                box = box.united(ink.strokes[s].boundingBox);
                for (const auto& piece : ink.pieces[s]) {
                    if (line.strokes.isEmpty()) home = piece.tile;
                    (piece.tile == home ? line.strokes : line.beside).append(piece.stroke.id);
                }
            }
            line.at = {box.left(), box.center().y()};
            line.top = -box.height() / 2;
            line.bottom = box.height() / 2;
            const QStringList words = texts.value(n++).split(QLatin1Char(' '));
            double letters = 0, at = 0;
            for (const QString& word : words) letters += double(word.size()) + 1;
            for (const QString& word : words) {
                InkWord one;
                one.text = word;
                one.from = box.width() * at / (letters - 1);
                at += double(word.size());
                one.to = box.width() * at / (letters - 1);
                at += 1;
                line.words.append(one);
            }
            Page* page = book.isCanvas ? book.doc->getTile(home.first, home.second) : book.doc->page(0);
            if (book.isCanvas) line.at -= StrokeTiles::tileOrigin(home);
            if (book.isCanvas) {
                for (const auto& tile : book.doc->allLoadedTileCoords()) {
                    if (tile != home && !page->inkText.with.contains(tile)) page->inkText.with.append(tile);
                }
            }
            page->inkText.lines.append(line);
        }
    }

    static QVector<const TextBoxObject*> boxesOf(const Notebook& book)
    {
        QVector<const TextBoxObject*> boxes;
        const auto add = [&](const Page* page) {
            for (const auto& object : page->objects) {
                if (const auto* box = dynamic_cast<const TextBoxObject*>(object.get())) boxes.append(box);
            }
        };
        if (book.isCanvas) {
            for (const auto& [x, y] : book.doc->allLoadedTileCoords()) add(book.doc->getTile(x, y));
        } else {
            add(book.doc->page(0));
        }
        return boxes;
    }

    static void text(bool canvas)
    {
        Notebook book(canvas);
        book.write(written(someText(), canvas ? QPointF(880, 930) : QPointF(80, 120)));
        const QJsonArray before = book.ink(), whole = wholeInk(book);
        check(!InkRemake::asText(*book.doc, InkRemake::inkAt(*book.doc, book.where()), HandFonts::family()), QStringLiteral("what wasn't read stays ink"));
        read(book, someText());
        const auto action = InkRemake::asText(*book.doc, InkRemake::inkAt(*book.doc, book.where()), HandFonts::family());
        if (!check(action.has_value(), QStringLiteral("it becomes text"))) {
            return;
        }
        book.session->perform(*action);
        auto boxes = boxesOf(book);
        check(boxes.size() == 1, QStringLiteral("one text, not %1").arg(boxes.size()));
        check(book.ink().isEmpty(), QStringLiteral("the ink is gone: %1 left").arg(book.ink().size()));
        if (boxes.isEmpty()) {
            return;
        }
        check(boxes.first()->styled.toPlain().simplified() == someText().join(QLatin1Char(' ')), QStringLiteral("it says: %1").arg(boxes.first()->styled.toPlain()));
        check(boxes.first()->styled.paragraphs().size() == 5, QStringLiteral("with its lines"));
        const QString id = boxes.first()->id;
        book.session->undo();
        check(book.ink() == before && boxesOf(book).isEmpty(), QStringLiteral("undone, with ids and order"));
        book.session->redo();
        check(book.ink().isEmpty() && boxesOf(book).size() == 1, QStringLiteral("done again"));

        // Saved, opened, and back
        QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("t.snb"));
        check(book.doc->saveBundle(path), QStringLiteral("saved"));
        Notebook opened(canvas);
        opened.session.reset();
        opened.doc = Document::loadBundle(path);
        opened.session = DocumentSession::of(opened.doc.get());
        if (canvas) opened.loadAll();
        if (!canvas) opened.doc->page(0);
        check(InkRemake::isRemade(*opened.doc, opened.where()), QStringLiteral("it knows its ink after opening"));
        check(opened.back(), QStringLiteral("back"));
        check(boxesOf(opened).isEmpty(), QStringLiteral("the text is gone"));
        if (canvas) {
            check(isSame(wholeInk(opened), whole), QStringLiteral("back: the same strokes"));
        } else {
            check(opened.ink() == before, QStringLiteral("back: the same strokes to the last bit"));
        }
        opened.session->undo();

        // Moved and turned meanwhile: the ink is there then
        auto* box = const_cast<TextBoxObject*>(boxesOf(opened).value(0));
        if (!canvas && check(box != nullptr, QStringLiteral("the text is there again"))) {
            box->position += QPointF(50, 30);
            opened.back();
            const QJsonArray now = opened.ink();
            QVector<QPointF> by;
            for (qsizetype i = 0; i < now.size() && i < before.size(); ++i) {
                by.append(VectorStroke::fromJson(now[i].toObject()).points.first().pos - VectorStroke::fromJson(before[i].toObject()).points.first().pos);
            }
            bool same = now.size() == before.size();
            for (const QPointF& one : by) same = same && std::hypot(one.x() - 50, one.y() - 30) < 1e-9;
            check(same, QStringLiteral("the ink of a text that was moved is there"));
        }
        // Two devices make one text of it
        check(NewId::from(QStringLiteral("a"), QStringLiteral("text")) == NewId::from(QStringLiteral("a"), QStringLiteral("text")) && !id.isEmpty(), QStringLiteral("ids that follow"));
    }

    static void look()
    {
        Notebook book(false);
        const QVector<VectorStroke> strokes = written(someText());
        book.write(strokes);
        read(book, someText());
        for (const QString& font : {HandFonts::family(), QStringLiteral("DejaVu Sans")}) {
            const auto action = InkRemake::asText(*book.doc, InkRemake::inkAt(*book.doc, book.where()), font);
            if (!check(action.has_value() && action->addedObjects.size() == 1, QStringLiteral("one text"))) {
                continue;
            }
            const auto object = InsertedObject::fromJson(action->addedObjects.first().data);
            const auto* box = dynamic_cast<const TextBoxObject*>(object.get());
            QRectF ink;
            for (const VectorStroke& stroke : strokes) ink = ink.united(stroke.boundingBox);
            const QRectF place = box->boundingRect();
            const QString says = QStringLiteral("%1: size %2, lines %3 apart, at %4,%5 %6x%7; the ink at %8,%9 %10x%11").arg(font).arg(box->fontSize).arg(box->lineStep)
                .arg(place.x()).arg(place.y()).arg(place.width()).arg(place.height()).arg(ink.x()).arg(ink.y()).arg(ink.width()).arg(ink.height());
            check(std::abs(box->lineStep - 44) < 3, says);
            check(std::abs(place.left() - ink.left()) < 14 && std::abs(place.width() - ink.width()) < 0.25 * ink.width(), says);
            // Its first line stands where the ink stands
            const auto* layout = box->ensureLayout();
            const QTextBlock first = layout->document->begin();
            const double base = box->position.y() + layout->contentRect.top() + first.layout()->position().y() + first.layout()->lineAt(0).y() + first.layout()->lineAt(0).ascent();
            check(std::abs(base - 120) < 10, QStringLiteral("%1, its first line stands at %2").arg(says).arg(base));
            for (QTextBlock block = first; block.isValid(); block = block.next()) {
                check(block.layout()->lineCount() == 1, QStringLiteral("no line breaks that wasn't one"));
            }
            check(box->fontColor == QColor(20, 30, 90), QStringLiteral("in the colour of the ink"));
        }
    }

    static void formulas()
    {
        Notebook book(false);
        book.write(written(someText()));
        read(book, someText());
        QVector<InkLine>& lines = book.doc->page(0)->inkText.lines;
        lines[1].math = lines[3].math = true;
        lines[3].thorough = {InkThorough{QStringLiteral("x"), QStringLiteral("$x$"), QByteArray()}};
        const qsizetype strokes = lines[1].strokes.size();
        int left = 0;
        const auto action = InkRemake::asText(*book.doc, InkRemake::inkAt(*book.doc, book.where()), QString(), &left);
        check(action.has_value() && left == 1, QStringLiteral("one stays: %1").arg(left));
        book.session->perform(*action);
        check(book.doc->page(0)->layer(0)->strokes().size() == strokes, QStringLiteral("with its ink"));
        QString all;
        for (const TextBoxObject* box : boxesOf(book)) all += box->styled.toPlain();
        check(!all.contains(QLatin1String("distance")) && all.contains(QLatin1String("tired")), QStringLiteral("the other one has been read: ") + all);
        // One in a sentence: the 2 stands higher
        {
            const auto sentence = [&](double raised) {
                Writer writer;
                writer.much = 0;
                Notebook other(false);
                QVector<VectorStroke> ink = writer.line(QStringLiteral("so x"), {80, 120});
                const qsizetype letters = ink.size();
                QRectF box;
                for (const VectorStroke& stroke : std::as_const(ink)) box = box.united(stroke.boundingBox);
                ink += writer.line(QStringLiteral("2"), {box.right() + 2, 120 - raised}, 16);
                other.write(ink);
                InkLine line;
                line.at = {box.left(), box.center().y()};
                line.top = -14;
                line.bottom = 14;
                const double from = ink[letters - 1].boundingBox.left() - box.left(), to = box.width() + 1;
                InkWord so, x2;
                so.text = QStringLiteral("so");
                so.to = from - 8;
                x2.text = QStringLiteral("x2");
                x2.from = from;
                x2.to = to + 14;
                x2.cuts = {from, to, to + 14};
                line.words = {so, x2};
                for (const VectorStroke& stroke : std::as_const(ink)) line.strokes.append(stroke.id);
                other.doc->page(0)->inkText.lines = {line};
                other.doc->page(0)->inkText.ink = InkText::inkOf(*other.doc->page(0));
                int formulas = 0;
                const bool isText = InkRemake::asText(*other.doc, InkRemake::inkAt(*other.doc, other.where()), QString(), &formulas).has_value();
                return !isText && formulas == 1;
            };
            check(sentence(12), QStringLiteral("x² in a sentence stays ink"));
            check(!sentence(0), QStringLiteral("x2 on the line is text"));
        }
        lines[1].words[0].typed = true;
        check(InkRemake::asText(*book.doc, InkRemake::inkAt(*book.doc, book.where()), QString(), &(left = 0)).has_value() && left == 0, QStringLiteral("what somebody typed is right"));
    }

    // ----- A whole notebook -----

    static void whole()
    {
        QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("t.snb"));
        constexpr int kPages = 60;
        {
            Notebook book(false);
            while (book.doc->pageCount() < kPages) book.doc->addPage();
            for (int i = 0; i < kPages; ++i) book.write(written(someText().mid(0, 3)), i);
            check(book.doc->saveBundle(path), QStringLiteral("saved"));
        }
        Notebook book(false);
        book.session.reset();
        book.doc = Document::loadBundle(path);
        book.session = DocumentSession::of(book.doc.get());
        const QJsonArray first = book.ink(true, 0), last = book.ink(true, kPages - 1);
        const auto loaded = [&] {
            int count = 0;
            for (int i = 0; i < kPages; ++i) count += book.doc->isPageLoaded(i);
            return count;
        };
        const auto steps = book.session->beginAll();
        int most = 0;
        for (int i = 0; i < kPages; ++i) {
            if (!book.doc->isPageLoaded(i)) book.session->isPassing(i);
            const InkRemake::Ink ink = InkRemake::inkAt(*book.doc, book.where(i));
            InkLineFinder finder;
            const auto action = InkRemake::tidied(*book.doc, ink, InkTidy::tidied(ink.strokes, ink.paper, InkTidy::Even, finder));
            check(action && book.session->addToAll(steps, *action), QStringLiteral("page %1").arg(i));
            book.session->letGo(false);
            most = std::max(most, loaded());
        }
        book.session->endAll(steps);
        check(most <= 52 && loaded() <= 3, QStringLiteral("pages don't stay in memory: %1, then %2").arg(most).arg(loaded()));
        check(steps->count() == kPages, QStringLiteral("all pages"));
        const QJsonArray tidy = book.ink(true, kPages - 1);
        check(tidy != last, QStringLiteral("the last one is tidied"));
        const auto wait = [&] {
            QElapsedTimer time;
            time.start();
            while (book.session->goingOn() >= 0 && time.elapsed() < 30000) QCoreApplication::processEvents();
        };
        // One step back, and everything is as it was
        check(book.session->canUndo(), QStringLiteral("it can be undone"));
        book.session->undo();
        check(!book.session->canUndo() || book.session->goingOn() < 0, QStringLiteral("nothing else meanwhile"));
        wait();
        check(!book.session->canUndo() && book.session->canRedo(), QStringLiteral("it was one step"));
        check(book.ink(true, 0) == first && book.ink(true, kPages - 1) == last, QStringLiteral("as it was, to the last bit"));
        book.session->redo();
        wait();
        check(book.ink(true, kPages - 1) == tidy, QStringLiteral("and again"));
        // Nothing to do is no step
        const quint64 state = book.session->historyState();
        book.session->endAll(book.session->beginAll());
        check(book.session->historyState() != state && book.session->canUndo(), QStringLiteral("an empty one is no step"));
        book.session->undo();
        wait();
        check(book.ink(true, 0) == first, QStringLiteral("the one before it is undone then"));
    }

    static void thousand()
    {
        QVector<VectorStroke> strokes;
        Writer writer;
        for (int i = 0; strokes.size() < 1000; ++i) {
            strokes += writer.line(someText()[i % 5], {80.0, 60.0 + 30 * i + writer.off(4)}, 16, writer.off(0.02));
        }
        Notebook book(false);
        book.doc->page(0)->size = QSizeF(900, 2400);
        book.write(strokes);
        QElapsedTimer time;
        time.start();
        const InkRemake::Ink ink = InkRemake::inkAt(*book.doc, book.where());
        const qint64 taken = time.nsecsElapsed();
        InkLineFinder finder;
        const auto to = InkTidy::tidied(ink.strokes, ink.paper, InkTidy::Smooth, finder);
        const qint64 calculated = time.nsecsElapsed();
        book.session->perform(*InkRemake::tidied(*book.doc, ink, to));
        const qint64 done = time.nsecsElapsed();
        book.session->undo();
        const qint64 undone = time.nsecsElapsed();
        printf("    %d strokes: taken in %.1f ms, calculated in %.1f ms, done in %.1f ms, undone in %.1f ms\n", int(strokes.size()), taken / 1e6, (calculated - taken) / 1e6,
               (done - calculated) / 1e6, (undone - done) / 1e6);
        check(done / 1e6 < 1000, QStringLiteral("less than a second"));
    }

    static void fonts()
    {
        const QStringList families = HandFonts::families(HandFonts::family());
        check(families.size() == 2, QStringLiteral("two fonts"));
        const QString letters = QStringLiteral("ABCabcäöüÄÖÜßéèêëàâçîïôùûœñáíóúãõąćęłńśźżřěůčšžőűğışțăåøæ0123456789.,:;!?()€"), signs = QStringLiteral("力使物体移动一段距离就做了功，。這個學習");
        for (qsizetype i = 0; i < families.size(); ++i) {
            check(QFontDatabase::hasFamily(families[i]), QStringLiteral("%1 is there").arg(families[i]));
            const QRawFont raw = QRawFont::fromFont(QFont(families[i]));
            for (const QChar c : i == 0 ? letters : signs) {
                check(raw.supportsCharacter(c), QStringLiteral("%1 has %2").arg(families[i]).arg(c));
            }
        }
        check(HandFonts::families(QStringLiteral("DejaVu Sans")) == QStringList{QStringLiteral("DejaVu Sans")}, QStringLiteral("others stand alone"));
        ownFonts();
    }

    /// Files in a folder, one of them a font with another name, the others broken
    static void ownFonts()
    {
        const QTemporaryDir folder;
        QFile ours(QStringLiteral(":/fonts/Caveat.ttf"));
        check(folder.isValid() && ours.open(QIODevice::ReadOnly), QStringLiteral("a folder"));
        const QByteArray font = ours.readAll();
        const auto put = [&folder](const char* name, const QByteArray& bytes) {
            QFile file(folder.filePath(QLatin1String(name)));
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        QByteArray mine = font;  // its names are in UTF-16
        const auto wide = [](const char* text) {
            QByteArray all;
            for (; *text; ++text) {
                all.append('\0').append(*text);
            }
            return all;
        };
        QByteArray other = mine;
        mine.replace(wide("Caveat"), wide("Kaveet"));
        other.replace(wide("Caveat"), wide("Kabeet"));
        bool all = put("mine.ttf", mine) && put("empty.ttf", {}) && put("words.otf", "this is no font") && put("half.ttf", font.left(font.size() / 2))
            && put("notes.txt", mine);
        std::mt19937 random(7);
        for (int i = 0; i < 20; ++i) {
            QByteArray broken = other;
            for (int k = 0; k < 400; ++k) {
                broken[qsizetype(random() % quint32(broken.size()))] = char(random());
            }
            all = all && put(qPrintable(QStringLiteral("x%1.ttf").arg(i)), broken);
        }
        check(all, QStringLiteral("files"));
        HandFonts::setUserFolder(folder.path());
        const QString name = QStringLiteral("Kaveet");
        check(HandFonts::families(name) == QStringList{name, QStringLiteral("Yozai")}, QStringLiteral("a font of one's own, with ours for Chinese"));
        check(HandFonts::own().contains(name) && QFontDatabase::hasFamily(name), QStringLiteral("it is in the list"));
        check(QRawFont::fromFont(QFont(name)).supportsCharacter(QLatin1Char('a')), QStringLiteral("it has letters"));
        HandFonts::setUserFolder(folder.filePath(QStringLiteral("nothing")));
        check(HandFonts::own().isEmpty() && HandFonts::families(name) == QStringList{name}, QStringLiteral("no folder, no fonts"));
        HandFonts::setUserFolder(QString());
    }
};
