#pragma once

// ============================================================================
// MergeTests - an example for each rule of merging
// ============================================================================
// Run with: speedynote --test-merge (debug-output builds)
//
// The rules are the table in docs/2.0_rework/06_SYNC.md, in the same order. Each
// notebook is merged both ways, which has to give the same bytes. MergeRandomTests
// has everything at once, at random.
// ============================================================================

#include "MergeRules.h"
#include "NotebookMerge.h"

#include "../core/MarkdownNote.h"
#include "../core/NotebookHistory.h"
#include "../core/RandomEdits.h"
#include "../ocr/InkRemake.h"
#include "../strokes/Says.h"

#include <QDebug>
#include <QTemporaryDir>

#include <functional>
#include <optional>

class MergeTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; void (*fn)(); };
        const Test tests[] = {
            {"which version knows which", testRelations},
            {"one order out of two", testOrder},
            {"only one of them changed: its files, to the byte", testOnlyOne},
            {"strokes: new, deleted, recoloured", testStrokes},
            {"what was typed for ink", testSays},
            {"ink that was tidied", tidied},
            {"a stroke erased in two places", testParts},
            {"pieces that don't say where they come from", testOldPieces},
            {"brought back by undo", testUndo},
            {"objects: moved, resized, changed, deleted", testObjects},
            {"objects that both changed", testConflicts},
            {"an object moved to different pages", testElsewhere},
            {"pages: new, moved, deleted", testPages},
            {"page settings", testPageSettings},
            {"layers of a page", testLayers},
            {"layers of a canvas", testCanvasLayers},
            {"a stroke across tiles, and an empty tile", testTiles},
            {"settings of the notebook", testNotebook},
            {"text notes", testNotes},
            {"pictures and other files", testFiles},
            {"PDF pages, and pages whose file is late", testPdf},
            {"things that only a newer version knows", testFuture},
            {"apart for longer than deletions are noted", testLongApart},
            {"with an earlier version", testBase},
            {"one file from a sync program", testOneFile},
            {"notebooks that can't be merged", testErrors},
            {"what was there is in the history", testHistory},
        };
        int failed = 0;
        for (const Test& t : tests) {
            s_failures = 0;
            t.fn();
            qInfo().noquote() << (s_failures == 0 ? "  PASS" : "  FAIL") << t.name;
            failed += s_failures > 0;
        }
        qInfo().noquote() << QStringLiteral("=== Results: %1 failed ===").arg(failed);
        return failed == 0;
    }

protected:  // SyncTests and ServerSyncTests use the same words
    static inline int s_failures = 0;
    static bool check(bool condition, const QString& what)
    {
        if (!condition) {
            ++s_failures;
            qWarning().noquote() << "    check failed:" << what;
        }
        return condition;
    }

    using Change = std::function<void(Document&)>;

    /// A notebook that two devices have.
    /// Ink that both tidied is there once, and so is what was recoloured meanwhile (OCR Phase 6)
    static void tidied()
    {
        const auto tidy = [](Document& doc, double by) {
            InkRemake::Where where;
            where.page = 0;
            const InkRemake::Ink ink = InkRemake::inkAt(doc, where);
            QVector<QVector<QPointF>> to;
            for (const VectorStroke& stroke : ink.strokes) {
                to.append(QVector<QPointF>());
                for (const StrokePoint& point : stroke.points) to.last().append(point.pos + QPointF(0, by));
            }
            DocumentSession::of(&doc)->perform(*InkRemake::tidied(doc, ink, to));
        };
        const auto write = [](Document& doc) {
            for (int i = 0; i < 3; ++i) {
                VectorStroke stroke;
                stroke.id = QStringLiteral("s%1").arg(i);
                for (int k = 0; k < 5; ++k) {
                    StrokePoint point;
                    point.pos = {100.0 * i + 10 * k, 50.0 + k};
                    stroke.points.append(point);
                }
                stroke.updateBoundingBox();
                doc.page(0)->activeLayer()->addStroke(stroke);
            }
            doc.markPageDirty(0);
        };
        const auto strokes = [](const Two& two) { return two.page()["layers"].toArray().at(0)["strokes"].toArray(); };
        Two both(write);
        both.change(0, [&](Document& doc) { tidy(doc, 7); });
        both.change(1, [&](Document& doc) { tidy(doc, 9); });
        both.merge();
        check(strokes(both).size() == 3, QStringLiteral("tidied by both: %1 strokes").arg(strokes(both).size()));
        Two one(write);
        one.change(0, [&](Document& doc) { tidy(doc, 7); });
        one.change(1, [&](Document& doc) {
            UndoAction action;
            action.type = UndoAction::RecolorStrokes;
            doc.page(0)->activeLayer()->strokes()[1].color = Qt::red;
            doc.markPageDirty(0);
        });
        one.merge();
        const QJsonArray left = strokes(one);
        int red = 0, tidied = 0;
        for (const QJsonValue& stroke : left) {
            red += stroke["color"].toString() == QLatin1String("#ffff0000");
            tidied += stroke.toObject().contains(QLatin1String("was"));
        }
        check(left.size() == 3 && tidied == 3 && red == 1, QStringLiteral("tidied by one, recoloured by the other: %1 strokes, %2 tidied, %3 red").arg(left.size()).arg(tidied).arg(red));
        // Back to the ink on one device, another colour on the other: the ink, in that colour
        Two back([&](Document& doc) { write(doc); tidy(doc, 7); });
        back.change(0, [&](Document& doc) {
            InkRemake::Where where;
            where.page = 0;
            DocumentSession::of(&doc)->perform(*InkRemake::asWritten(doc, where));
        });
        back.change(1, [&](Document& doc) {
            doc.page(0)->activeLayer()->strokes()[1].color = Qt::red;
            doc.markPageDirty(0);
        });
        back.merge();
        const QJsonArray ink = strokes(back);
        red = tidied = 0;
        for (const QJsonValue& stroke : ink) {
            red += stroke["color"].toString() == QLatin1String("#ffff0000");
            tidied += stroke.toObject().contains(QLatin1String("was"));
        }
        check(ink.size() == 3 && tidied == 0 && red == 1, QStringLiteral("back on one, recoloured on the other: %1 strokes, %2 tidied, %3 red").arg(ink.size()).arg(tidied).arg(red));
    }

    struct Two {
        QTemporaryDir dir;
        NotebookCopies copies;
        Merge::Report report;

        explicit Two(const Change& before, bool canvas = false)
            : copies(dir.path(), 1, canvas, 0, 0)
        {
            change(-1, before);
            BundleSave::copyFolder(path(-1), path(0));
            BundleSave::copyFolder(path(-1), path(1));
        }
        QString path(int i) const { return copies.path(i); }
        QString file(int i, const QString& name) const { return path(i) + QLatin1Char('/') + name; }

        void change(int i, const Change& what)
        {
            copies.on(i, [&] {
                const std::unique_ptr<Document> doc = Document::loadBundle(path(i));
                check(doc != nullptr, QStringLiteral("opened"));
                if (!doc) return;
                what(*doc);
                check(doc->saveBundle(path(i)), QStringLiteral("saved"));
            });
        }
        void changeFile(int i, const QString& name, const std::function<void(QJsonObject&)>& what)
        {
            QJsonObject json = NotebookContents::json(file(i, name));
            what(json);
            write(file(i, name), QJsonDocument(json).toJson(QJsonDocument::Compact));
        }

        /// Both ways. Then both have the result.
        NotebookContents merge(const Merge::Earlier& earlier = {})
        {
            Merge::Result a, b;
            copies.on(0, [&] {
                a = Merge::merge(Merge::Copy::of(path(0)), Merge::Copy::of(path(1)), earlier);
                b = Merge::merge(Merge::Copy::of(path(1)), Merge::Copy::of(path(0)), earlier);
            });
            report = a.report;
            check(a.ok() && b.ok(), QStringLiteral("can be merged"));
            copies.on(0, [&] { check(a.applyTo(path(0)), QStringLiteral("written")); });
            copies.on(1, [&] { check(b.applyTo(path(1)), QStringLiteral("written")); });
            check(all(path(0)) == all(path(1)), QStringLiteral("the same for both"));
            const NotebookContents contents = NotebookContents::read(path(0));
            check(contents.problems.isEmpty(), contents.problems.join(QStringLiteral(", ")));
            copies.on(0, [&] {
                check(Merge::merge(Merge::Copy::of(path(0)), Merge::Copy::of(path(1))).changesNothing(), QStringLiteral("nothing left to do"));
                check(Document::loadBundle(path(0)) != nullptr, QStringLiteral("can be opened"));
            });
            return contents;
        }
        QJsonObject page(int index = 0) const
        {
            const NotebookContents contents = NotebookContents::read(path(0));
            const QString id = contents.places.value(index);
            return NotebookContents::json(file(0, (id.contains(QLatin1Char(',')) ? QStringLiteral("tiles/") : QStringLiteral("pages/")) + id + QStringLiteral(".json")));
        }
        QJsonObject main() const { return NotebookContents::json(file(0, QStringLiteral("notebook.json"))); }
    };

    static void write(const QString& path, const QByteArray& data)
    {
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), QStringLiteral("wrote ") + path);
    }
    static QByteArray read(const QString& path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    static QMap<QString, QByteArray> all(const QString& path)
    {
        QMap<QString, QByteArray> data;
        const Merge::Copy copy = Merge::Copy::of(path);
        for (auto it = copy.files.cbegin(); it != copy.files.cend(); ++it) data.insert(it.key(), read(it.value()));
        return data;
    }

    // ===== Changes =====

    static VectorStroke line(const QString& id, double y, int points = 11, double x = 100)
    {
        VectorStroke stroke;
        stroke.id = id;
        stroke.color = Qt::black;
        stroke.baseThickness = 3;
        for (int i = 0; i < points; ++i) {
            StrokePoint point;
            point.pos = QPointF(x + 20 * i, y);
            point.pressure = 0.5;
            point.timestamp = 1000 + i;
            stroke.points.append(point);
        }
        stroke.updateBoundingBox();
        return stroke;
    }
    static void draw(Document& doc, const QString& id, double y, int page = 0, int layer = 0)
    {
        doc.page(page)->layer(layer)->addStroke(line(id, y));
        doc.markPageDirty(page);
    }
    static VectorStroke* stroke(Page& page, const QString& id)
    {
        for (int l = 0; l < page.layerCount(); ++l) {
            for (VectorStroke& s : page.layer(l)->strokes()) {
                if (s.id == id) return &s;
            }
        }
        return nullptr;
    }
    static void erase(Document& doc, const QString& id, int page = 0)
    {
        for (int l = 0; l < doc.page(page)->layerCount(); ++l) doc.page(page)->layer(l)->removeStroke(id);
        doc.markPageDirty(page);
    }
    /// The part between these x, of a line.
    static void erasePart(Document& doc, const QString& id, double from, double to)
    {
        Page& page = *doc.page(0);
        const VectorStroke whole = *stroke(page, id);
        const QVector<VectorStroke> left = whole.subtractEraserSweep({from, whole.points[0].pos.y()}, {to, whole.points[0].pos.y()}, 1);
        erase(doc, id);
        for (const VectorStroke& piece : left) page.layer(0)->addStroke(piece);
    }
    static void recolour(Document& doc, const QString& id, const QColor& color)
    {
        stroke(*doc.page(0), id)->color = color;
        doc.markPageDirty(0);
    }
    static void type(Document& doc, const QString& id, const QString& text, int page = 0)
    {
        auto box = std::make_unique<TextBoxObject>();
        box->id = id;
        box->text = text;
        box->position = QPointF(50, 60);
        box->size = QSizeF(100, 30);
        doc.page(page)->addObject(std::move(box));
        doc.markPageDirty(page);
    }
    static TextBoxObject* box(Document& doc, const QString& id, int page = 0)
    {
        doc.markPageDirty(page);
        return dynamic_cast<TextBoxObject*>(doc.page(page)->objectById(id));
    }

    // ===== Looking =====

    static QStringList strokes(const NotebookContents& contents)
    {
        QStringList ids;
        for (auto it = contents.items.cbegin(); it != contents.items.cend(); ++it) {
            if (it->kind == QLatin1String("stroke")) ids << it.key();
        }
        return ids;
    }
    static QJsonObject object(const QJsonObject& page, const QString& id)
    {
        for (const auto& value : page.value(QLatin1String("objects")).toArray()) {
            if (value.toObject().value(QLatin1String("id")).toString() == id) return value.toObject();
        }
        return {};
    }
    static QStringList texts(const QJsonObject& page)
    {
        QStringList list;
        for (const auto& value : page.value(QLatin1String("objects")).toArray()) list << value.toObject().value(QLatin1String("text")).toString();
        list.sort();
        return list;
    }
    static QStringList layerNames(const QJsonObject& json)
    {
        QStringList names;
        for (const auto& layer : json.value(QLatin1String("layers")).toArray()) names << layer.toObject().value(QLatin1String("name")).toString();
        return names;
    }
    static bool about(double a, double b) { return std::abs(a - b) < 0.5; }

    // ===== The rules =====

    static void testRelations()
    {
        const auto version = [](qint64 number, const char* by, const char* at, QList<Revision::Row> known) {
            return Revision{number, QLatin1String(by), QLatin1String(at), known};
        };
        const Revision base = version(1, "a", "1", {{"a", "1", "1"}});
        const Revision a = version(3, "a", "3", {{"a", "1", "3"}});
        const Revision b = version(2, "b", "2", {{"a", "1", "1"}, {"b", "2", "2"}});
        using Merge::Relation;
        check(Merge::relation(a, base) == Relation::First && Merge::relation(base, b) == Relation::Second, "one after the other");
        check(Merge::relation(a, b) == Relation::Concurrent, "without knowing of each other");
        check(Merge::relation(a, a) == Relation::Same, "the same");
        check(Merge::lastCommon(a, b) == QLatin1String("1"), "what both know");
        const Revision both = Revision::merged(a, b, "x");
        const Revision again = Revision::merged(b, a, "x");
        check(both.by == again.by && both.at == again.at && both.number == 4, "a merge is the same for both");
        check(Merge::relation(both, a) == Relation::First && Merge::relation(b, both) == Relation::Second, "and knows both");
        check(Revision::merged(a, b, "y").by != both.by, "another result is another version");
        check(Merge::relation({}, a) == Relation::Second, "a file from before anybody took note is older");
    }

    static void testOrder()
    {
        const auto order = [](const QString& a, const QString& b, bool leadingIsB) {
            return Merge::mergeOrder(a.split(QLatin1Char(' ')), b.split(QLatin1Char(' ')), leadingIsB,
                                     [](const QString& id) { return id; }).join(QLatin1Char(' '));
        };
        check(order("1 2 3", "1 x 2 3", true) == QLatin1String("1 x 2 3"), "new in one");
        check(order("1 b 2", "1 a 2", true) == QLatin1String("1 a b 2") && order("1 a 2", "1 b 2", true) == QLatin1String("1 a b 2"),
              "new in both, in the same place");
        check(order("1 z a 2", "1 b 2", true) == QLatin1String("1 b z a 2"), "nothing overtakes what was before it");
        check(order("3 1 2", "1 n 2 3", false) == QLatin1String("3 1 n 2"), "what is new goes along with what it followed");
    }

    static void testOnlyOne()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 100, 1); });
        two.change(1, [](Document& doc) { draw(doc, "new", 200); doc.addPage(); });
        const QMap<QString, QByteArray> theirs = all(two.path(1));
        two.merge();
        check(all(two.path(0)) == theirs, "as the one that changed it has it");
        check(two.report.merged == 0 && !two.report.isNotable(), "nothing to tell");
    }

    static void testStrokes()
    {
        Two two([](Document& doc) {
            for (const char* id : {"stays", "deleted", "red", "red and deleted", "two colours", "both deleted"}) {
                draw(doc, QLatin1String(id), 100);
            }
        });
        two.change(0, [](Document& doc) {
            draw(doc, "of a", 200);
            erase(doc, "deleted");
            erase(doc, "red and deleted");
            erase(doc, "both deleted");
            recolour(doc, "two colours", Qt::green);
        });
        two.change(1, [](Document& doc) {
            draw(doc, "of b", 300);
            erase(doc, "both deleted");
            recolour(doc, "red", Qt::red);
            recolour(doc, "red and deleted", Qt::red);
            recolour(doc, "two colours", Qt::blue);
        });
        const NotebookContents merged = two.merge();
        check(strokes(merged) == QStringList({"of a", "of b", "red", "red and deleted", "stays", "two colours"}), strokes(merged).join(", "));
        two.change(0, [](Document& doc) {
            check(stroke(*doc.page(0), "red")->color == QColor(Qt::red), "the new colour");
            check(stroke(*doc.page(0), "two colours")->color == QColor(Qt::blue), "the later colour");
            QStringList order;
            for (const VectorStroke& s : doc.page(0)->layer(0)->strokes()) order << s.id;
            check(order.indexOf("stays") == 0 && order.last() == QLatin1String("of b"), "in the order they were drawn: " + order.join(", "));
        });
    }

    static void say(Document& doc, const QStringList& ids, const QString& text)
    {
        const Says says{text, NewId::make(), int(ids.size())};
        for (const QString& id : ids) {
            says.writeTo(*stroke(*doc.page(0), id));
        }
        doc.markPageDirty(0);
    }
    static void testSays()
    {
        Two two([](Document& doc) {
            for (const char* id : {"a", "b", "c", "d", "e", "f"}) {
                draw(doc, QLatin1String(id), 100);
            }
            say(doc, {"e"}, "before");
        });
        two.change(0, [](Document& doc) {
            say(doc, {"a"}, "first");
            say(doc, {"c", "d"}, "earlier");
            recolour(doc, "b", Qt::red);
            say(doc, {"f"}, "typed");
        });
        two.change(1, [](Document& doc) {
            say(doc, {"b"}, "second");
            say(doc, {"c", "d"}, "later");
            say(doc, {"e"}, "after");
            recolour(doc, "a", Qt::blue);
            erase(doc, "f");
        });
        check(strokes(two.merge()) == QStringList({"a", "b", "c", "d", "e", "f"}), "a stroke that was typed for stays");
        two.change(0, [](Document& doc) {
            const auto text = [&](const char* id) { return Says::of(*stroke(*doc.page(0), id)).text; };
            check(text("a") == QLatin1String("first") && text("b") == QLatin1String("second"), "each has what was typed on one of the devices");
            check(stroke(*doc.page(0), "a")->color == QColor(Qt::blue) && stroke(*doc.page(0), "b")->color == QColor(Qt::red), "with the colour of the other");
            check(text("c") == QLatin1String("later") && text("d") == QLatin1String("later"), "the later text");
            check(text("e") == QLatin1String("after") && text("f") == QLatin1String("typed"), "instead of what was there");
        });
    }

    static void testParts()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); draw(doc, "all", 200); });  // x from 100 to 300
        two.change(0, [](Document& doc) { erasePart(doc, "s", 90, 150); erasePart(doc, "all", 90, 200); });
        two.change(1, [](Document& doc) { erasePart(doc, "s", 220, 310); erasePart(doc, "all", 200, 310); });
        const NotebookContents merged = two.merge();
        check(merged.items.size() == 1, QStringLiteral("one piece is left: %1").arg(merged.items.size()));
        two.change(1, [](Document& doc) {
            const VectorStroke& left = doc.page(0)->layer(0)->strokes().first();
            check(about(left.points.first().pos.x(), 151) && about(left.points.last().pos.x(), 219), "the middle");
            check(left.part.isOf(left.id) && left.part.of() == QLatin1String("s"), "and it says of which stroke");
            erasePart(doc, left.id, 180, 190);
        });
        check(two.merge().items.size() == 2, "and it goes on");

        // Everything erased by one, a part by the other
        Two gone([](Document& doc) { draw(doc, "s", 100); });
        gone.change(0, [](Document& doc) { erase(doc, "s"); });
        gone.change(1, [](Document& doc) { erasePart(doc, "s", 90, 150); });
        check(gone.merge().items.isEmpty(), "erased is erased");

        // A colour and a cut
        Two cut([](Document& doc) { draw(doc, "s", 100); });
        cut.change(0, [](Document& doc) { recolour(doc, "s", Qt::red); });
        cut.change(1, [](Document& doc) { erasePart(doc, "s", 150, 160); });
        check(cut.merge().items.size() == 2, "cut");
        cut.change(0, [](Document& doc) {
            for (const VectorStroke& s : doc.page(0)->layer(0)->strokes()) check(s.color == QColor(Qt::red), "both pieces have the colour");
        });
    }

    static void testOldPieces()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(0, [](Document& doc) { erasePart(doc, "s", 90, 150); });
        two.change(1, [](Document& doc) { erasePart(doc, "s", 220, 310); });
        const QString page = QStringLiteral("pages/") + NotebookContents::read(two.path(0)).places.first() + QStringLiteral(".json");
        for (const int i : {0, 1}) {
            two.changeFile(i, page, [](QJsonObject& json) {
                QJsonArray layers = json["layers"].toArray();
                QJsonObject layer = layers[0].toObject();
                QJsonArray list = layer["strokes"].toArray();
                for (auto value : list) {
                    QJsonObject s = value.toObject();
                    s.remove("part_of");
                    s.remove("part");
                    value = s;
                }
                layer["strokes"] = list;
                layers[0] = layer;
                json["layers"] = layers;
            });
        }
        check(two.merge().items.size() == 2, "nothing is lost: both pieces stay");
    }

    static void testUndo()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); type(doc, "t", "text"); });
        // The other one hears of the deletion before it is undone
        two.copies.on(0, [&] {
            const std::unique_ptr<Document> doc = Document::loadBundle(two.path(0));
            const VectorStroke kept = *stroke(*doc->page(0), "s");
            erase(*doc, "s");
            check(doc->saveBundle(two.path(0)), "saved");
            two.copies.on(1, [&] {
                const auto result = Merge::merge(Merge::Copy::of(two.path(1)), Merge::Copy::of(two.path(0)));
                check(result.applyTo(two.path(1)) && !NotebookContents::read(two.path(1)).items.contains("s"), "deleted there as well");
            });
            doc->page(0)->layer(0)->addStroke(kept);
            doc->markPageDirty(0);
            check(doc->saveBundle(two.path(0)), "saved");
        });
        two.change(1, [](Document& doc) { draw(doc, "of b", 200); });
        check(strokes(two.merge()) == QStringList({"of b", "s"}), "back for both");
    }

    static void testObjects()
    {
        Two two([](Document& doc) {
            for (const char* id : {"apart", "deleted", "moved and deleted", "moved twice"}) type(doc, QLatin1String(id), QLatin1String(id));
        });
        two.change(0, [](Document& doc) {
            box(doc, "apart")->position = QPointF(500, 600);
            box(doc, "moved twice")->position = QPointF(10, 10);
            doc.page(0)->removeObject("deleted");
            doc.page(0)->removeObject("moved and deleted");
        });
        two.change(1, [](Document& doc) {
            box(doc, "apart")->text = "changed";
            box(doc, "apart")->size = QSizeF(300, 40);
            box(doc, "moved twice")->position = QPointF(20, 20);
            box(doc, "moved and deleted")->position = QPointF(30, 30);
        });
        const NotebookContents merged = two.merge();
        check(merged.items.size() == 3, QStringLiteral("three objects, not %1").arg(merged.items.size()));
        const QJsonObject apart = object(two.page(), "apart");
        check(apart["x"].toDouble() == 500 && apart["text"].toString() == QLatin1String("changed") && apart["width"].toDouble() == 300,
              "moved by one, changed and resized by the other");
        check(object(two.page(), "moved twice")["x"].toDouble() == 20, "the later place");
        check(!object(two.page(), "moved and deleted").isEmpty(), "changed counts more than deleted");
        check(!two.report.isNotable(), "nothing to tell");
    }

    static void testConflicts()
    {
        Two two([](Document& doc) { type(doc, "t", "before"); });
        two.change(0, [](Document& doc) { box(doc, "t")->text = "of a"; });
        two.change(1, [](Document& doc) { box(doc, "t")->text = "of b"; });
        NotebookContents merged = two.merge();
        check(texts(two.page()) == QStringList({"of a", "of b"}) && two.report.conflictCopies == 1, "both texts: " + texts(two.page()).join(", "));
        check(object(two.page(), "t")["text"].toString() == QLatin1String("of b"), "the later one keeps its place");
        // The user deletes one of them, and that is that
        two.change(1, [&](Document& doc) {
            for (const auto& object : doc.page(0)->objects) {
                if (object->id != QLatin1String("t")) {
                    doc.page(0)->removeObject(object->id);
                    break;
                }
            }
            doc.markPageDirty(0);
        });
        two.change(0, [](Document& doc) { draw(doc, "s", 100); });
        two.merge();
        check(texts(two.page()) == QStringList({"of b"}), "the copy stays deleted");

        // Only what it looks like, on both sides
        const auto look = [](Document& doc, const QColor& color, const QString& words = QStringLiteral("same words")) {
            box(doc, "t")->setStyled(StyledText::fromPlain(words).changed([&](TextPiece& piece) { piece.color = color; }));
        };
        Two styled([&](Document& doc) { type(doc, "t", ""); look(doc, Qt::black); });
        styled.change(0, [&](Document& doc) { look(doc, Qt::red); });
        styled.merge();
        check(object(styled.page(), "t")["styled"].toObject()["paragraphs"].toArray().at(0)["pieces"].toArray().at(0)["color"].toString() == QLatin1String("#ffff0000"), "a colour from the other device");
        styled.change(0, [&](Document& doc) { look(doc, Qt::blue); });
        styled.change(1, [&](Document& doc) { look(doc, Qt::green); });
        styled.merge();
        check(texts(styled.page()).size() == 1 && styled.report.conflictCopies == 0, "two colours: the later one, no words are lost");
        styled.change(0, [&](Document& doc) { look(doc, Qt::blue, "one"); });
        styled.change(1, [&](Document& doc) { look(doc, Qt::green, "other"); });
        styled.merge();
        bool whole = styled.report.conflictCopies == 1;
        for (const QJsonValue& value : styled.page()["objects"].toArray()) {
            TextBoxObject read;
            read.loadFromJson(value.toObject());
            whole = whole && !read.styled.isNull() && read.styled.paragraphs().first().pieces.first().color == (read.text == "one" ? QColor(Qt::blue) : QColor(Qt::green));
        }
        check(texts(styled.page()) == QStringList({"one", "other"}) && whole, "other words: both stay, each with its colours");

        // The same change is no conflict
        Two same([](Document& doc) { type(doc, "t", "before"); });
        for (const int i : {0, 1}) same.change(i, [](Document& doc) { box(doc, "t")->text = "after"; });
        same.merge();
        check(texts(same.page()) == QStringList({"after"}), "both wrote the same");
    }

    static void testElsewhere()
    {
        Two two([](Document& doc) { type(doc, "t", "text"); });
        const auto moveTo = [](Document& doc, int page) {
            std::unique_ptr<InsertedObject> object = doc.page(0)->extractObject("t");
            doc.page(page)->addObject(std::move(object));
            doc.markPageDirty(0);
            doc.markPageDirty(page);
        };
        two.change(0, [&](Document& doc) { moveTo(doc, 1); });
        two.change(1, [&](Document& doc) { moveTo(doc, 2); });
        NotebookContents merged = two.merge();
        check(merged.items.size() == 1 && merged.items.value("t").place == merged.places[2], "there once, where it was moved last");
        two.change(0, [&](Document& doc) { box(doc, "t", 2)->text = "changed"; });
        two.change(1, [&](Document& doc) {
            std::unique_ptr<InsertedObject> object = doc.page(2)->extractObject("t");
            doc.page(0)->addObject(std::move(object));
            doc.markPageDirty(0);
            doc.markPageDirty(2);
        });
        merged = two.merge();
        check(merged.items.value("t").place == merged.places[0], "moved by one");
        check(object(two.page(0), "t")["text"].toString() == QLatin1String("changed"), "and changed by the other");
    }

    static void testPages()
    {
        const auto drawOnAll = [](Document& doc) {
            for (int i = 0; i < doc.pageCount(); ++i) draw(doc, QStringLiteral("s%1").arg(i), 100, i);
        };
        Two two(drawOnAll);
        const QStringList before = NotebookContents::read(two.path(0)).places;
        // One adds and moves, the other adds
        two.change(0, [](Document& doc) { doc.insertPage(1); doc.movePage(4, 0); });
        two.change(1, [](Document& doc) { doc.insertPage(3); });
        const QString ofA = NotebookContents::read(two.path(0)).places[2];
        const QString ofB = NotebookContents::read(two.path(1)).places[3];
        NotebookContents merged = two.merge();
        check(merged.places == QStringList({before[3], before[0], ofA, before[1], before[2], ofB}), "one moved: its order, new ones in their places");
        check(!two.report.orderChosen, "nobody has to be told");

        // Both move
        two.change(0, [](Document& doc) { doc.movePage(0, 5); });
        two.change(1, [](Document& doc) { doc.movePage(1, 0); });
        merged = two.merge();
        check(merged.places == QStringList({before[0], before[3], ofA, before[1], before[2], ofB}), "both moved: the later order");
        check(two.report.orderChosen && two.report.isNotable(), "and that is said");

        // Deleted
        Two gone(drawOnAll);
        gone.change(0, [](Document& doc) { doc.removePage(2); doc.removePage(1); });
        gone.change(1, [](Document& doc) { draw(doc, "new", 300, 2); });
        merged = gone.merge();
        check(merged.places == QStringList({before[0], before[2], before[3]}), "deleted, unless the other one drew there");
        check(gone.report.keptPages == 1 && merged.items.contains("new") && merged.items.contains("s2"), "with all that was on it");
        check(!QFile::exists(gone.file(1, QStringLiteral("pages/%1.json").arg(before[1]))), "the file goes too");

        // Each deletes what the other one keeps
        Two none(drawOnAll);
        none.change(0, [](Document& doc) { doc.removePage(0); doc.removePage(0); });
        none.change(1, [](Document& doc) { doc.removePage(2); doc.removePage(2); });
        check(none.merge().places.size() == 1, "a notebook has a page");
    }

    static void testPageSettings()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(0, [](Document& doc) {
            doc.page(0)->backgroundType = Page::BackgroundType::Grid;
            doc.page(0)->gridSpacing = 40;
            doc.markPageDirty(0);
        });
        two.change(1, [](Document& doc) {
            doc.setPageSize(0, QSizeF(500, 700));
            doc.setBookmark(0, QStringLiteral("here"));
            doc.page(0)->backgroundColor = Qt::yellow;
            doc.markPageDirty(0);
        });
        two.merge();
        const QJsonObject page = two.page();
        check(page["width"].toDouble() == 500 && page["bookmarkLabel"].toString() == QLatin1String("here"), "size and bookmark");
        check(page["backgroundColor"].toString() == QLatin1String("#ffffff00") && page["gridSpacing"].toInt() != 40,
              "the paper as a whole is that of the later one");
        check(two.main()["pages"].toArray()[0].toObject()["width"].toDouble() == 500, "the list agrees");
    }

    static void testLayers()
    {
        Two two([](Document& doc) {
            for (const char* name : {"kept", "gone", "drawn on"}) doc.page(0)->addLayer(QLatin1String(name));
            for (int l = 0; l < 4; ++l) draw(doc, QStringLiteral("s%1").arg(l), 100, 0, l);
        });
        two.change(0, [](Document& doc) {
            doc.page(0)->removeLayer(3);
            doc.page(0)->removeLayer(2);
            doc.page(0)->layer(1)->name = "a's name";
            doc.markPageDirty(0);
        });
        two.change(1, [](Document& doc) {
            draw(doc, "new", 200, 0, 3);
            doc.page(0)->layer(1)->opacity = 0.5;
            doc.page(0)->addLayer("of b");
            doc.page(0)->moveLayer(1, 0);
            doc.markPageDirty(0);
        });
        const NotebookContents merged = two.merge();
        check(layerNames(two.page()) == QStringList({"a's name", "Layer 1", "drawn on", "of b"}), layerNames(two.page()).join(", "));
        check(two.page()["layers"].toArray()[0].toObject()["opacity"].toDouble() == 0.5, "each field on its own");
        check(strokes(merged) == QStringList({"new", "s0", "s1"}), "deleted strokes stay deleted: " + strokes(merged).join(", "));
    }

    static VectorStroke pieceOf(const VectorStroke& whole, const QString& id, int from, int to, double dx, const QString& start, const QString& end)
    {
        VectorStroke piece = whole;
        piece.id = id;
        piece.points = whole.points.mid(from, to - from + 1);
        for (StrokePoint& point : piece.points) point.pos.rx() -= dx;
        piece.joints = StrokeJoints(start, end);
        piece.updateBoundingBox();
        return piece;
    }

    static void testTiles()
    {
        // From x = 924 to 1124: over the edge between two tiles
        const VectorStroke whole = line("s", 100, 11, 924);
        Two two([&](Document& doc) {
            doc.getOrCreateTile(0, 0)->layer(0)->addStroke(pieceOf(whole, "left", 0, 6, 0, {}, "j"));
            doc.getOrCreateTile(1, 0)->layer(0)->addStroke(pieceOf(whole, "right", 5, 10, 1024, "j", {}));
            doc.getOrCreateTile(0, 1)->layer(0)->addStroke(line("below", 10));
            for (const auto& tile : {std::pair{0, 0}, {1, 0}, {0, 1}}) doc.markTileDirty(tile);
        }, true);
        const auto cut = [](Document& doc, int tile, const QString& id, double from, double to) {
            VectorLayer& layer = *doc.getTile(tile, 0)->layer(0);
            const VectorStroke whole = *stroke(*doc.getTile(tile, 0), id);
            layer.removeStroke(id);
            for (const VectorStroke& piece : whole.subtractEraserSweep({from, 100}, {to, 100}, 1)) layer.addStroke(piece);
            doc.markTileDirty({tile, 0});
        };
        two.change(0, [&](Document& doc) {
            cut(doc, 0, "left", 900, 950);
            doc.getTile(0, 1)->layer(0)->removeStroke("below");
            doc.markTileDirty({0, 1});
            doc.removeTileIfEmpty(0, 1);
        });
        two.change(1, [&](Document& doc) { cut(doc, 1, "right", 80, 120); });
        NotebookContents merged = two.merge();
        check(merged.places == QStringList({"0,0", "1,0"}) && merged.items.size() == 2, "a piece in each, and the empty tile is gone");
        const auto stroke = [&](int tile) { return two.page(tile)["layers"].toArray()[0].toObject()["strokes"].toArray()[0].toObject(); };
        check(stroke(0)["joint_end"] == QLatin1String("j") && stroke(1)["joint_start"] == QLatin1String("j"), "they still belong together");

        // The empty tile is drawn on again, by the one who had it, without the old stroke coming back
        two.change(1, [](Document& doc) {
            doc.getOrCreateTile(0, 1)->layer(0)->addStroke(line("again", 10));
            doc.markTileDirty({0, 1});
        });
        two.change(0, [](Document& doc) {
            doc.getOrCreateTile(0, 1)->layer(0)->addStroke(line("at the same time", 10));
            doc.markTileDirty({0, 1});
        });
        merged = two.merge();
        check(merged.items.contains("again") && merged.items.contains("at the same time") && !merged.items.contains("below"), "an emptied tile remembers");

        // One half is missing: its file has not come through
        QFile::remove(two.file(0, "tiles/1,0.json"));
        two.change(1, [&](Document& doc) {
            doc.getTile(0, 0)->layer(0)->addStroke(line("more", 300));
            doc.markTileDirty({0, 0});
        });
        check(two.merge().items.contains("more") && QFile::exists(two.file(0, "tiles/1,0.json")), "taken from the other one");
    }

    static void testCanvasLayers()
    {
        const auto put = [](Document& doc, const QString& id, int layer, double y) {
            doc.getOrCreateTile(0, 0)->layer(layer)->addStroke(line(id, y));
            doc.markTileDirty({0, 0});
        };
        Two two([&](Document& doc) {
            for (const char* name : {"gone", "drawn on", "into 1"}) doc.addEdgelessLayer(QLatin1String(name));
            for (int l = 0; l < 4; ++l) put(doc, QStringLiteral("s%1").arg(l), l, 100);
        }, true);
        two.change(0, [](Document& doc) {
            doc.mergeEdgelessLayers(0, {3});
            doc.removeEdgelessLayer(2);
            doc.removeEdgelessLayer(1);
            doc.setEdgelessLayerName(0, "a's name");
        });
        two.change(1, [&](Document& doc) {
            put(doc, "on 2", 2, 200);
            put(doc, "on 3", 3, 300);
            doc.addEdgelessLayer("of b");
        });
        const NotebookContents merged = two.merge();
        check(layerNames(two.main()) == QStringList({"a's name", "drawn on", "of b"}), layerNames(two.main()).join(", "));
        check(strokes(merged) == QStringList({"on 2", "on 3", "s0", "s3"}), strokes(merged).join(", "));
        check(merged.items["on 3"].layer == merged.items["s0"].layer, "on a layer that was merged into another: there");
    }

    static void testNotebook()
    {
        Two two([](Document&) {});
        two.change(0, [](Document& doc) { doc.name = "a's name"; doc.author = "a"; });
        two.change(1, [](Document& doc) { doc.name = "b's name"; doc.rightToLeft = true; doc.markModified(); });
        two.merge();
        check(two.main()["name"].toString() == QLatin1String("b's name") && two.main()["author"].toString() == QLatin1String("a")
                  && two.main()["right_to_left"].toBool(), "each setting on its own, the later one if both changed it");
    }

    static void testNotes()
    {
        const auto note = [](Document& doc, const char* id, const char* text) {
            MarkdownNote note;
            note.id = QLatin1String(id);
            note.title = "say \"hi\"";
            note.content = QLatin1String(text);
            check(doc.saveNote(note), "saved");
        };
        Two two([&](Document& doc) { note(doc, "one", "before"); note(doc, "both", "before"); });
        two.change(0, [&](Document& doc) { note(doc, "both", "of a"); note(doc, "a", "new"); });
        two.change(1, [&](Document& doc) { note(doc, "one", "changed"); note(doc, "both", "of b"); });
        two.merge();
        const auto text = [&](const char* id) { return MarkdownNote::loadFromFile(two.file(0, QStringLiteral("assets/notes/%1.md").arg(QLatin1String(id)))); };
        check(text("one").content == QLatin1String("changed") && text("a").content == QLatin1String("new"), "changed by one");
        check(text("both").content.contains("of a") && text("both").content.contains("of b") && two.report.joinedNotes == 1, "both texts");
        check(text("both").title == QLatin1String("say \"hi\""), "the title: " + text("both").title);
        check(Merge::joinedText(Merge::joinedText("a", "b"), "c") == Merge::joinedText("a", Merge::joinedText("c", "b")), "in any order");
    }

    static void testFiles()
    {
        Two two([](Document&) {});
        write(two.file(0, "assets/images/a.png"), "a");
        write(two.file(1, "assets/images/b.png"), "b");
        write(two.file(0, "assets/sounds/x.ogg"), "of a");
        write(two.file(1, "assets/sounds/x.ogg"), "of b");
        write(two.file(1, "pages/leftover.sync-conflict-20270101-120000-ABCDEFG.json"), "{}");
        two.merge();
        check(read(two.file(0, "assets/images/a.png")) == "a" && read(two.file(0, "assets/images/b.png")) == "b", "all pictures");
        const QStringList sounds = QDir(two.file(0, "assets/sounds")).entryList(QDir::Files);
        check(sounds.size() == 2, "a file nobody knows: both, " + sounds.join(", "));
        check(!QFile::exists(two.file(0, "pages/leftover.sync-conflict-20270101-120000-ABCDEFG.json")), "leftovers of others stay where they are");
    }

    static void testPdf()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        const QStringList pages = NotebookContents::read(two.path(0)).places;
        const auto listOf = [](std::initializer_list<QJsonObject> pages) {
            QJsonArray list;
            for (const QJsonObject& page : pages) list.append(page);
            return list;
        };
        const auto pdf = [](bool primary, const QJsonObject& map) {
            return QJsonObject{{"id", "P"}, {"primary", primary}, {"name", "p.pdf"}, {"hash", "h"}, {"bundled", true},
                               {"bundled_file", "pdfs/src-P.pdf"}, {"page_map", map}};
        };
        // Each has taken another page of the same PDF into the notebook
        int i = 0;
        for (const QJsonObject& map : {QJsonObject{{"1", 0}, {"2", 1}}, QJsonObject{{"1", 0}, {"3", 1}}}) {
            const QString own = i == 0 ? QStringLiteral("pa") : QStringLiteral("pb");
            two.change(i, [](Document& doc) { doc.author = "x"; doc.markModified(); });
            two.changeFile(i, "notebook.json", [&](QJsonObject& json) {
                json["pdfs"] = listOf({pdf(false, map)});
                QJsonArray list = json["pages"].toArray();
                list.append(QJsonObject{{"id", own}, {"width", 100}, {"height", 100}, {"pdf_page", i + 2}, {"pdf", "P"}});
                json["pages"] = list;
            });
            write(two.file(i, "pdfs/src-P.pdf"), i == 0 ? "of a" : "of b");
            ++i;
        }
        // And both a file of a page that hasn't got one with the other
        two.changeFile(0, "notebook.json", [&](QJsonObject& json) {
            QJsonArray list = json["pages"].toArray();
            QJsonObject page = list.last().toObject();
            page["has_file"] = true;
            list.replace(list.size() - 1, page);
            json["pages"] = list;
        });
        Merge::Result result;
        two.copies.on(0, [&] {
            result = Merge::merge(Merge::Copy::of(two.path(0)), Merge::Copy::of(two.path(1)));
            check(result.ok() && result.applyTo(two.path(0)), "merged");
        });
        QStringList ids;
        QHash<QString, QString> pdfOf;
        for (const auto& value : two.main()["pdfs"].toArray()) {
            ids << value.toObject()["id"].toString();
            pdfOf.insert(ids.last(), QString::fromLatin1(read(two.file(0, value.toObject()["bundled_file"].toString()))));
        }
        check(ids.size() == 2 && ids.contains("P"), "two PDFs: " + ids.join(", "));
        for (const auto& value : two.main()["pages"].toArray()) {
            const QJsonObject page = value.toObject();
            const QString id = page["id"].toString();
            if (id == QLatin1String("pa")) check(pdfOf.value(page["pdf"].toString()) == QLatin1String("of a") && page["has_file"].toBool(), "a's page in a's file");
            if (id == QLatin1String("pb")) check(pdfOf.value(page["pdf"].toString()) == QLatin1String("of b"), "b's page in b's file");
        }

        // The same with a page whose file neither can read
        Two damaged([](Document& doc) { draw(doc, "s", 100); });
        for (const int i : {0, 1}) {
            damaged.change(i, [](Document& doc) { doc.author = "x"; doc.markModified(); });
            damaged.changeFile(i, "notebook.json", [&](QJsonObject& json) {
                json["pdfs"] = listOf({pdf(false, i == 0 ? QJsonObject{{"2", 0}} : QJsonObject{{"3", 0}})});
                QJsonArray list = json["pages"].toArray();
                list.append(QJsonObject{{"id", "pc"}, {"width", 100}, {"height", 100}, {"pdf_page", i + 2}, {"pdf", "P"}, {"has_file", true}});
                json["pages"] = list;
            });
            write(damaged.file(i, "pdfs/src-P.pdf"), i == 0 ? "of a" : "of b");
            write(damaged.file(i, "pages/pc.json"), i == 0 ? "{\"a" : "{\"b");
        }
        damaged.copies.on(0, [&] {
            const Merge::Result result = Merge::merge(Merge::Copy::of(damaged.path(0)), Merge::Copy::of(damaged.path(1)));
            check(result.ok() && result.report.damaged.size() == 2 && result.applyTo(damaged.path(0)), "the rest is merged");
        });
        check(NotebookContents::read(damaged.path(0)).items.contains("s"), "and is there");

        // The file of a PDF is lost with one of them
        for (const int lost : {0, 1}) {
            Two half([](Document& doc) { draw(doc, "s", 100); });
            for (const int i : {0, 1}) {
                half.changeFile(i, "notebook.json", [&](QJsonObject& json) { json["pdfs"] = listOf({pdf(false, QJsonObject{{"1", 0}})}); });
                write(half.file(i, "pdfs/src-P.pdf"), "pdf");
                half.change(i, [&](Document& doc) { draw(doc, QString::number(i), 200); doc.author = QString::number(i); doc.markModified(); });
            }
            QFile::remove(half.file(lost, "pdfs/src-P.pdf"));
            half.merge();
            check(read(half.file(lost, "pdfs/src-P.pdf")) == "pdf", "it comes from the other one");
        }

        // Of a page that neither has in its list yet, the other one has a later version
        Two early([](Document& doc) { draw(doc, "s", 100); });
        const QByteArray list = read(early.file(1, "notebook.json"));
        early.change(1, [](Document& doc) { doc.addPage(); draw(doc, "v1", 100, doc.pageCount() - 1); });
        const QString page = QStringLiteral("pages/%1.json").arg(NotebookContents::read(early.path(1)).places.last());
        write(early.file(0, page), read(early.file(1, page)));
        early.change(1, [](Document& doc) { draw(doc, "v2", 200, doc.pageCount() - 1); });
        const QByteArray later = read(early.file(1, page));
        write(early.file(1, "notebook.json"), list);
        early.merge();
        check(read(early.file(0, page)) == later, "it is taken");

        // The file of a page is only with one of them
        Two late([](Document& doc) { draw(doc, "s", 100); });
        QFile::remove(late.file(1, QStringLiteral("pages/%1.json").arg(pages.first())));
        late.copies.on(1, [&] {
            const std::unique_ptr<Document> doc = Document::loadBundle(late.path(1));
            check(doc && !doc->page(0), "a page whose file is missing isn't an empty page");
        });
        check(late.merge().items.contains("s"), "it is taken from the other one");
    }

    static void testFuture()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        const QString page = QStringLiteral("pages/") + NotebookContents::read(two.path(0)).places.first() + QStringLiteral(".json");
        const auto shape = [](const char* id, const char* text, double x) {
            return QJsonObject{{"type", "shape"}, {"id", QLatin1String(id)}, {"x", x}, {"y", 1}, {"width", 10}, {"height", 10}, {"layer", ""},
                               {"visible", true}, {"locked", false}, {"rotation", 0}, {"zOrder", 0}, {"corners", QLatin1String(text)}};
        };
        for (const int i : {0, 1}) {
            two.change(i, [i](Document& doc) { draw(doc, QStringLiteral("n%1").arg(i), 200); });
            two.changeFile(i, page, [&](QJsonObject& json) {
                json["objects"] = QJsonArray{shape("both", i ? "of b" : "of a", 1), shape(i ? "b" : "a", "own", 1)};
                json["template"] = i ? "of b" : "of a";
                json[i ? "only b" : "only a"] = true;
                if (i) json["changed"] = QJsonArray{QJsonObject{{"at", json["modified_at"]}, {"by", json["modified_by"]}, {"ids", QJsonArray{"both"}}}};
            });
        }
        // Whoever has changed something says so. Here only b does, so it counts.
        two.merge();
        check(two.page()["objects"].toArray().size() == 3, "unknown objects are objects");
        check(object(two.page(), "both")["corners"].toString() == QLatin1String("of b"), "with the content of the one that changed it");
        check(two.page()["template"].toString() == QLatin1String("of b"), "unknown fields: the newer file");
        two.change(0, [](Document& doc) { draw(doc, "n3", 200); });
        two.change(1, [](Document& doc) { draw(doc, "n4", 200); });
        int n = 0;
        for (const int i : {0, 1}) {
            two.changeFile(i, page, [&](QJsonObject& json) {
                QJsonArray objects = json["objects"].toArray();
                for (auto value : objects) {
                    if (value.toObject()["id"].toString() == QLatin1String("both")) value = shape("both", i ? "b again" : "a again", 1);
                }
                json["objects"] = objects;
                json["changed"] = QJsonArray{QJsonObject{{"at", json["modified_at"]}, {"by", json["modified_by"]}, {"ids", QJsonArray{"both"}}}};
            });
            ++n;
        }
        two.merge();
        check(two.page()["objects"].toArray().size() == 4 && two.report.conflictCopies == 1, "changed by both: both stay");
    }

    static void testLongApart()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); draw(doc, "t", 200); draw(doc, "p", 100, 3); });
        two.change(0, [](Document& doc) { erase(doc, "s"); });
        NotebookCopies::wait(100 * qint64(86400000));
        two.change(0, [](Document& doc) { draw(doc, "a", 300); });
        const QString page = QStringLiteral("pages/") + NotebookContents::read(two.path(0)).places.first() + QStringLiteral(".json");
        two.changeFile(0, page, [](QJsonObject& json) { json.remove("deleted"); });  // as dropped after 90 days
        // Without changes, it is just an old copy
        const QString old = two.path(1) + QStringLiteral(".old");
        BundleSave::copyFolder(two.path(1), old);
        two.copies.on(0, [&] {
            const Merge::Result result = Merge::merge(Merge::Copy::of(old), Merge::Copy::of(two.path(0)));
            check(result.ok() && result.applyTo(old) && !NotebookContents::read(old).items.contains("s") && result.report.maybeBack == 0,
                  "an old copy brings nothing back");
        });
        two.change(1, [](Document& doc) { draw(doc, "b", 400); });
        check(strokes(two.merge()) == QStringList({"a", "b", "p", "s", "t"}), "rather back than lost");
        check(two.report.maybeBack > 0 && two.report.isNotable(), "and that is said");
    }

    static void testBase()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); draw(doc, "red", 200); });
        two.change(0, [](Document& doc) { erase(doc, "s"); recolour(doc, "red", Qt::red); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); });
        const QString page = QStringLiteral("pages/") + NotebookContents::read(two.path(0)).places.first() + QStringLiteral(".json");
        two.changeFile(0, page, [](QJsonObject& json) { json.remove("deleted"); json.remove("changed"); });
        const auto original = [&](const QString& file, const Revision& a, const Revision& b) -> std::optional<QByteArray> {
            check(a.number > 0 && b.number > 0, "with both versions");
            return read(two.file(-1, file));
        };
        check(strokes(two.merge(original)) == QStringList({"b", "red"}), "what the lists don't say, the earlier version does");
        two.change(0, [](Document& doc) { check(stroke(*doc.page(0), "red")->color == QColor(Qt::red), "colours too"); });
    }

    static void testOneFile()
    {
        // What Syncthing leaves behind: a page of the other device, next to ours
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(0, [](Document& doc) { draw(doc, "a", 200); });
        two.change(1, [](Document& doc) { draw(doc, "b", 300); });
        const QString page = QStringLiteral("pages/") + NotebookContents::read(two.path(0)).places.first();
        const QString conflict = two.file(0, page + QStringLiteral(".sync-conflict-20270101-120000-ABCDEFG.json"));
        QFile::copy(two.file(1, page + QStringLiteral(".json")), conflict);
        two.copies.on(0, [&] {
            const Merge::Copy mine = Merge::Copy::of(two.path(0));
            check(!mine.files.values().contains(conflict), "isn't a page of the notebook");
            Merge::Copy theirs = mine;
            theirs.files[page + QStringLiteral(".json")] = conflict;
            const Merge::Result result = Merge::merge(mine, theirs);
            check(result.ok() && result.write.keys() == QStringList({page + QStringLiteral(".json")}), "only that page is written");
            check(result.applyTo(two.path(0)) && strokes(NotebookContents::read(two.path(0))) == QStringList({"a", "b", "s"}), "with both strokes");
        });
    }

    static void testErrors()
    {
        using Error = Merge::Result::Error;
        const auto error = [](const Two& two) { return Merge::merge(Merge::Copy::of(two.path(0)), Merge::Copy::of(two.path(1))).error; };
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.changeFile(1, "notebook.json", [](QJsonObject& json) { json["needs_to_edit"] = QJsonArray{"something new"}; });
        check(error(two) == Error::TooNew, "made with a newer version");
        two.changeFile(1, "notebook.json", [](QJsonObject& json) { json.remove("needs_to_edit"); json["id"] = "another"; });
        check(error(two) == Error::OtherNotebook, "another notebook");
        write(two.file(1, "notebook.json"), "{\"format\":");
        check(error(two) == Error::NotANotebook, "damaged");
        QFile::rename(two.file(1, "notebook.json"), two.file(1, "document.json"));
        check(error(two) == Error::OldFormat, "of 1.x");

        Two good([](Document& doc) { draw(doc, "s", 100); });
        const QStringList files = Merge::Copy::of(good.path(0)).files.keys();
        check(files.contains(QStringLiteral("notebook.json"))
                  && Merge::Copy::of(QDir().relativeFilePath(good.path(0))).files.keys() == files, "a relative path will do");

        // A damaged page: the other one's
        Two page([](Document& doc) { draw(doc, "s", 100); });
        write(page.file(0, QStringLiteral("pages/%1.json").arg(NotebookContents::read(page.path(0)).places.first())), "{\"layers\":[{");
        check(page.merge().items.contains("s") && page.report.damaged.size() == 1, "is taken from the other one, and said");
    }

    static void testHistory()
    {
        Two two([](Document& doc) { draw(doc, "s", 100); });
        two.change(0, [](Document& doc) { draw(doc, "a", 200); });
        two.change(1, [](Document& doc) { erase(doc, "s"); });
        const QString page = QStringLiteral("pages/") + NotebookContents::read(two.path(0)).places.first() + QStringLiteral(".json");
        const QByteArray before = read(two.file(0, page));
        two.merge();
        two.copies.on(0, [&] {
            const NotebookHistory history(NotebookFile::read(two.path(0)).id(), two.path(0));
            check(history.latest(page, [&](const QByteArray& data) { return data == before; }).has_value(), "the version from before the merge");
            const Merge::Earlier earlier = Merge::fromHistory(NotebookFile::read(two.path(0)).id(), two.path(0));
            const Revision now = Revision::read(NotebookContents::json(two.file(0, page)));
            check(earlier(page, now, now) == before, "found as something that both know");
            check(!earlier(page, now, {}).has_value(), "but not if one doesn't");
        });
    }
};
