#pragma once

// ============================================================================
// RandomEdits - a notebook changed by several devices, at random (test-only)
// ============================================================================
// For the merge (alpha3, Phase 8). NotebookCopies makes a notebook and gives it to
// two or more "devices", each with an id and a clock of its own, which change it
// without knowing of each other: draw, erase, erase a part, move, type, undo,
// pages, layers. The way the app does it: with the tools, through a viewport.
//
// Everything follows from one number, the ids and times too. Whatever goes wrong
// with number 4711 goes wrong again with number 4711, on any computer.
// ============================================================================

#include "BundleSave.h"
#include "DeviceStore.h"
#include "Document.h"
#include "DocumentSession.h"
#include "DocumentViewport.h"
#include "NewId.h"
#include "Page.h"
#include "Revision.h"
#include "../layers/VectorLayer.h"
#include "../objects/TextBoxObject.h"
#include "../ocr/InkRemake.h"
#include "../strokes/Says.h"
#include "../viewport/InputSystem.h"
#include "../viewport/TestCanvas.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>

#include <array>
#include <memory>
#include <random>

/// Changes an open notebook, one thing at a time.
class RandomEdits {
public:
    enum Kind {
        Draw, EraseStroke, ErasePart, MoveStroke, Undo, Redo,
        Type, MoveObject, DeleteObject,
        AddPage, InsertPage, MovePage, DeletePage,
        AddLayer, RemoveLayer, MoveLayer, RenameLayer, ChooseLayer,
        Recolour, Rewrite, MergeLayers, Correct,
        Tidy, MakeText, GoBack,
        Kinds
    };
    static const char* name(int kind)
    {
        static const char* const names[Kinds] = {
            "draw", "erase", "erase a part", "move a stroke", "undo", "redo",
            "type", "move an object", "delete an object",
            "add a page", "insert a page", "move a page", "delete a page",
            "add a layer", "remove a layer", "move a layer", "rename a layer", "choose a layer",
            "recolour a stroke", "change a text", "merge layers", "correct",
            "tidy a stroke", "make text of a stroke", "back to the ink",
        };
        return names[kind];
    }

    RandomEdits(Document& doc, quint64 number) : m_doc(doc), m_random(number)
    {
        prepare(m_widget);
    }
    /// From now on through two views of it, in turns nobody can foresee. What is done stays
    /// the same: places are on the page, and the second view is only somewhere else.
    void useTwoViews()
    {
        m_two = true;
        prepare(m_second);
        DocumentViewport& second = m_second.viewport();
        if (m_doc.isEdgeless()) {
            second.setPanOffset(m_now->panOffset() + QPointF(1024, 512));
        }
    }

    /// Does one thing. @return what, for people.
    QString step()
    {
        // How often, compared to the others
        static constexpr std::array<int, Kinds> weights{30, 8, 8, 6, 9, 4, 6, 4, 3, 3, 2, 3, 2, 2, 1, 2, 2, 3, 4, 3, 1, 6, 6, 4, 3};
        if (m_two) {
            m_now = &((m_which() % 2 ? m_second : m_widget).viewport());
        }
        for (;;) {
            int pick = below(125);
            int kind = 0;
            while (pick >= weights[size_t(kind)]) {
                pick -= weights[size_t(kind)];
                ++kind;
            }
            const QString done = attempt(Kind(kind));
            if (!done.isEmpty()) {
                ++m_done[size_t(kind)];
                return done;
            }
        }
    }
    /// How often each kind was done.
    const std::array<int, Kinds>& done() const { return m_done; }

private:
    void prepare(TestCanvas& widget)
    {
        DocumentViewport& view = widget.viewport();
        widget.resize(800, 600);
        view.setDocument(&m_doc);
        widget.grab();  // laid out, though nobody sees it
        view.setZoomLevel(1.0);
        view.setPenThickness(3.0);
    }

    /// The same on every platform, unlike std::uniform_int_distribution.
    int below(int n) { return int(m_random() % quint64(n)); }
    /// In steps that a double holds exactly: ARM and x86 round differently.
    qreal between(int a, int b) { return a + (b - a) * (below(1024) / 1024.0); }
    /// x first. As two arguments of one call, the order would be up to the compiler.
    QPointF pointBetween(int x0, int x1, int y0, int y1)
    {
        const qreal x = between(x0, x1);
        return QPointF(x, between(y0, y1));
    }

    // ----- Where -----

    struct Place {
        Page* page = nullptr;
        int index = 0;               ///< Paged
        Document::TileCoord tile;    ///< Edgeless
        QPointF origin;              ///< Of the page or tile, in the coordinates that at() takes
    };

    Place anyPlace(bool withContent)
    {
        Place place;
        if (m_doc.isEdgeless()) {
            QVector<Document::TileCoord> tiles = m_doc.allKnownTileCoords();
            std::sort(tiles.begin(), tiles.end());
            if (tiles.isEmpty()) return place;
            place.tile = tiles[below(int(tiles.size()))];
            place.page = m_doc.getTile(place.tile.first, place.tile.second);
            place.origin = QPointF(place.tile.first, place.tile.second) * Document::EDGELESS_TILE_SIZE;
        } else {
            place.index = below(m_doc.pageCount());
            place.page = m_doc.page(place.index);
            m_now->scrollToPage(place.index);
        }
        if (withContent && place.page && !place.page->hasContent()) place.page = nullptr;
        return place;
    }

    QPointF viewportPos(const Place& place, QPointF pos) const
    {
        return m_doc.isEdgeless() ? m_now->documentToViewport(place.origin + pos)
                                  : m_now->pageToViewport(place.index, pos);
    }

    void pointer(PointerEvent::Type type, QPointF viewportPos)
    {
        PointerEvent pe;
        pe.type = type;
        pe.source = PointerEvent::Stylus;
        pe.viewportPos = viewportPos;
        pe.pageHit = m_now->viewportToPage(viewportPos);
        pe.button = Qt::LeftButton;
        pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
        pe.pressure = type == PointerEvent::Release ? 0.0 : (1 + below(8)) / 8.0;
        m_now->handlePointerEvent(pe);
    }
    /// Pen down at the first, along the others, and up again.
    void drag(const QVector<QPointF>& viewportPath)
    {
        pointer(PointerEvent::Press, viewportPath.first());
        for (int i = 1; i < viewportPath.size(); ++i) {
            pointer(PointerEvent::Move, viewportPath[i]);
        }
        pointer(PointerEvent::Release, viewportPath.last());
    }

    /// A stroke of the layer that is written on, or null.
    const VectorStroke* anyStroke(const Place& place)
    {
        const VectorLayer* layer = nullptr;
        if (place.page) {
            layer = m_doc.isEdgeless() ? place.page->layer(m_now->edgelessActiveLayerIndex())
                                       : place.page->activeLayer();
        }
        if (!layer || layer->strokes().isEmpty()) return nullptr;
        const VectorStroke& stroke = layer->strokes()[below(int(layer->strokes().size()))];
        return stroke.points.size() > 2 ? &stroke : nullptr;
    }

    static QString where(const Document& doc, const Place& place)
    {
        return doc.isEdgeless() ? QStringLiteral("tile %1,%2").arg(place.tile.first).arg(place.tile.second)
                                : QStringLiteral("page %1").arg(place.index + 1);
    }

    // ----- What: empty if there is nothing to do it to -----

    QString attempt(Kind kind)
    {
        const QString what = QLatin1String(name(kind));
        switch (kind) {
            case Draw: return draw();
            case EraseStroke: return erase(EraserMode::Normal, what);
            case ErasePart: return erase(EraserMode::Partial, what);
            case MoveStroke:
            case Recolour: return lasso(kind == Recolour);
            case Undo:
            case Redo: {
                const bool undo = kind == Undo;
                int times = 1 + below(3);
                int done = 0;
                while (times-- > 0 && (undo ? m_now->canUndo() : m_now->canRedo())) {
                    undo ? m_now->undo() : m_now->redo();
                    ++done;
                }
                return done ? QStringLiteral("%1 %2 times").arg(what).arg(done) : QString();
            }
            case Type: return type();
            case Correct: return correct();
            case Rewrite: return rewrite();
            case MoveObject:
            case DeleteObject: return object(kind == DeleteObject);
            case AddPage:
            case InsertPage: {
                if (m_doc.isEdgeless() || m_doc.pageCount() >= 12) return {};
                const int at = kind == AddPage ? m_doc.pageCount() : below(m_doc.pageCount());
                session().insertPage(at);
                return QStringLiteral("%1 at %2").arg(what).arg(at + 1);
            }
            case MovePage: {
                if (m_doc.isEdgeless() || m_doc.pageCount() < 2) return {};
                const int from = below(m_doc.pageCount());
                const int to = below(m_doc.pageCount());
                if (from == to || !session().movePage(from, to)) return {};
                return QStringLiteral("%1 from %2 to %3").arg(what).arg(from + 1).arg(to + 1);
            }
            case DeletePage: {
                if (m_doc.isEdgeless() || m_doc.pageCount() < 4) return {};
                const int at = below(m_doc.pageCount());
                return m_now->deletePagesWithUndo({at}) ? QStringLiteral("%1: %2").arg(what).arg(at + 1) : QString();
            }
            case AddLayer:
            case RemoveLayer:
            case MoveLayer:
            case RenameLayer:
            case ChooseLayer:
            case MergeLayers: return layer(kind);
            case Tidy: return remake(false);
            case MakeText: return remake(true);
            case GoBack: return goBack();
            case Kinds: break;
        }
        return {};
    }

    DocumentSession& session() { return *DocumentSession::of(&m_doc); }

    QString draw()
    {
        const Place place = anyPlace(false);
        // On a canvas also where there is nothing yet, and over the edges of tiles
        const bool canvas = m_doc.isEdgeless();
        QPointF at = canvas ? pointBetween(-1500, 1500, -1500, 1500)
                            : pointBetween(60, 700, 60, 900);
        QVector<QPointF> path;
        for (int i = 4 + below(12); i >= 0; --i) {
            path << (canvas ? m_now->documentToViewport(at) : viewportPos(place, at));
            at += pointBetween(-60, 60, -60, 60);
            if (!canvas) at = QPointF(qBound(20.0, at.x(), 780.0), qBound(20.0, at.y(), 1020.0));
        }
        m_now->setCurrentTool(ToolType::Pen);
        drag(path);
        return QStringLiteral("draw %1 points%2").arg(path.size())
            .arg(canvas ? QString() : QStringLiteral(" on ") + where(m_doc, place));
    }

    QString erase(EraserMode mode, const QString& what)
    {
        const Place place = anyPlace(true);
        const VectorStroke* stroke = anyStroke(place);
        if (!stroke) return {};
        const QString id = stroke->id.left(8);
        const QPointF at = viewportPos(place, stroke->points[int(stroke->points.size()) / 2].pos);
        m_now->setCurrentTool(ToolType::Eraser);
        m_now->setEraserMode(mode);
        m_now->setEraserSize(12);
        drag({at, at + QPointF(3, 3)});
        return QStringLiteral("%1 of stroke %2 on %3").arg(what, id, where(m_doc, place));
    }

    /// Moves a stroke, or gives it another colour.
    QString lasso(bool recolour)
    {
        const Place place = anyPlace(true);
        const VectorStroke* stroke = anyStroke(place);
        if (!stroke) return {};
        const QString id = stroke->id.left(8);
        const QRectF box = stroke->boundingBox.adjusted(-6, -6, 6, 6);
        QVector<QPointF> around;
        const QPointF corners[] = {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft(), box.topLeft()};
        for (int c = 1; c < 5; ++c) {
            for (int s = 0; s < 6; ++s) {
                around << viewportPos(place, corners[c - 1] + (corners[c] - corners[c - 1]) * (s / 6.0));
            }
        }
        around << viewportPos(place, corners[4]);
        const QPointF inside = viewportPos(place, box.center());
        const QPointF by = pointBetween(-80, 80, -80, 80);
        m_now->setCurrentTool(ToolType::Lasso);
        drag(around);
        recolour ? m_now->recolorLassoSelection(QColor::fromRgb(QRgb(0xff000000u | uint(below(0x1000000)))))
                 : drag({inside, inside + by / 2, inside + by});
        m_now->setCurrentTool(ToolType::Pen);  // that is when it is written
        return QStringLiteral("%1 stroke %2 on %3").arg(QLatin1String(recolour ? "recolour" : "move"), id, where(m_doc, place));
    }

    /// Says what one to four strokes that follow each other are.
    QString correct()
    {
        const Place place = anyPlace(true);
        const VectorStroke* stroke = anyStroke(place);
        if (!stroke) return {};
        const QString first = stroke->id;
        const int count = 1 + below(4);
        const Says says{below(6) ? QStringLiteral("word%1").arg(below(1000)) : QString(), NewId::make(), count};
        UndoAction action;
        action.type = UndoAction::CorrectInk;
        action.layerIndex = m_doc.isEdgeless() ? m_now->edgelessActiveLayerIndex() : place.page->activeLayerIndex;
        bool found = false;
        for (VectorStroke& own : place.page->layer(action.layerIndex)->strokes()) {
            found = found || own.id == first;
            if (!found || action.segments.size() >= count) continue;
            UndoAction::StrokeSegment segment;
            segment.pageIndex = place.index;
            segment.tileCoord = place.tile;
            segment.stroke.id = own.id;
            action.segments.append(segment);
            action.saysBefore.append(Says::of(own));
            action.saysAfter.append(says);
            says.writeTo(own);
        }
        m_doc.isEdgeless() ? m_doc.markTileDirty(place.tile) : m_doc.markPageDirty(place.index);
        session().push(action);
        return QStringLiteral("correct %1 strokes from %2 on %3").arg(action.segments.size()).arg(first.left(8), where(m_doc, place));
    }

    QString rewrite()
    {
        const Place place = anyPlace(true);
        if (!place.page || place.page->objects.empty()) return {};
        InsertedObject* object = place.page->objects[size_t(below(int(place.page->objects.size())))].get();
        auto* box = dynamic_cast<TextBoxObject*>(object);
        if (!box) return {};
        box->text = QStringLiteral("text %1").arg(below(1000));
        m_doc.isEdgeless() ? m_doc.markTileDirty(place.tile) : m_doc.markPageDirty(place.index);
        return QStringLiteral("change the text of %1 on %2").arg(box->id.left(8), where(m_doc, place));
    }

    InkRemake::Where whereOf(const Place& place)
    {
        InkRemake::Where all;
        all.page = m_doc.isEdgeless() ? -1 : place.index;
        if (m_doc.isEdgeless()) {
            const auto tiles = m_doc.allKnownTileCoords();
            for (const Document::TileCoord& tile : tiles) {
                if (m_doc.getTile(tile.first, tile.second)) all.tiles.append(tile);
            }
            std::sort(all.tiles.begin(), all.tiles.end());
        }
        return all;
    }

    /// As "Tidy up" and "Make text" do it, with a made-up result: these strokes are no writing
    QString remake(bool text)
    {
        const Place place = anyPlace(true);
        const VectorStroke* stroke = anyStroke(place);
        if (!stroke || (text && m_doc.isEdgeless())) return {};
        const QString id = stroke->id;
        InkRemake::Where at = whereOf(place);
        at.only = {id};
        const InkRemake::Ink ink = InkRemake::inkAt(m_doc, at);
        if (ink.strokes.isEmpty()) return {};
        // correct() does single pieces, the app all of a stroke
        for (const InkRemake::Piece& piece : ink.pieces.first()) {
            if (Says::of(piece.stroke) != Says::of(ink.pieces.first().first().stroke)) return {};
        }
        std::optional<UndoAction> action;
        if (text) {
            InkLine line;
            line.at = stroke->boundingBox.topLeft() + QPointF(0, stroke->boundingBox.height() / 2);
            line.top = -stroke->boundingBox.height() / 2;
            line.bottom = -line.top;
            line.strokes = {id};
            InkWord word;
            word.text = QStringLiteral("made %1").arg(qRound(stroke->points.first().pos.x() * 8));  // (whoever reads it reads the same)
            word.to = std::max(1.0, stroke->boundingBox.width());
            line.words = {word};
            const InkText was = std::exchange(place.page->inkText, {});
            place.page->inkText.lines = {line};
            action = InkRemake::asText(m_doc, ink, QString());
            place.page->inkText = was;
        } else {
            QVector<QVector<QPointF>> to(ink.strokes.size());
            const double by = between(1, 9);
            for (qsizetype i = 0; i < to.size(); ++i) {
                for (qsizetype k = 0; k < ink.strokes[i].points.size(); ++k) {
                    to[i].append(ink.strokes[i].points[k].pos + QPointF(0, k % 2 ? by : -by));
                }
            }
            action = InkRemake::tidied(m_doc, ink, to);
        }
        if (!action) return {};
        m_now->perform(*action);
        return QStringLiteral("%1 %2 on %3").arg(QLatin1String(name(text ? MakeText : Tidy)), id.left(8), where(m_doc, place));
    }

    QString goBack()
    {
        const Place place = anyPlace(true);
        if (!place.page) return {};
        const auto action = InkRemake::asWritten(m_doc, whereOf(place));
        if (!action) return {};
        m_now->perform(*action);
        return QStringLiteral("back to the ink on ") + where(m_doc, place);
    }

    QString type()
    {
        const Place place = anyPlace(false);
        if (!place.page) return {};
        auto box = std::make_unique<TextBoxObject>();
        box->text = QStringLiteral("text %1").arg(below(1000));
        box->position = pointBetween(20, 600, 20, 900);
        box->size = QSizeF(160, 40);
        InsertedObject* added = box.get();
        place.page->addObject(std::move(box));
        m_doc.isEdgeless() ? m_doc.markTileDirty(place.tile) : m_doc.markPageDirty(place.index);
        m_now->pushObjectInsertUndo(added, place.index, place.tile);
        return QStringLiteral("type on ") + where(m_doc, place);
    }

    QString object(bool remove)
    {
        const Place place = anyPlace(true);
        if (!place.page || place.page->objects.empty()) return {};
        InsertedObject* object = place.page->objects[size_t(below(int(place.page->objects.size())))].get();
        const QString id = object->id.left(8);
        const QPointF centre = viewportPos(place, object->position + QPointF(object->size.width(), object->size.height()) / 2);
        m_now->setCurrentTool(ToolType::ObjectSelect);
        m_now->selectObject(object);
        if (remove) {
            m_now->handleDeleteAction();
        } else {
            const QPointF by = pointBetween(-150, 150, -150, 150);
            drag({centre, centre + by / 2, centre + by});
        }
        m_now->setCurrentTool(ToolType::Pen);
        return QStringLiteral("%1 object %2 on %3").arg(QLatin1String(remove ? "delete" : "move"), id, where(m_doc, place));
    }

    /// On a canvas the view has a layer of its own. Here both write on the same one.
    void chooseLayer(int index)
    {
        m_widget.viewport().setEdgelessActiveLayerIndex(index);
        if (m_two) m_second.viewport().setEdgelessActiveLayerIndex(index);
    }

    /// As the layer panel and the window do it.
    QString layer(Kind kind)
    {
        const bool canvas = m_doc.isEdgeless();
        const Place place = canvas ? Place() : anyPlace(false);
        Page* page = place.page;
        if (!canvas && !page) return {};
        const int count = canvas ? m_doc.edgelessLayerCount() : page->layerCount();
        const int at = below(count);
        const int to = below(count);
        const QString title = QStringLiteral("L%1").arg(below(1000));
        bool ok = true;
        switch (kind) {
            case AddLayer:
                ok = count < 5;
                if (ok) canvas ? void(m_doc.addEdgelessLayer(title)) : void(page->addLayer(title));
                break;
            case RemoveLayer:
                ok = count > 1 && (canvas ? m_doc.removeEdgelessLayer(at) : page->removeLayer(at));
                break;
            case MoveLayer:
                ok = at != to && (canvas ? m_doc.moveEdgelessLayer(at, to) : page->moveLayer(at, to));
                break;
            case MergeLayers:
                ok = at != to && (canvas ? m_doc.mergeEdgelessLayers(to, {at}) : page->mergeLayers(to, {at}));
                break;
            case RenameLayer:
                if (canvas) m_doc.setEdgelessLayerName(at, title);
                else page->layer(at)->name = title;
                break;
            default:
                ok = count > 1;
                if (ok && canvas) chooseLayer(at);
                else if (ok) page->activeLayerIndex = at;
                break;
        }
        if (!ok) return {};
        if (canvas) {
            const int layers = m_doc.edgelessLayerCount();
            if (m_now->edgelessActiveLayerIndex() >= layers) chooseLayer(layers - 1);
        } else {
            m_doc.markPageDirty(place.index);
        }
        return QStringLiteral("%1 %2%3").arg(QLatin1String(name(kind))).arg(at + 1)
            .arg(canvas ? QString() : QStringLiteral(" on ") + where(m_doc, place));
    }

    Document& m_doc;
    std::mt19937_64 m_random;
    TestCanvas m_widget;
    TestCanvas m_second;
    DocumentViewport* m_now = &m_widget.viewport();
    bool m_two = false;
    std::mt19937 m_which{5};
    std::array<int, Kinds> m_done{};
};

/// What the files of a notebook say, without asking Document.
struct NotebookContents {
    struct Item {
        QString kind;       ///< "stroke", or the type of the object
        QString place;      ///< Id of the page, or "x,y" of the tile
        QString layer;      ///< Id of the layer
        QByteArray content; ///< Hash of what it says
        bool operator==(const Item& o) const
        {
            return kind == o.kind && place == o.place && layer == o.layer && content == o.content;
        }
    };
    QMap<QString, Item> items;                ///< By id
    QStringList places;                       ///< Pages in their order, or the tiles
    QMap<QString, QStringList> layers;        ///< Of each page; of a canvas under ""
    QMap<QString, QSet<QString>> deleted;     ///< Noted as deleted, by place
    QSet<QString> deletedPlaces;              ///< Pages, tiles and layers noted in the main file
    QStringList problems;                     ///< What can't be right in any notebook

    static QJsonObject json(const QString& file)
    {
        QFile f(file);
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
    }

    /// @p joints Whether it counts which pieces continue in the next tile.
    static NotebookContents read(const QString& path, bool joints = true)
    {
        NotebookContents c;
        c.m_joints = joints;
        const QJsonObject main = json(path + QStringLiteral("/notebook.json"));
        const bool canvas = main.contains(QStringLiteral("tiles"));
        if (main.isEmpty()) c.problems << QStringLiteral("no main file");
        for (const auto& entry : main[QLatin1String(canvas ? "tiles" : "pages")].toArray()) {
            c.places << entry.toObject()[QStringLiteral("id")].toString();
        }
        for (const auto& layer : main[QStringLiteral("layers")].toArray()) {
            c.layers[QString()] << layer.toObject()[QStringLiteral("id")].toString();
        }
        const QJsonObject deleted = main[QStringLiteral("deleted")].toObject();
        for (const auto& entry : deleted[QStringLiteral("layers")].toArray()) {
            c.m_goneLayers.insert(entry.toObject()[QStringLiteral("id")].toString(), entry.toObject());
        }
        for (const auto& list : deleted) {
            for (const auto& entry : list.toArray()) c.deletedPlaces << entry.toObject()[QStringLiteral("id")].toString();
        }
        for (const QString& place : std::as_const(c.places)) {
            c.readPlace(place, json(path + QLatin1Char('/') + QLatin1String(canvas ? "tiles/" : "pages/") + place
                                    + QStringLiteral(".json")), canvas);
        }
        return c;
    }

    /// Everything in its order, with ids named after where they come first. New ids can't be
    /// compared between runs that load their pages at other moments: loading uses some up.
    static QStringList linesWithoutIds(const QString& path)
    {
        const QJsonObject main = json(path + QStringLiteral("/notebook.json"));
        const bool canvas = main.contains(QStringLiteral("tiles"));
        QStringList out;
        QHash<QString, QString> names;
        const auto add = [&](const QString& what, const QJsonArray& list) {
            for (const auto& value : list) {
                out << what + QLatin1Char(' ')
                           + QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
            }
        };
        const QJsonArray places = main[QLatin1String(canvas ? "tiles" : "pages")].toArray();
        add(QStringLiteral("place"), places);
        add(QStringLiteral("layer"), main[QStringLiteral("layers")].toArray());
        for (const auto& entry : places) {
            const QString id = entry.toObject()[QStringLiteral("id")].toString();
            const QJsonObject page = json(path + QLatin1String(canvas ? "/tiles/" : "/pages/") + id + QStringLiteral(".json"));
            for (const auto& value : page[QStringLiteral("layers")].toArray()) {
                QJsonObject layer = value.toObject();
                const QJsonArray strokes = layer.take(QStringLiteral("strokes")).toArray();
                add(QStringLiteral("layer on ") + id, {layer});
                add(QStringLiteral("stroke on ") + id, strokes);
            }
            add(QStringLiteral("object on ") + id, page[QStringLiteral("objects")].toArray());
        }
        static const QRegularExpression ids(QStringLiteral("[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}"));
        for (QString& line : out) {
            for (auto id = ids.match(line); id.hasMatch(); id = ids.match(line)) {
                const QString name = names.value(id.captured(), QStringLiteral("<%1>").arg(names.size()));
                names.insert(id.captured(), name);
                line.replace(id.captured(), name);
            }
        }
        return out;
    }

    /// A line for each thing, to compare two and to look at.
    QStringList lines() const
    {
        QStringList out{QStringLiteral("places ") + places.join(QLatin1Char(' '))};
        for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
            out << QStringLiteral("layers of %1: %2").arg(it.key(), it->join(QLatin1Char(' ')));
        }
        for (auto it = items.cbegin(); it != items.cend(); ++it) {
            out << QStringLiteral("%1 %2 on %3 %4 %5").arg(it->kind, it.key(), it->place, it->layer,
                                                          QString::fromLatin1(it->content.toHex().left(12)));
        }
        for (auto it = deleted.cbegin(); it != deleted.cend(); ++it) {
            QStringList ids(it->cbegin(), it->cend());
            ids.sort();
            out << QStringLiteral("deleted on %1: %2").arg(it.key(), ids.join(QLatin1Char(' ')));
        }
        QStringList gone(deletedPlaces.cbegin(), deletedPlaces.cend());
        gone.sort();
        out << QStringLiteral("deleted places ") + gone.join(QLatin1Char(' '));
        return out;
    }
    QByteArray digest() const
    {
        return QCryptographicHash::hash(lines().join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    }

private:
    QMap<QString, QJsonObject> m_goneLayers;  ///< Of a canvas
    bool m_joints = true;

    /// Tiles that didn't change may name a layer that was deleted: where that leads.
    QString layerNow(QString id, const char* where) const
    {
        const QStringList& all = layers[QString()];
        for (int steps = 0; !all.contains(id) && steps < 50; ++steps) {
            const QString next = m_goneLayers.value(id)[QLatin1String(where)].toString();
            if (next.isEmpty()) return m_goneLayers.contains(id) && qstrcmp(where, "below") == 0 ? all.value(0) : id;
            id = next;
        }
        return id;
    }

    void add(const QString& id, const Item& item)
    {
        if (id.isEmpty()) problems << QStringLiteral("a %1 without an id on %2").arg(item.kind, item.place);
        if (items.contains(id)) {
            problems << QStringLiteral("%1 %2 is there twice: on %3 and %4").arg(item.kind, id, items[id].place, item.place);
        }
        items.insert(id, item);
    }
    void readPlace(const QString& place, const QJsonObject& page, bool canvas)
    {
        // A page nobody wrote on has no file
        const auto hash = [](const QJsonObject& o) {
            return QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
        };
        for (const auto& value : page[QStringLiteral("layers")].toArray()) {
            const QJsonObject layer = value.toObject();
            const QString ownId = layer[QStringLiteral("id")].toString();
            const QString layerId = canvas ? layerNow(ownId, "into") : ownId;
            if (canvas && !layers[QString()].contains(layerId)) {
                problems << QStringLiteral("tile %1 has a layer that the canvas hasn't: %2").arg(place, layerId);
            }
            if (!canvas) layers[place] << layerId;
            for (const auto& stroke : layer[QStringLiteral("strokes")].toArray()) {
                QJsonObject o = stroke.toObject();
                if (!m_joints) {
                    o.remove(QStringLiteral("joint_start"));
                    o.remove(QStringLiteral("joint_end"));
                }
                add(o[QStringLiteral("id")].toString(), {QStringLiteral("stroke"), place, layerId, hash(o)});
            }
        }
        for (const auto& value : page[QStringLiteral("objects")].toArray()) {
            QJsonObject o = value.toObject();
            QString layer = o.take(QStringLiteral("layer")).toString();
            if (canvas && !layer.isEmpty()) layer = layerNow(layer, "below");
            add(o[QStringLiteral("id")].toString(), {o[QStringLiteral("type")].toString(), place, layer, hash(o)});
        }
        for (const auto& value : page[QStringLiteral("deleted")].toArray()) {
            for (const auto& id : value.toObject()[QStringLiteral("ids")].toArray()) deleted[place] << id.toString();
        }
        if (const auto gone = deleted.constFind(place); gone != deleted.cend()) {
            for (auto it = items.cbegin(); it != items.cend(); ++it) {
                if (it->place == place && gone->contains(it.key())) {
                    problems << QStringLiteral("%1 %2 is on %3 and noted as deleted there").arg(it->kind, it.key(), place);
                }
            }
        }
    }
};

/// The same notebook on several devices.
class NotebookCopies {
public:
    /// Everything follows from @p number.
    /// @p apart: each in a folder of its own, all with the same name.
    NotebookCopies(const QString& folder, quint64 number, bool edgeless, int devices = 2, int before = 25, bool apart = false)
        : m_folder(folder), m_number(number), m_apart(apart)
    {
        s_nowMs = kStart;
        {
            const OnDevice device(*this, -1);
            std::unique_ptr<Document> doc =
                Document::createNew(QStringLiteral("Notebook %1").arg(number),
                                    edgeless ? Document::Mode::Edgeless : Document::Mode::Paged);
            while (!edgeless && doc->pageCount() < 4) {
                doc->addPage();
            }
            QDir().mkpath(folder);
            change(*doc, -1, before);
            doc->saveBundle(path(-1));
        }
        for (int i = 0; i < devices; ++i) {
            BundleSave::copyFolder(path(-1), path(i));
        }
    }

    /// The notebook of device @p i; -1: as it was before they parted.
    QString path(int i) const
    {
        return QStringLiteral("%1/%2%3.snb").arg(m_folder, i < 0 ? QStringLiteral("before") : QStringLiteral("device%1").arg(i),
                                                 QLatin1String(m_apart ? "/Notebook" : ""));
    }

    /// @p steps changes on device @p i, saved now and then. @return false if it can't be opened or saved.
    bool edit(int i, int steps)
    {
        const OnDevice device(*this, i);
        std::unique_ptr<Document> doc = Document::loadBundle(path(i));
        if (!doc) return false;
        change(*doc, i, steps);
        return doc->saveBundle(path(i));
    }

    /// Something else on device @p i, or -1.
    template <typename Do>
    auto on(int i, Do what)
    {
        ++m_rounds;  // for ids of its own
        const OnDevice device(*this, i);
        s_nowMs += 1000;
        return what();
    }

    /// What is changed from now on is changed through two views, as with two panes.
    bool twoViews = false;

    /// Time goes by on all devices.
    static void wait(qint64 ms) { s_nowMs += ms; }

    /// Canvas: tiles that were empty for a while on device @p i, though not before.
    QSet<QString> emptied(int i) const { return m_emptied.value(i); }

    /// What was done, a line each.
    const QStringList& log() const { return m_log; }
    const std::array<int, RandomEdits::Kinds>& done() const { return m_done; }

private:
    static constexpr qint64 kStart = 1798761600000;  // 2027-01-01, and then a step a second

    void change(Document& doc, int i, int steps)
    {
        RandomEdits edits(doc, m_number * 1000 + quint64(++m_rounds));
        if (twoViews) {
            edits.useTwoViews();
        }
        for (int n = 0; n < steps; ++n) {
            s_nowMs += 1000;
            s_input.nowNs += 1000000000;  // never back, not for the next notebook either
            m_log << QStringLiteral("%1: %2").arg(i < 0 ? QStringLiteral("before") : QStringLiteral("device%1").arg(i),
                                                  edits.step());
            if (i >= 0 && doc.isEdgeless()) noteEmptied(doc, i);
            // Undo goes on after a save, and must then take back what is on the disk
            if (n % 10 == 9) {
                doc.saveBundle(path(i));
                m_log << QStringLiteral("  saved");
            }
        }
        for (size_t k = 0; k < m_done.size(); ++k) m_done[k] += edits.done()[k];
    }

    void noteEmptied(Document& doc, int i)
    {
        QSet<QString> now;
        for (const auto& tile : doc.allKnownTileCoords()) {
            now << QStringLiteral("%1,%2").arg(tile.first).arg(tile.second);
        }
        if (m_before.isEmpty()) {
            const QStringList before = NotebookContents::read(path(-1)).places;
            m_before = QSet<QString>(before.cbegin(), before.cend());
        }
        m_emptied[i] += m_before - now;
    }

    /// While it lives, this is another device: its id, its clock, its new ids.
    class OnDevice {
    public:
        OnDevice(NotebookCopies& copies, int i)
            : m_root(DeviceStore::root())
            , m_ids(copies.m_number * 1000 + 500 + quint64(copies.m_rounds))
            , m_clock(Revision::clock)
        {
            DeviceStore::setRoot(copies.m_folder + QStringLiteral("/store%1").arg(i));
            // Clocks are never quite the same
            s_aheadMs = i * 1700;
            InputSystem::answerWith(&s_input);  // two clicks a second apart are no double click
            Revision::clock = [] { return QDateTime::fromMSecsSinceEpoch(s_nowMs + s_aheadMs, QTimeZone::utc()); };
        }
        ~OnDevice()
        {
            Revision::clock = m_clock;
            InputSystem::answerWith(nullptr);
            DeviceStore::setRoot(m_root);
        }
        Q_DISABLE_COPY(OnDevice)

    private:
        QString m_root;
        NewId::Row m_ids;
        QDateTime (*m_clock)();
    };

    static inline qint64 s_nowMs = 0;
    static inline qint64 s_aheadMs = 0;
    static inline InputSystem::Answers s_input;

    QString m_folder;
    quint64 m_number;
    bool m_apart;
    int m_rounds = 0;
    QSet<QString> m_before;
    QMap<int, QSet<QString>> m_emptied;
    QStringList m_log;
    std::array<int, RandomEdits::Kinds> m_done{};
};
