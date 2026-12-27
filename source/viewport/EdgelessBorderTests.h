#pragma once

// ============================================================================
// EdgelessBorderTests - strokes and objects across the borders of tiles
// ============================================================================
// Run with: speedynote --test-edgeless-borders (debug-output builds)
//
// A stroke is stored in one piece per tile. Tools have to treat the pieces as
// one stroke, also when some of them are in tiles that aren't loaded, and
// nothing that a tool does may leave parts behind or make more of them.
// ============================================================================

#include "CanvasWidget.h"
#include "tools/EraserController.h"
#include "tools/LassoController.h"
#include "tools/PenController.h"
#include "tools/StrokeTiles.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../core/NotebookFile.h"
#include "../layers/VectorLayer.h"
#include "../objects/ImageObject.h"
#include "tools/ObjectSelectController.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDebug>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTemporaryDir>

#include <algorithm>
#include <functional>
#include <memory>

class EdgelessBorderTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<void()> fn; };
        const Test tests[] = {
            {"pen: pieces have joints, and joined they are the stroke", testPen},
            {"a long line has a piece in every tile it passes through", testLongLine},
            {"straight line tool: across tiles", testStraightLine},
            {"joints: saved, loaded, and not written without a need", testJointsInFile},
            {"eraser: one touch removes the whole stroke, one undo", testEraseWhole},
            {"eraser: other strokes stay, also those that touch", testEraseOnlyOne},
            {"eraser: parts in unloaded tiles go when the pen lifts", testEraseUnloaded},
            {"eraser: one undo entry per whole stroke", testErasePerStroke},
            {"lasso eraser: removes the whole stroke", testLassoErase},
            {"partial erasers: the same as on an uncut stroke", testErasePartial},
            {"partial eraser: far from the tile that shares the line", testErasePartialFar},
            {"lasso: around one end selects all of it", testLassoWhole},
            {"lasso: move, recolour, delete with unloaded tiles", testLassoUnloaded},
            {"lasso: copy and paste make one stroke", testCopyPaste},
            {"a thousand transforms keep the pieces and the shape", testManyTransforms},
            {"older notebooks: pieces without joints", testWithoutJoints},
            {"older notebooks: copies left behind by moves", testLeftBehind},
            {"lines pasted twice stay two", testPastedTwice},
            {"many strokes across one border", testManyStrokes},
            {"reach: which tiles an object covers", testSpans},
            {"reach: asked for by place", testInto},
            {"objects: seen and tapped far from their tile", testFarObjects},
            {"objects: turned ones", testTurnedObjects},
            {"objects: added, moved, resized, deleted, undone", testReachFollows},
            {"objects: the one on top is tapped", testTopmost},
            {"objects: their tile stays loaded while they are seen", testEviction},
            {"objects: seen while dragged into other tiles", testWhileDragged},
            {"reach: in the list of tiles, and only if there is any", testReachInFile},
            {"reach: older notebooks are looked through", testOldNotebook},
            {"reach: tiles newer than the list are looked at", testNewerTile},
            {"reach: what is drawn meanwhile counts more", testReaderIsLate},
            {"reach: an object 20,000 wide costs its neighbours nothing", testHugeObject},
        };
        int passed = 0;
        int failed = 0;
        for (const Test& t : tests) {
            s_failures = 0;
            t.fn();
            const bool ok = s_failures == 0;
            qDebug().noquote() << (ok ? "  PASS" : "  FAIL") << t.name;
            ok ? ++passed : ++failed;
        }
        qDebug().noquote() << QStringLiteral("=== Results: %1 passed, %2 failed ===")
                                  .arg(passed).arg(failed);
        return failed == 0;
    }

private:
    using Coord = Document::TileCoord;
    using Piece = StrokeTiles::StrokePiece;
    using Follower = StrokeTiles::StrokeFollower;

    static inline int s_failures = 0;

    static bool check(bool condition, const QString& what)
    {
        if (!condition && ++s_failures <= 10) {
            qWarning().noquote() << "    check failed:" << what;
        }
        return condition;
    }

    struct Canvas {
        std::unique_ptr<Document> doc =
            Document::createNew(QStringLiteral("Borders"), Document::Mode::Edgeless);
        CanvasWidget::Owned view = CanvasWidget::createOwned();

        Canvas() { show(); }
        ~Canvas() { view->setDocument(nullptr); }
        void show()
        {
            CanvasWidget::of(view)->resize(800, 600);
            view->setDocument(doc.get());
            view->setZoomLevel(1.0);
            view->setPanOffset(QPointF(700, -100));
        }
        PointerEvent event(PointerEvent::Type type, QPointF at) const
        {
            PointerEvent pe;
            pe.type = type;
            pe.source = PointerEvent::Stylus;
            pe.viewportPos = view->documentToViewport(at);
            pe.button = Qt::LeftButton;
            pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
            pe.pressure = 1.0;
            return pe;
        }
        void drag(const QVector<QPointF>& path)
        {
            view->handlePointerEvent(event(PointerEvent::Press, path.first()));
            for (const QPointF& at : path) {
                view->handlePointerEvent(event(PointerEvent::Move, at));
            }
            view->handlePointerEvent(event(PointerEvent::Release, path.last()));
        }
        void erase(const QVector<QPointF>& path, DocumentViewport::EraserMode mode)
        {
            view->setEraserMode(mode);
            view->setCurrentTool(ToolType::Eraser);
            drag(path);
        }
        void lassoAround(const QRectF& r)
        {
            view->m_lassoTool->m_lassoPath =
                QPolygonF({r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()});
            view->m_lassoTool->finalizeLassoSelection();
        }
        QVector<Piece> pieces() const
        {
            QVector<Piece> all;
            auto coords = doc->tilesInRect(QRectF(-20480, -20480, 40960, 40960));
            std::sort(coords.begin(), coords.end());
            for (const Coord& coord : std::as_const(coords)) {
                const Page* tile = doc->getTile(coord.first, coord.second);
                if (const VectorLayer* layer = tile ? tile->layer(0) : nullptr) {
                    for (const VectorStroke& stroke : layer->strokes()) {
                        all.append({coord, stroke});
                    }
                }
            }
            return all;
        }
        /// All strokes, put together again
        QVector<VectorStroke> strokes() const
        {
            QVector<VectorStroke> all;
            Follower follower(doc.get(), 0, Follower::Tiles::All);
            for (const Piece& piece : pieces()) {
                const auto whole = follower.whole(piece.tile, piece.stroke.id);
                if (!whole.isEmpty()) {
                    all.append(whole.joined());
                }
            }
            return all;
        }
        void add(const VectorStroke& stroke) { StrokeTiles::addToEdgelessTiles(doc.get(), stroke, 0); }
        /// Save, and drop every tile from memory
        void unload(const QString& path)
        {
            check(doc->saveBundle(path), "saved");
            view->session()->removeView(view.get());  // or it needs those in view
            for (const Coord& coord : doc->allTileCoords()) {
                doc->evictTile(coord);
            }
            view->session()->addView(view.get());
        }
        /// As versions before 2.0.0-alpha2 stored them
        void withoutJoints()
        {
            for (const Coord& coord : doc->allTileCoords()) {
                for (VectorStroke& s : doc->getTile(coord.first, coord.second)->layer(0)->strokes()) {
                    s.joints = StrokeJoints();
                }
            }
        }
    };

    static VectorStroke curve(const QVector<QPointF>& points, const QColor& colour = Qt::black)
    {
        VectorStroke s;
        s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        s.color = colour;
        s.baseThickness = 4.0;
        for (qsizetype i = 0; i < points.size(); ++i) {
            StrokePoint point;
            point.pos = points[i];
            point.pressure = 0.5 + 0.5 * (i % 7) / 7.0;
            s.points.append(point);
        }
        s.updateBoundingBox();
        return s;
    }

    static VectorStroke line(QPointF from, QPointF to, int steps, const QColor& colour = Qt::black)
    {
        QVector<QPointF> points;
        for (int i = 0; i <= steps; ++i) {
            points.append(from + (to - from) * (i / qreal(steps)));
        }
        return curve(points, colour);
    }

    /// Goes back and forth across borders
    static VectorStroke scribble(QRandomGenerator& random, QPointF centre, qreal size, int steps)
    {
        QVector<QPointF> points;
        for (int i = 0; i < steps; ++i) {
            points.append(centre + QPointF((random.generateDouble() - 0.5) * size,
                                           (random.generateDouble() - 0.5) * size));
        }
        return curve(points);
    }

    static bool samePoints(const VectorStroke& a, const VectorStroke& b, qreal tolerance = 1e-6)
    {
        if (a.points.size() != b.points.size()) {
            return false;
        }
        for (qsizetype i = 0; i < a.points.size(); ++i) {
            if (QLineF(a.points[i].pos, b.points[i].pos).length() > tolerance
                || !qFuzzyCompare(1 + a.points[i].pressure, 1 + b.points[i].pressure)) {
                return false;
            }
        }
        return true;
    }

    // ----- Storing -----

    static void testPen()
    {
        Canvas c;
        c.view->setCurrentTool(ToolType::Pen);
        QVector<QPointF> path;
        for (int i = 0; i <= 60; ++i) {
            path.append(QPointF(900 + i * 5, 300 + 40 * std::sin(i / 6.0)));
        }
        c.drag(path);
        const auto pieces = c.pieces();
        if (!check(pieces.size() == 2, QStringLiteral("two pieces, got %1").arg(pieces.size()))) {
            return;
        }
        check(pieces[0].stroke.joints.start().isEmpty() && !pieces[0].stroke.joints.end().isEmpty()
                  && pieces[0].stroke.joints.end() == pieces[1].stroke.joints.start()
                  && pieces[1].stroke.joints.end().isEmpty(),
              "the joint is on both sides of the cut and nowhere else");
        check(pieces[0].stroke.id != pieces[1].stroke.id, "each piece has its own id");
        const auto strokes = c.strokes();
        check(strokes.size() == 1 && strokes.first().points.size() >= 55
                  && strokes.first().joints.isEmpty(),
              "they are one stroke");
        c.view->undo();
        check(c.pieces().isEmpty(), "one undo removes it");
        c.view->redo();
        check(c.strokes().size() == 1, "redo brings it back in one");

        QRandomGenerator random(1);
        for (int i = 0; i < 50; ++i) {
            Canvas other;
            const VectorStroke stroke = scribble(random, QPointF(1024, 1024), i % 2 ? 300 : 9000, 40);
            other.add(stroke);
            const auto joined = other.strokes();
            check(joined.size() == 1 && samePoints(joined.first(), stroke),
                  QStringLiteral("scribble %1: %2 strokes").arg(i).arg(joined.size()));
        }
    }

    static void testLongLine()
    {
        Canvas c;
        c.add(curve({QPointF(100, 100), QPointF(5000, 700)}));
        const auto pieces = c.pieces();
        check(pieces.size() == 5, QStringLiteral("5 pieces, got %1").arg(pieces.size()));
        check(c.strokes().size() == 1 && c.strokes().first().points.size() == 2, "still one line");
        c.erase({QPointF(1500, 200), QPointF(1500, 320)}, DocumentViewport::EraserMode::Normal);
        check(c.pieces().isEmpty(), "erased in the middle, all of it goes");
    }

    static void testStraightLine()
    {
        Canvas c;
        c.view->m_penTool->createStraightLineStroke(QPointF(900, 200), QPointF(1200, 260));
        const auto strokes = c.strokes();
        check(c.pieces().size() == 2 && strokes.size() == 1
                  && strokes.first().points.first().pos == QPointF(900, 200)
                  && strokes.first().points.last().pos == QPointF(1200, 260),
              "one line in two pieces");
        c.view->undo();
        check(c.pieces().isEmpty(), "one undo");
    }

    static void testJointsInFile()
    {
        QTemporaryDir dir;
        Canvas c;
        const VectorStroke stroke = line(QPointF(900, 200), QPointF(3300, 260), 80);
        c.add(stroke);
        c.add(line(QPointF(100, 100), QPointF(200, 100), 5));
        const QJsonObject inside = c.doc->getTile(0, 0)->layer(0)->strokes().last().toJson();
        check(!inside.contains(QLatin1String("joint_start"))
                  && !inside.contains(QLatin1String("joint_end")), "no joints without a border");
        c.unload(dir.filePath(QStringLiteral("j.snb")));
        const auto strokes = c.strokes();
        check(strokes.size() == 2, QStringLiteral("two strokes, got %1").arg(strokes.size()));
        check(std::any_of(strokes.begin(), strokes.end(),
                          [&](const VectorStroke& s) { return samePoints(s, stroke, 0.02); }),
              "the long one is the same");
        int joints = 0;
        for (const Piece& piece : c.pieces()) {
            joints += !piece.stroke.joints.start().isEmpty();
            joints += !piece.stroke.joints.end().isEmpty();
        }
        check(joints == 6, QStringLiteral("three cuts, got %1 ends").arg(joints));
    }

    // ----- Erasing -----

    static void testEraseWhole()
    {
        Canvas c;
        c.add(line(QPointF(100, 300), QPointF(2900, 300), 280));
        check(c.pieces().size() == 3, "three pieces");
        c.erase({QPointF(1400, 250), QPointF(1400, 350)}, DocumentViewport::EraserMode::Normal);
        check(c.pieces().isEmpty(), QStringLiteral("%1 pieces left").arg(c.pieces().size()));
        c.view->undo();
        check(c.pieces().size() == 3 && c.strokes().size() == 1, "one undo brings it back");
        c.view->redo();
        check(c.pieces().isEmpty(), "and redo removes it");
    }

    static void testEraseOnlyOne()
    {
        Canvas c;
        c.add(line(QPointF(800, 300), QPointF(1300, 300), 50));
        c.add(line(QPointF(1024, 100), QPointF(1030, 500), 40));   // crosses it
        c.add(line(QPointF(800, 300), QPointF(1300, 300), 50, Qt::red));  // the same way
        c.erase({QPointF(1024, 120), QPointF(1030, 120)}, DocumentViewport::EraserMode::Normal);
        check(c.strokes().size() == 2, QStringLiteral("%1 strokes left").arg(c.strokes().size()));
        c.erase({QPointF(900, 290), QPointF(900, 310)}, DocumentViewport::EraserMode::Normal);
        check(c.pieces().isEmpty(), "both that were touched are gone");
    }

    static void testEraseUnloaded()
    {
        QTemporaryDir dir;
        for (const bool backwards : {false, true}) {
            Canvas c;
            const QPointF a(100, 300), b(9000, 300);
            c.add(backwards ? line(b, a, 300) : line(a, b, 300));
            const qsizetype pieces = c.pieces().size();
            c.unload(dir.filePath(QStringLiteral("e%1.snb").arg(backwards)));
            c.doc->getTile(1, 0);
            c.view->setEraserMode(DocumentViewport::EraserMode::Normal);
            c.view->setCurrentTool(ToolType::Eraser);
            c.view->handlePointerEvent(c.event(PointerEvent::Press, QPointF(1400, 300)));
            check(!c.doc->isTileLoaded({5, 0}), "nothing is loaded while the pen is down");
            c.view->handlePointerEvent(c.event(PointerEvent::Release, QPointF(1400, 300)));
            check(c.pieces().isEmpty(), QStringLiteral("%1 pieces left").arg(c.pieces().size()));
            c.view->undo();
            check(c.pieces().size() == pieces && c.strokes().size() == 1, "one undo for all of it");
        }
    }

    static void testErasePerStroke()
    {
        const auto before = EraserController::undoGrouping();
        for (const bool perStroke : {true, false}) {
            EraserController::setUndoGrouping(perStroke ? DocumentViewport::EraserUndoGrouping::PerStroke
                                                        : DocumentViewport::EraserUndoGrouping::PerGesture);
            Canvas c;
            c.add(line(QPointF(800, 200), QPointF(1300, 200), 50));
            c.add(line(QPointF(800, 300), QPointF(1300, 300), 50));
            c.erase({QPointF(1100, 180), QPointF(1100, 320)}, DocumentViewport::EraserMode::Normal);
            check(c.pieces().isEmpty(), "both are gone");
            c.view->undo();
            const qsizetype back = c.strokes().size();
            check(back == (perStroke ? 1 : 2), QStringLiteral("%1 back").arg(back));
        }
        EraserController::setUndoGrouping(before);
    }

    static void testLassoErase()
    {
        Canvas c;
        c.add(line(QPointF(800, 200), QPointF(4300, 200), 350));
        c.add(line(QPointF(800, 500), QPointF(1300, 500), 50));
        c.erase({QPointF(780, 180), QPointF(860, 180), QPointF(860, 230), QPointF(780, 230)},
                DocumentViewport::EraserMode::Lasso);
        check(c.strokes().size() == 1 && c.pieces().size() == 2, "all of the first one is gone");
        c.view->undo();
        check(c.strokes().size() == 2 && c.pieces().size() == 7, "one undo");
    }

    /// Distance of @p at to the centre line
    static qreal distance(const VectorStroke& stroke, QPointF at)
    {
        qreal best = 1e9;
        for (qsizetype i = 1; i < stroke.points.size(); ++i) {
            const QPointF a = stroke.points[i - 1].pos;
            const QPointF d = stroke.points[i].pos - a;
            const qreal length = QPointF::dotProduct(d, d);
            const qreal t = length > 0 ? std::clamp(QPointF::dotProduct(at - a, d) / length, 0.0, 1.0) : 0;
            best = std::min(best, QLineF(at, a + d * t).length());
        }
        return best;
    }

    static bool covered(const QVector<VectorStroke>& by, QPointF at, qreal tolerance)
    {
        return std::any_of(by.begin(), by.end(),
                           [&](const VectorStroke& s) { return distance(s, at) <= tolerance; });
    }

    /// Every bit of @p expected is in the tile where it is seen, and nothing else is.
    static void compareInk(const Canvas& c, const QVector<VectorStroke>& expected, const QString& what)
    {
        const auto pieces = c.pieces();
        const auto along = [](const VectorStroke& stroke, const std::function<void(QPointF)>& visit) {
            for (qsizetype i = 1; i < stroke.points.size(); ++i) {
                const QLineF part(stroke.points[i - 1].pos, stroke.points[i].pos);
                const int steps = std::max(1, int(part.length() / 3));
                for (int k = 0; k <= steps; ++k) {
                    visit(part.pointAt(k / qreal(steps)));
                }
            }
        };
        std::map<Coord, QVector<VectorStroke>> byTile;
        for (const Piece& piece : pieces) {
            VectorStroke s = piece.stroke;
            for (StrokePoint& p : s.points) p.pos += StrokeTiles::tileOrigin(piece.tile);
            byTile[piece.tile].append(s);
        }
        int missing = 0;
        for (const VectorStroke& s : expected) {
            along(s, [&](QPointF at) {
                const Coord tile = c.doc->tileCoordForPoint(at);
                const QPointF local = at - StrokeTiles::tileOrigin(tile);
                const bool corner = std::min(local.x(), 1024 - local.x()) < 3
                    && std::min(local.y(), 1024 - local.y()) < 3;
                missing += !corner && !covered(byTile[tile], at, 0.05);
            });
        }
        int extra = 0;
        for (const auto& [tile, strokes] : byTile) {
            for (const VectorStroke& s : strokes) {
                along(s, [&](QPointF at) { extra += !covered(expected, at, 0.05); });
            }
        }
        check(missing == 0 && extra == 0,
              QStringLiteral("%1: %2 places missing, %3 too many").arg(what).arg(missing).arg(extra));
    }

    static void testErasePartial()
    {
        QRandomGenerator random(7);
        for (const bool lasso : {false, true}) {
            for (int round = 0; round < 40; ++round) {
                Canvas c;
                QVector<VectorStroke> expected{round % 2
                    ? line(QPointF(700, 300), QPointF(1400, 340), round % 4 == 1 ? 3 : 70)
                    : scribble(random, QPointF(1024, 300), 500, 12)};
                c.add(expected.first());
                for (int i = 0; i < 6; ++i) {
                    const QPointF at(1024 + (random.generateDouble() - 0.5) * (i % 2 ? 60 : 500),
                                     300 + (random.generateDouble() - 0.5) * 300);
                    const QPolygonF square({at + QPointF(-30, -30), at + QPointF(30, -30),
                                            at + QPointF(30, 30), at + QPointF(-30, 30)});
                    if (lasso) {
                        c.erase(square, DocumentViewport::EraserMode::LassoPartial);
                    } else {
                        c.erase({at}, DocumentViewport::EraserMode::Partial);
                    }
                    QVector<VectorStroke> left;
                    for (const VectorStroke& s : std::as_const(expected)) {
                        const auto closed = QPolygonF(square) << square.first();
                        left += lasso ? s.subtractPolygon(closed)
                                      : s.subtractEraserSweep(at, at, c.view->eraserSize());
                    }
                    expected = left;
                }
                const QString what = QStringLiteral("%1 round %2").arg(lasso ? "lasso" : "disc").arg(round);
                compareInk(c, expected, what);
                const qsizetype count = c.strokes().size();
                check(count == expected.size(), QStringLiteral("%1: %2 strokes instead of %3")
                                                    .arg(what).arg(count).arg(expected.size()));
                while (c.view->canUndo()) {
                    c.view->undo();
                }
                check(c.strokes().size() == 1, what + QStringLiteral(": undo makes it whole again"));
            }
        }
    }

    static void testErasePartialFar()
    {
        // One line from the first tile far into the second and the third
        Canvas c;
        const VectorStroke stroke = curve({QPointF(500, 300), QPointF(1000, 300), QPointF(2600, 300)});
        c.add(stroke);
        c.erase({QPointF(1600, 300)}, DocumentViewport::EraserMode::Partial);
        const qreal radius = c.view->eraserSize();
        compareInk(c, stroke.subtractEraserSweep(QPointF(1600, 300), QPointF(1600, 300), radius),
                   QStringLiteral("cut far from the borders"));
        check(c.strokes().size() == 2, QStringLiteral("two parts, got %1").arg(c.strokes().size()));
        c.erase({QPointF(600, 300)}, DocumentViewport::EraserMode::Normal);
        check(c.strokes().size() == 1, "each is a stroke of its own");
    }

    // ----- Lasso -----

    static void testLassoWhole()
    {
        Canvas c;
        const VectorStroke stroke = line(QPointF(800, 300), QPointF(2300, 340), 150);
        c.add(stroke);
        c.lassoAround(QRectF(780, 280, 60, 60));
        const auto& selection = c.view->m_lassoTool->selection();
        check(selection.selectedStrokes.size() == 1 && samePoints(selection.selectedStrokes.first(), stroke),
              "the selection is the whole stroke");
        check(selection.pieces.size() == 3, "and knows its pieces");
        for (const Piece& piece : c.pieces()) {
            check(selection.getSelectedIds().contains(piece.stroke.id), "which aren't drawn twice");
        }
    }

    static void testLassoUnloaded()
    {
        QTemporaryDir dir;
        enum { Move, Recolour, Delete };
        for (const int what : {Move, Recolour, Delete}) {
            Canvas c;
            const VectorStroke stroke = line(QPointF(800, 300), QPointF(9000, 340), 400);
            c.add(stroke);
            c.unload(dir.filePath(QStringLiteral("l%1.snb").arg(what)));
            c.lassoAround(QRectF(780, 280, 60, 60));
            c.unload(dir.filePath(QStringLiteral("l%1.snb").arg(what)));
            LassoController& lasso = *c.view->m_lassoTool;
            if (what == Move) {
                lasso.m_lassoSelection.offset = QPointF(-300, 900);
                lasso.applySelectionTransform();
                const auto strokes = c.strokes();
                check(strokes.size() == 1
                          && QLineF(strokes.first().points.last().pos, QPointF(8700, 1240)).length() < 0.05,
                      "all of it has moved");
            } else if (what == Recolour) {
                lasso.recolorSelection(Qt::red);
                const auto pieces = c.pieces();
                check(std::all_of(pieces.begin(), pieces.end(),
                                  [](const Piece& p) { return p.stroke.color == Qt::red; }),
                      "all of it is red");
                check(lasso.selection().selectedStrokes.first().color == Qt::red, "the selection too");
            } else {
                lasso.deleteSelection();
                check(c.pieces().isEmpty(), "all of it is gone");
            }
            c.view->undo();
            const auto strokes = c.strokes();
            check(strokes.size() == 1 && samePoints(strokes.first(), stroke, 0.02)
                      && strokes.first().color == Qt::black,
                  "one undo brings everything back");
            if (what == Recolour) {
                check(lasso.selection().selectedStrokes.first().color == Qt::black,
                      "also in the selection");
            }
        }
    }

    static void testCopyPaste()
    {
        Canvas c;
        c.add(line(QPointF(800, 300), QPointF(1300, 340), 50));
        c.lassoAround(QRectF(780, 280, 60, 60));
        LassoController& lasso = *c.view->m_lassoTool;
        lasso.copy();
        check(LassoController::s_clipboard.strokes.size() == 1
                  && LassoController::s_clipboard.strokes.first().joints.isEmpty(),
              "one stroke is copied");
        c.view->setPanOffset(QPointF(1700, 700));
        lasso.paste();
        const auto strokes = c.strokes();
        check(strokes.size() == 2, QStringLiteral("two strokes, got %1").arg(strokes.size()));
        check(strokes.size() == 2 && strokes[0].points.size() == strokes[1].points.size(),
              "with the same number of points");
        c.view->undo();
        check(c.strokes().size() == 1, "one undo");
    }

    static void testManyTransforms()
    {
        Canvas c;
        QRandomGenerator random(3);
        QVector<VectorStroke> expected{scribble(random, QPointF(1024, 1024), 700, 60),
                                       line(QPointF(700, 900), QPointF(1500, 1100), 40, Qt::red)};
        for (const VectorStroke& s : std::as_const(expected)) {
            c.add(s);
        }
        LassoController& lasso = *c.view->m_lassoTool;
        for (int i = 0; i < 1000; ++i) {
            // A small lasso around some point of it
            VectorStroke& moved = expected[i % 2];
            const QPointF at = moved.points[random.bounded(int(moved.points.size()))].pos;
            const auto before = expected;
            c.lassoAround(QRectF(at - QPointF(3, 3), QSizeF(6, 6)));
            auto& selection = lasso.m_lassoSelection;
            const QTransform none;
            selection.offset = QPointF(random.bounded(-300, 300) / 10.0, random.bounded(-300, 300) / 10.0);
            if (i % 10 == 0) {
                selection.rotation = random.bounded(360);
            }
            if (i % 50 == 0) {
                selection.scaleX = i % 100 ? 0.8 : 1.25;
                selection.scaleY = selection.scaleX;
            }
            const QTransform transform = lasso.buildSelectionTransform();
            for (VectorStroke& s : expected) {
                const bool selected = std::any_of(
                    selection.selectedStrokes.begin(), selection.selectedStrokes.end(),
                    [&](const VectorStroke& other) { return other.color == s.color; });
                if (selected) {
                    LassoController::transformStrokePoints(s, transform);
                }
            }
            lasso.applySelectionTransform();
            if (i % 100 == 0) {
                c.view->undo();
                expected = before;
            }
        }
        const auto strokes = c.strokes();
        check(strokes.size() == 2, QStringLiteral("two strokes, got %1").arg(strokes.size()));
        qsizetype pieces = 0;
        for (const VectorStroke& s : std::as_const(expected)) {
            check(std::any_of(strokes.begin(), strokes.end(), [&](const VectorStroke& other) {
                return other.color == s.color && samePoints(other, s, 1e-3);
            }), "the shape is the same");
            pieces += StrokeTiles::splitIntoTileSegments(c.doc.get(), s.points).size();
        }
        check(c.pieces().size() == pieces,
              QStringLiteral("%1 pieces instead of %2").arg(c.pieces().size()).arg(pieces));
    }

    // ----- Without joints -----

    static void testWithoutJoints()
    {
        Canvas c;
        const VectorStroke stroke = line(QPointF(100, 300), QPointF(2900, 310), 280);
        c.add(stroke);
        c.withoutJoints();
        c.lassoAround(QRectF(90, 280, 60, 60));
        const auto& selected = c.view->m_lassoTool->selection().selectedStrokes;
        check(selected.size() == 1 && samePoints(selected.first(), stroke), "selected whole");
        c.view->m_lassoTool->m_lassoSelection.offset = QPointF(30, 5);
        c.view->m_lassoTool->applySelectionTransform();
        check(c.pieces().size() == 3 && !c.pieces().first().stroke.joints.isEmpty(),
              "after a move it has joints");
        c.view->undo();
        c.erase({QPointF(1400, 250), QPointF(1400, 350)}, DocumentViewport::EraserMode::Normal);
        check(c.pieces().isEmpty(), "erased whole");
    }

    static void testLeftBehind()
    {
        // What older versions did: every piece moved and cut by itself
        Canvas c;
        VectorStroke stroke = line(QPointF(900, 300), QPointF(1200, 310), 30);
        c.add(stroke);
        for (int i = 0; i < 8; ++i) {
            c.withoutJoints();
            const auto pieces = c.pieces();
            StrokeTiles::removePieces(c.doc.get(), 0, pieces);
            for (const Piece& piece : pieces) {
                VectorStroke s = piece.stroke;
                for (StrokePoint& p : s.points) {
                    p.pos += StrokeTiles::tileOrigin(piece.tile) + QPointF(7, 0);
                }
                c.add(s);
            }
        }
        c.withoutJoints();
        for (StrokePoint& p : stroke.points) {
            p.pos += QPointF(56, 0);
        }
        const qsizetype damaged = c.pieces().size();
        check(damaged > 4, QStringLiteral("there is something to repair: %1").arg(damaged));
        c.lassoAround(QRectF(1200, 280, 80, 60));  // the end that isn't at the border
        const auto& selection = c.view->m_lassoTool->selection();
        check(selection.selectedStrokes.size() == 1
                  && samePoints(selection.selectedStrokes.first(), stroke, 1e-3),
              QStringLiteral("%1 selected").arg(selection.selectedStrokes.size()));
        c.view->m_lassoTool->m_lassoSelection.offset = QPointF(0, 40);
        c.view->m_lassoTool->applySelectionTransform();
        check(c.pieces().size() == 2, QStringLiteral("repaired: %1 pieces").arg(c.pieces().size()));
    }

    static void testPastedTwice()
    {
        Canvas c;
        c.add(curve({QPointF(1100, 300), QPointF(1200, 300)}));
        c.add(curve({QPointF(1100, 300), QPointF(1200, 300)}));
        c.lassoAround(QRectF(1080, 280, 200, 60));
        check(c.view->m_lassoTool->selection().selectedStrokes.size() == 2, "both are selected");
        check(c.strokes().size() == 2, "and stay two");
    }

    static void testManyStrokes()
    {
        Canvas c;
        for (int i = 0; i < 3000; ++i) {
            const qreal y = 10 + i * 0.3;
            c.add(line(QPointF(1000, y), QPointF(1050, y), 5));
        }
        QElapsedTimer timer;
        timer.start();
        c.lassoAround(QRectF(990, 0, 20, 1000));
        check(c.view->m_lassoTool->selection().selectedStrokes.size() == 3000, "each is selected once");
        check(timer.elapsed() < 2000, QStringLiteral("%1 ms").arg(timer.elapsed()));
        qDebug().noquote() << "    3,000 strokes across a border:" << timer.elapsed() << "ms";
    }

    // ----- Objects -----

    using Span = TileReach::Span;

    static ImageObject* addObject(Canvas& c, const QRectF& rect, qreal rotation = 0, int zOrder = 0)
    {
        const Coord coord = c.doc->tileCoordForPoint(rect.topLeft());
        auto image = std::make_unique<ImageObject>();
        QPixmap picture(8, 8);
        picture.fill(Qt::darkGreen);
        image->setPixmap(picture);
        image->position = rect.topLeft() - StrokeTiles::tileOrigin(coord);
        image->size = rect.size();
        image->rotation = rotation;
        image->zOrder = zOrder;
        image->layerAffinity = -1;
        ImageObject* raw = image.get();
        c.doc->getOrCreateTile(coord.first, coord.second)->addObject(std::move(image));
        c.doc->markTileDirty(coord);
        return raw;
    }

    static void lookAt(Canvas& c, QPointF centre)
    {
        c.view->setZoomLevel(1.0);
        c.view->setPanOffset(centre - QPointF(400, 300));
    }

    static QVector<Coord> tilesDrawn(Canvas& c)
    {
        CanvasScene scene;
        scene.dirtyRect = c.view->rect();
        c.view->buildEdgelessContainers(scene);
        QVector<Coord> tiles;
        for (const SceneContainer& sc : std::as_const(scene.containers)) {
            if (sc.container.content) {
                tiles.append(sc.container.tile);
            }
        }
        return tiles;
    }

    static bool greenInTheMiddle(Canvas& c)
    {
        const QImage image = CanvasWidget::of(c.view)->grab().toImage();
        const QColor colour = image.pixelColor(image.width() / 2, image.height() / 2);
        return colour.green() > colour.red() + 50;
    }

    static void waitForReader(Canvas& c)
    {
        QDeadlineTimer limit(20000);
        while (!c.view->session()->m_indexReader.idle() && !limit.hasExpired()) {
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 50);
        }
        check(c.view->session()->m_indexReader.idle(), "the reader finishes");
    }

    static void testSpans()
    {
        const auto of = [](const QRectF& bounds) {
            Span span;
            span.add(bounds);
            return span;
        };
        check(of(QRectF(0, 0, 1024, 1024)).isNull(), "inside");
        check(of(QRectF(1000, 1000, 124, 124)).isNull(), "within the margin");
        check(of(QRectF(1000, 0, 125, 10)) == Span{0, 0, 1, 0}, "just beyond it");
        check(of(QRectF(500, 500, 2000, 10)) == Span{0, 0, 2, 0}, "two to the right");
        check(of(QRectF(-1200, 500, 1300, 3000)) == Span{2, 0, 0, 3}, "left and down");
        check(of(QRectF(0, 0, 1e300, 1)).right == 100000, "limited");
        check(Span::fromJson({1, -5, QStringLiteral("x")}) == Span{1, 0, 0, 0}, "nonsense in a file");
        check(Span::fromJson(Span{1, 2, 3, 4}.toJson()) == Span{1, 2, 3, 4}, "there and back");
    }

    static void testInto()
    {
        // Against looking at all of them
        QRandomGenerator random(5);
        TileReach reach;
        std::map<Coord, Span> all;
        for (int i = 0; i < 3000; ++i) {
            const Coord tile(random.bounded(-30, 30), random.bounded(-30, 30));
            Span span;
            if (i % 3) {
                const int most = i % 20 ? 3 : 25;
                span = {random.bounded(most), random.bounded(most), random.bounded(most), random.bounded(most)};
            }
            check(reach.set(tile, span) == !(all[tile] == span), "says whether it changed");
            all[tile] = span;
            if (i % 10) {
                continue;
            }
            const Coord first(random.bounded(-40, 40), random.bounded(-40, 40));
            const Coord last(first.first + random.bounded(4), first.second + random.bounded(4));
            QVector<Coord> expected;
            for (const auto& [t, s] : all) {
                const bool among = t.first >= first.first && t.first <= last.first
                    && t.second >= first.second && t.second <= last.second;
                if (!among && !s.isNull() && t.first - s.left <= last.first && t.first + s.right >= first.first
                    && t.second - s.top <= last.second && t.second + s.bottom >= first.second) {
                    expected.append(t);
                }
            }
            std::sort(expected.begin(), expected.end(), Document::inDrawingOrder);
            if (!check(reach.into(first, last) == expected, QStringLiteral("query %1").arg(i))) {
                return;
            }
        }
    }

    static void testFarObjects()
    {
        QTemporaryDir dir;
        const QRectF wide(500, 200, 5000, 200);
        Canvas c;
        ImageObject* object = addObject(c, wide);
        for (const bool unloaded : {false, true}) {
            if (unloaded) {
                c.unload(dir.filePath(QStringLiteral("far.snb")));
            }
            lookAt(c, QPointF(3500, 300));
            check(greenInTheMiddle(c), "its middle is drawn");
            InsertedObject* tapped = c.view->objectAtPoint(QPointF(3500, 300));
            check(tapped && (unloaded || tapped == object), "and can be tapped");
            check(!c.view->objectAtPoint(QPointF(3500, 500)), "but not next to it");
            lookAt(c, QPointF(3500, 2500));
            check(tilesDrawn(c).isEmpty(), "it isn't used where it doesn't reach");
        }
    }

    static void testTurnedObjects()
    {
        QTemporaryDir dir;
        // 3,000 wide, standing upright: from -1000 to 2000 around y 500
        Canvas c;
        addObject(c, QRectF(100, 450, 3000, 100), 90);
        c.unload(dir.filePath(QStringLiteral("turned.snb")));
        lookAt(c, QPointF(1600, -800));
        check(greenInTheMiddle(c), "the upper end is drawn");
        lookAt(c, QPointF(1600, 1800));
        check(greenInTheMiddle(c), "the lower end is drawn");
    }

    static void testReachFollows()
    {
        Canvas c;
        const QRectF there(3000, 0, 100, 100);
        const auto reaches = [&] { return !c.doc->tilesReachingInto(there).isEmpty(); };
        ImageObject* object = addObject(c, QRectF(500, 20, 3000, 50));
        check(reaches(), "added");
        object->size.setWidth(300);
        c.doc->markTileDirty({0, 0});
        check(!reaches(), "made smaller");
        object->rotation = 0;
        object->position.setX(900);
        object->size.setWidth(2500);
        c.doc->markTileDirty({0, 0});
        check(reaches(), "made larger");

        ObjectSelectController& tool = *c.view->m_objectTool;
        tool.selectObject(object, false);
        tool.deleteSelectedObjects();
        check(!reaches(), "deleted");
        c.view->undo();
        check(reaches(), "deleting it undone");
        c.view->redo();
        check(!reaches(), "and redone");
    }

    static void testTopmost()
    {
        Canvas c;
        addObject(c, QRectF(900, 900, 600, 600));                             // tile 0,0
        ImageObject* top = addObject(c, QRectF(1100, 1100, 300, 300));        // tile 1,1
        check(c.view->objectAtPoint(QPointF(1200, 1200)) == top, "that of the tile drawn last");
    }

    static void testEviction()
    {
        QTemporaryDir dir;
        Canvas c;
        addObject(c, QRectF(100, 200, 20000, 200));
        c.add(line(QPointF(100, 5000), QPointF(300, 5000), 10));
        c.unload(dir.filePath(QStringLiteral("evict.snb")));
        c.doc->getTile(0, 0);
        c.doc->getTile(0, 4);
        lookAt(c, QPointF(15000, 300));
        c.view->evictDistantTiles();
        check(c.doc->isTileLoaded({0, 0}), "its tile stays");
        check(!c.doc->isTileLoaded({0, 4}), "others go");
        lookAt(c, QPointF(15000, 30000));
        c.view->evictDistantTiles();
        check(!c.doc->isTileLoaded({0, 0}), "until it isn't seen any more");
    }

    static void testWhileDragged()
    {
        Canvas c;
        ImageObject* object = addObject(c, QRectF(700, 200, 200, 200));
        ObjectSelectController& tool = *c.view->m_objectTool;
        tool.selectObject(object, false);
        tool.m_isDraggingObjects = true;
        object->position += QPointF(2500, 0);
        lookAt(c, QPointF(3300, 300));
        check(tilesDrawn(c).contains({0, 0}), "its tile is drawn where it is now");
        tool.m_objectOriginalPositions.insert(object->id, QPointF(700, 200));
        tool.cancelObjectPointerGesture();
        check(object->position.x() == 700 && !tilesDrawn(c).contains({0, 0}), "and not after Escape");
    }

    static QJsonObject mainFile(const QString& path)
    {
        return NotebookFile::read(path).json;
    }

    static QJsonObject tileEntry(const QString& path, const QString& id)
    {
        const QJsonArray tiles = mainFile(path).value(QStringLiteral("tiles")).toArray();
        for (const auto& value : tiles) {
            if (value.toObject().value(QStringLiteral("id")).toString() == id) {
                return value.toObject();
            }
        }
        return {};
    }

    static void testReachInFile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("reach.snb"));
        Canvas c;
        ImageObject* object = addObject(c, QRectF(500, 200, 3000, 200));
        addObject(c, QRectF(5000, 5000, 50, 50));
        check(c.doc->saveBundle(path), "saved");
        check(mainFile(path).value(QStringLiteral("reach_margin")).toInt() == 100, "the margin is noted");
        check(tileEntry(path, QStringLiteral("0,0")).value(QStringLiteral("reach")).toArray()
                  == QJsonArray({0, 0, 3, 0}), "the wide one has a reach");
        check(!tileEntry(path, QStringLiteral("4,4")).contains(QStringLiteral("reach")), "the small one none");
        object->size.setWidth(100);
        c.doc->markTileDirty({0, 0});
        check(c.doc->saveBundle(path), "saved again");
        check(!tileEntry(path, QStringLiteral("0,0")).contains(QStringLiteral("reach")), "and it is gone");
    }

    /// As if no version had ever noted a reach
    static void forgetReach(const QString& path)
    {
        QJsonObject json = mainFile(path);
        json.remove(QStringLiteral("reach_margin"));
        QJsonArray tiles;
        for (const auto& value : json.value(QStringLiteral("tiles")).toArray()) {
            QJsonObject entry = value.toObject();
            entry.remove(QStringLiteral("reach"));
            tiles.append(entry);
        }
        json[QStringLiteral("tiles")] = tiles;
        QFile file(NotebookFile::currentPath(path));
        check(file.open(QIODevice::WriteOnly) && file.write(NotebookFile::toData(json)) > 0, "written");
    }

    static void testOldNotebook()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("old.snb"));
        {
            Canvas c;
            addObject(c, QRectF(500, 200, 3000, 200), 0);
            addObject(c, QRectF(9000, 0, 3000, 100), 90);
            c.add(line(QPointF(0, 3000), QPointF(9000, 3000), 100));
            check(c.doc->saveBundle(path), "saved");
        }
        forgetReach(path);
        for (const bool again : {false, true}) {
            Canvas c;
            c.view->setDocument(nullptr);
            c.doc = Document::loadBundle(path);
            check(c.doc->isReachKnown() == again, "known only after it was saved");
            c.show();
            waitForReader(c);
            check(c.doc->isReachKnown(), "known after a while");
            check(c.doc->tileCount() == 0 && !c.doc->modified, "nothing is loaded or changed by that");
            lookAt(c, QPointF(3000, 300));
            check(greenInTheMiddle(c), "the wide one is drawn");
            lookAt(c, QPointF(10500, -1200));
            check(greenInTheMiddle(c), "the turned one too");
            if (!again) {
                c.add(line(QPointF(0, 5000), QPointF(10, 5000), 2));
                check(c.doc->saveBundle(path), "saved with it");
            }
        }
    }

    static void testNewerTile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("newer.snb"));
        {
            Canvas c;
            addObject(c, QRectF(500, 200, 3000, 200));
            check(c.doc->saveBundle(path), "saved");
        }
        // The list was written before the tile, and then came the crash
        QJsonObject json = mainFile(path);
        json[QStringLiteral("tiles")] = QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("0,0")}}};
        QFile file(NotebookFile::currentPath(path));
        check(file.open(QIODevice::WriteOnly) && file.write(NotebookFile::toData(json)) > 0
                  && file.flush()
                  && file.setFileTime(QDateTime::currentDateTime().addSecs(-60), QFile::FileModificationTime),
              "written");
        file.close();
        Canvas c;
        c.view->setDocument(nullptr);
        c.doc = Document::loadBundle(path);
        check(c.doc->isReachKnown() && c.doc->tilesReachingInto(QRectF(3000, 300, 1, 1)).isEmpty(),
              "the list is wrong");
        c.show();
        waitForReader(c);
        check(!c.doc->tilesReachingInto(QRectF(3000, 300, 1, 1)).isEmpty(), "and is corrected");
    }

    static void testReaderIsLate()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("late.snb"));
        {
            Canvas c;
            addObject(c, QRectF(500, 200, 3000, 200));
            check(c.doc->saveBundle(path), "saved");
        }
        forgetReach(path);
        const auto doc = Document::loadBundle(path);
        IndexCheck check1 = doc->indexCheck();
        const std::atomic_bool cancelled = false;
        check1.run(cancelled);
        doc->getTile(0, 0)->objects.front()->size.setWidth(100);
        doc->markTileDirty({0, 0});
        doc->evictTile({0, 0});
        doc->takeIndex(check1);
        check(doc->tilesReachingInto(QRectF(3000, 300, 1, 1)).isEmpty(), "the file's was older");
        check(doc->isReachKnown(), "but it is complete now");

        IndexCheck check2 = doc->indexCheck();
        const std::atomic_bool stop = true;
        check2.run(stop);
        check(!check2.complete, "not if it was cancelled");
    }

    static void testHugeObject()
    {
        QTemporaryDir dir;
        Canvas c;
        addObject(c, QRectF(100, 100, 20000, 20000));
        for (int x = 0; x < 20; ++x) {
            for (int y = 0; y < 20; ++y) {
                c.add(line(QPointF(x * 1024 + 10, y * 1024 + 10), QPointF(x * 1024 + 90, y * 1024 + 90), 4));
            }
        }
        c.unload(dir.filePath(QStringLiteral("huge.snb")));
        lookAt(c, QPointF(10 * 1024 + 512, 10 * 1024 + 512));
        const auto drawn = tilesDrawn(c);
        check(drawn.size() == 2 && drawn.first() == Coord(0, 0),
              QStringLiteral("that tile and the one in view, not %1").arg(drawn.size()));
        check(c.doc->tileCount() == 2, "and no others are loaded");
    }
};
