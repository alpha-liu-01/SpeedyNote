#include "InkRemake.h"

#include "InkToText.h"
#include "../core/NewId.h"
#include "../core/Revision.h"
#include "../core/Page.h"
#include "../layers/VectorLayer.h"
#include "../viewport/tools/StrokeTiles.h"

#include <QJsonArray>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace {

using InkRemake::Ink;
using InkRemake::Piece;
using InkRemake::Where;

UndoAction::StrokeSegment segmentOf(const Where& where, const Piece& piece)
{
    UndoAction::StrokeSegment segment;
    segment.pageIndex = where.page;
    segment.tileCoord = piece.tile;
    segment.layerIndex = piece.layer;
    segment.zIndex = piece.place;
    segment.stroke = piece.stroke;
    return segment;
}

/// @p now instead of those pieces, as far below or above the others. @p ids: see StrokeTiles::piecesFor()
void replace(const Document& document, UndoAction& action, const Where& where, const QVector<Piece>& pieces, const VectorStroke& now, const StrokeWas::Pieces& ids)
{
    for (const Piece& piece : pieces) {
        action.removedSegments.append(segmentOf(where, piece));
    }
    if (where.page >= 0) {
        action.addedSegments.append(segmentOf(where, {{0, 0}, pieces.first().layer, pieces.first().place, now}));
        return;
    }
    const auto cut = StrokeTiles::piecesFor(&document, now, ids);
    for (const auto& [tile, stroke] : cut) {
        const auto before = std::find_if(pieces.cbegin(), pieces.cend(), [&tile = tile](const Piece& piece) { return piece.tile == tile; });
        action.addedSegments.append(segmentOf(where, {tile, pieces.first().layer, before == pieces.cend() ? -1 : before->place, stroke}));
    }
}

QString layerIdOf(const Document& document, const Page* page, int layer)
{
    if (!document.isEdgeless()) {
        return page && layer < page->layerCount() ? page->layer(layer)->id : QString();
    }
    const auto& layers = document.edgelessLayers();
    return layer < int(layers.size()) ? layers[size_t(layer)].id : QString();
}

/// On a canvas, hiding and locking a layer is the notebook's. Tiles have copies
bool mayChange(const Document& document, const Page& page, int layer)
{
    if (document.isEdgeless()) {
        const auto& layers = document.edgelessLayers();
        if (layer < int(layers.size()) && (!layers[size_t(layer)].visible || layers[size_t(layer)].locked)) {
            return false;
        }
    }
    const VectorLayer* own = page.layer(layer);
    return own && own->visible && !own->locked;
}

/// Ink of a text box, where that is now. Nothing if it can't be read
struct BoxInk {
    struct Stroke {
        VectorStroke stroke;
        StrokeWas::Pieces ids;
        QString layer;
        int place = -1;
    };
    QVector<Stroke> strokes;
};
/// @p page: its id, if it is on one. What was moved gets other ids, as any stroke that is moved
BoxInk inkOf(const TextBoxObject& box, const QPointF& origin, const QString& page)
{
    BoxInk result;
    const QJsonArray at = box.ink.value(QLatin1String("at")).toArray();
    const double turned = box.ink.value(QLatin1String("turned")).toDouble();
    const QPointF before(at.at(0).toDouble(), at.at(1).toDouble()), now = box.position + origin;
    QTransform move;
    const bool isMoved = (now - before).manhattanLength() > 1e-6 || turned != box.rotation;
    const bool isElsewhere = isMoved || box.ink.value(QLatin1String("page")).toString() != page;
    if (isMoved) {
        // (around the middle of the box, as it is drawn)
        const QPointF middle(box.size.width() / 2, box.size.height() / 2);
        move.translate(now.x() + middle.x(), now.y() + middle.y());
        move.rotate(box.rotation - turned);
        move.translate(-before.x() - middle.x(), -before.y() - middle.y());
    }
    const QJsonArray strokes = box.ink.value(QLatin1String("strokes")).toArray();
    const QJsonArray layers = box.ink.value(QLatin1String("layers")).toArray();
    const QJsonArray places = box.ink.value(QLatin1String("places")).toArray();
    const QJsonObject pieces = box.ink.value(QLatin1String("pieces")).toObject();
    const QString where = QStringLiteral("%1 %2 %3 %4 %5").arg(box.id, page).arg(now.x(), 0, 'f', 3).arg(now.y(), 0, 'f', 3).arg(box.rotation);
    for (qsizetype i = 0; i < strokes.size(); ++i) {
        BoxInk::Stroke one;
        one.stroke = VectorStroke::fromJson(strokes[i].toObject());
        if (one.stroke.points.isEmpty()) {
            continue;
        }
        if (isMoved) {
            one.stroke.move([&move](const QPointF& point) { return move.map(point); });
        }
        one.stroke = one.stroke.asWritten();
        if (isElsewhere) {
            one.stroke.id = NewId::from(one.stroke.id, where);
            one.ids = {{one.stroke.id, {}}};
        } else {
            const VectorStroke kept = VectorStroke::fromJson(strokes[i].toObject());
            const StrokeWas::Pieces written = StrokeWas::piecesIn(pieces.value(QString::number(i)).toArray());
            one.ids = kept.isTidied() ? kept.was.all() : !written.isEmpty() ? written : StrokeWas::Pieces{{kept.id, kept.part}};
        }
        one.layer = layers.at(layers.size() == strokes.size() ? i : 0).toString();
        one.place = places.at(i).toInt(-1);
        result.strokes.append(one);
    }
    return result;
}

double paperLineOf(const Document& document, const Where& where)
{
    Page::BackgroundType type = document.defaultBackgroundType;
    int grid = document.defaultGridSpacing, lines = document.defaultLineSpacing;
    if (where.page >= 0) {
        const Page* page = document.page(where.page);
        if (!page) {
            return 0;
        }
        type = page->backgroundType;
        grid = page->gridSpacing;
        lines = page->lineSpacing;
    }
    const int line = type == Page::BackgroundType::Grid ? grid : type == Page::BackgroundType::Lines ? lines : 0;
    // Each tile begins its own, so they only go on over the border if they fit
    return line < 8 || (where.page < 0 && Document::EDGELESS_TILE_SIZE % line != 0) ? 0 : line;
}

/// Calls @p use for each page or tile of it that there is
template <typename Use>
void forEachContainer(Document& document, const Where& where, Use use)
{
    if (where.page >= 0) {
        if (Page* page = document.page(where.page)) {
            use(*page, Document::TileCoord(0, 0));
        }
        return;
    }
    for (const Document::TileCoord& tile : where.tiles) {
        if (Page* page = document.getTile(tile.first, tile.second)) {
            use(*page, tile);
        }
    }
}

} // namespace

// ============================================================================
// Out of the notebook
// ============================================================================

Ink InkRemake::inkAt(Document& document, const Where& where, const QSet<QString>& without)
{
    Ink ink;
    ink.where = where;
    ink.paper.line = paperLineOf(document, where);
    if (where.page >= 0) {
        ink.paper.page = QRectF(QPointF(), document.pageSizeAt(where.page));
    }

    struct Found {
        VectorStroke stroke;
        QVector<Piece> pieces;
        double time = 0;
    };
    std::vector<Found> found;
    const auto isWanted = [&](const QString& id) { return (where.only.isEmpty() || where.only.contains(id)) && !without.contains(id); };
    const auto timeOf = [](const VectorStroke& stroke, double before) {
        for (const StrokePoint& point : stroke.points) {
            if (point.timestamp > 0) {
                return double(point.timestamp);
            }
        }
        return before;  // of old strokes: that of one below
    };
    std::map<int, StrokeTiles::StrokeFollower> followers;
    forEachContainer(document, where, [&](Page& page, const Document::TileCoord& tile) {
        double time = 0;
        for (int l = 0; l < page.layerCount(); ++l) {
            if (!mayChange(document, page, l)) {
                continue;
            }
            const QVector<VectorStroke>& strokes = std::as_const(*page.layer(l)).strokes();
            for (int i = 0; i < strokes.size(); ++i) {
                const VectorStroke& stroke = strokes[i];
                time = timeOf(stroke, time);
                if (stroke.points.isEmpty() || !isWanted(stroke.id)) {
                    continue;
                }
                if (where.page >= 0) {
                    found.push_back({stroke, {{tile, l, i, stroke}}, time});
                    continue;
                }
                auto follower = followers.find(l);
                if (follower == followers.end()) {
                    follower = followers.emplace(std::piecewise_construct, std::forward_as_tuple(l),
                                                 std::forward_as_tuple(&document, l, StrokeTiles::StrokeFollower::Tiles::All)).first;
                }
                const StrokeTiles::WholeStroke whole = follower->second.whole(tile, stroke.id);
                if (whole.isEmpty()) {
                    continue;  // it was there already
                }
                Found one{whole.joined(), {}, time};
                const auto all = whole.all();
                bool isFree = true;
                for (const StrokeTiles::StrokePiece& piece : all) {
                    isFree = isFree && !without.contains(piece.stroke.id);
                    one.pieces.append({piece.tile, l, -1, piece.stroke});
                }
                if (isFree) {
                    found.push_back(std::move(one));
                }
            }
        }
    });
    if (where.page < 0) {
        // Where each piece is in its layer, for undo
        std::map<std::pair<Document::TileCoord, int>, QHash<QString, int>> places;
        for (Found& one : found) {
            for (Piece& piece : one.pieces) {
                QHash<QString, int>& own = places[{piece.tile, piece.layer}];
                if (own.isEmpty()) {
                    const Page* page = document.getTile(piece.tile.first, piece.tile.second);
                    const VectorLayer* layer = page ? page->layer(piece.layer) : nullptr;
                    for (int i = 0; layer && i < layer->strokes().size(); ++i) {
                        own.insert(layer->strokes()[i].id, i);
                    }
                }
                piece.place = own.value(piece.stroke.id, -1);
            }
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.time < b.time; });
    for (Found& one : found) {
        StrokeWas::Pieces ids;
        if (one.stroke.isTidied()) {
            ids = one.stroke.was.all();
        } else {
            for (const Piece& piece : std::as_const(one.pieces)) {
                ids.append({piece.stroke.id, piece.stroke.part});
            }
        }
        ink.ids.append(ids);
        ink.strokes.append(one.stroke.asWritten());
        ink.pieces.append(std::move(one.pieces));
    }
    if (where.page >= 0) {
        if (const Page* page = document.page(where.page)) {
            ink.lines = page->inkText.linesOn(*page);
        }
    } else {
        const auto all = InkOnCanvas::linesOf(document, where.tiles);
        for (const InkOnCanvas::Line& line : all) {
            ink.lines.append(line.line);
        }
    }
    return ink;
}

// ============================================================================
// Tidied
// ============================================================================

std::optional<UndoAction> InkRemake::tidied(const Document& document, const Ink& ink, const QVector<QVector<QPointF>>& to)
{
    UndoAction action;
    action.type = UndoAction::RemakeInk;
    const qint64 time = Revision::clock().toMSecsSinceEpoch();
    for (qsizetype i = 0; i < ink.strokes.size() && i < to.size(); ++i) {
        const VectorStroke& written = ink.strokes[i];
        const bool wasTidied = ink.pieces[i].first().stroke.isTidied();
        bool moves = to[i].size() == written.points.size();
        if (moves) {
            moves = false;
            for (qsizetype k = 0; k < to[i].size() && !moves; ++k) {
                const QPointF by = to[i][k] - written.points[k].pos;
                moves = std::abs(by.x()) > 0.01 || std::abs(by.y()) > 0.01;
            }
        }
        if (!moves) {
            if (wasTidied) {
                replace(document, action, ink.where, ink.pieces[i], written, ink.ids[i]);
            }
            continue;
        }
        VectorStroke now = written;
        QVector<QPointF> was;
        was.reserve(now.points.size());
        for (qsizetype k = 0; k < now.points.size(); ++k) {
            was.append(now.points[k].pos);
            now.points[k].pos = {std::round(to[i][k].x() * 1000) / 1000, std::round(to[i][k].y() * 1000) / 1000};
        }
        now.id = NewId::make();
        now.part = {};
        now.was = StrokeWas(written.id, was, time, written.part).withPieces(ink.ids[i].size() > 1 ? ink.ids[i] : StrokeWas::Pieces(), 0);
        now.updateBoundingBox();
        replace(document, action, ink.where, ink.pieces[i], now, {});
    }
    return action.removedSegments.isEmpty() ? std::nullopt : std::optional(action);
}

// ============================================================================
// Text
// ============================================================================

std::optional<UndoAction> InkRemake::asText(const Document& document, const Ink& ink, const QString& font, int* formulas)
{
    // (as it is now: that is what was read, and what the text stands for)
    QVector<VectorStroke> strokes;
    QHash<QString, int> numberOf;
    for (int i = 0; i < ink.pieces.size(); ++i) {
        if (ink.where.page >= 0) {
            strokes.append(ink.pieces[i].first().stroke);
        } else {
            StrokeTiles::WholeStroke whole;
            for (const Piece& piece : ink.pieces[i]) {
                whole.pieces.append({piece.tile, piece.stroke});
            }
            strokes.append(whole.joined());
        }
        for (const Piece& piece : ink.pieces[i]) {
            numberOf.insert(piece.stroke.id, i);
        }
    }
    const Page* page = ink.where.page >= 0 ? document.page(ink.where.page) : nullptr;
    std::vector<InkToText::Made> made = InkToText::made(strokes, numberOf, ink.lines, {font, ink.where.only.isEmpty(), ink.paper.line, page ? document.pageSizeAt(ink.where.page).width() : 0}, formulas);

    UndoAction action;
    action.type = UndoAction::RemakeInk;
    for (InkToText::Made& one : made) {
        TextBoxObject& box = *one.box;
        if (page) {
            const QSizeF paper = document.pageSizeAt(ink.where.page);
            box.position = {std::clamp(box.position.x(), 0.0, std::max(0.0, paper.width() - box.size.width())),
                            std::clamp(box.position.y(), 0.0, std::max(0.0, paper.height() - box.size.height()))};
        }
        std::sort(one.strokes.begin(), one.strokes.end());
        QJsonArray kept, layers, places;
        QJsonObject pieces;
        int layer = 0;
        for (const int i : std::as_const(one.strokes)) {
            const Piece& first = ink.pieces[i].first();
            if (ink.pieces[i].size() > 1 && !strokes[i].isTidied()) {
                pieces[QString::number(kept.size())] = StrokeWas::toJson(ink.ids[i]);
            }
            kept.append(strokes[i].toJson());
            places.append(first.place);
            layers.append(layerIdOf(document, page, first.layer));
            layer = std::max(layer, first.layer);
            for (const Piece& piece : ink.pieces[i]) {
                action.removedSegments.append(segmentOf(ink.where, piece));
            }
        }
        if (std::all_of(layers.cbegin(), layers.cend(), [&](const QJsonValue& id) { return id == layers.first(); })) {
            layers = {layers.first()};
        }
        box.ink = QJsonObject{{QStringLiteral("at"), QJsonArray{box.position.x(), box.position.y()}}, {QStringLiteral("turned"), box.rotation},
                              {QStringLiteral("layers"), layers}, {QStringLiteral("places"), places}, {QStringLiteral("strokes"), kept}};
        if (page) {
            box.ink[QStringLiteral("page")] = page->uuid;
        }
        if (!pieces.isEmpty()) {
            box.ink[QStringLiteral("pieces")] = pieces;
        }
        // The same on every device, so that there is one if two of them do it
        box.id = NewId::from(strokes[one.strokes.first()].id, QStringLiteral("text"));
        box.setLayerAffinity(layer - 1);

        UndoAction::ChangedObject object;
        object.pageIndex = ink.where.page;
        object.id = box.id;
        const Page* container = page;
        if (!page) {
            object.tileCoord = document.tileCoordForPoint(box.position);
            box.position -= StrokeTiles::tileOrigin(object.tileCoord);
            container = document.isTileLoaded(object.tileCoord) ? document.getTile(object.tileCoord.first, object.tileCoord.second) : nullptr;
        }
        int order = -1;
        if (container) {
            for (const auto& other : container->objects) {
                order = other->getLayerAffinity() == layer - 1 ? std::max(order, other->zOrder) : order;
            }
        }
        box.zOrder = order + 1;
        object.data = box.toJson();
        action.addedObjects.append(object);
    }
    return action.addedObjects.isEmpty() ? std::nullopt : std::optional(action);
}

// ============================================================================
// Back
// ============================================================================

std::optional<UndoAction> InkRemake::asWritten(Document& document, const Where& where, const QSet<QString>& without)
{
    UndoAction action;
    action.type = UndoAction::RemakeInk;
    const Ink ink = inkAt(document, where, without);
    QSet<QString> there;
    for (qsizetype i = 0; i < ink.strokes.size(); ++i) {
        if (ink.pieces[i].first().stroke.isTidied() && ink.strokes[i].id != ink.pieces[i].first().stroke.id) {
            replace(document, action, where, ink.pieces[i], ink.strokes[i], ink.ids[i]);
        }
    }
    forEachContainer(document, where, [&](Page& page, const Document::TileCoord& tile) {
        for (int l = 0; l < page.layerCount(); ++l) {
            for (const VectorStroke& stroke : std::as_const(*page.layer(l)).strokes()) {
                there.insert(stroke.id);
            }
        }
        const QPointF origin = where.page >= 0 ? QPointF() : StrokeTiles::tileOrigin(tile);
        for (const auto& object : page.objects) {
            const auto* box = dynamic_cast<const TextBoxObject*>(object.get());
            if (!box || box->ink.isEmpty() || (!where.only.isEmpty() && !where.only.contains(box->id))) {
                continue;
            }
            const BoxInk own = inkOf(*box, origin, where.page >= 0 ? page.uuid : QString());
            if (own.strokes.isEmpty()) {
                continue;
            }
            UndoAction::ChangedObject gone;
            gone.pageIndex = where.page;
            gone.tileCoord = tile;
            gone.id = box->id;
            gone.data = box->toJson();
            action.removedObjects.append(gone);
            for (const BoxInk::Stroke& one : own.strokes) {
                VectorStroke stroke = one.stroke;
                StrokeWas::Pieces ids = one.ids;
                if (there.contains(stroke.id)) {  // the box was copied
                    stroke.id = NewId::from(stroke.id, box->id);
                    ids = {{stroke.id, {}}};
                }
                there.insert(stroke.id);
                int layer = 0;
                const int count = where.page >= 0 ? page.layerCount() : document.edgelessLayerCount();
                for (int l = 0; l < count; ++l) {
                    layer = layerIdOf(document, &page, l) == one.layer ? l : layer;
                }
                if (where.page >= 0) {
                    action.addedSegments.append(segmentOf(where, {{0, 0}, layer, one.place, stroke}));
                    continue;
                }
                const auto cut = StrokeTiles::piecesFor(&document, stroke, ids);
                for (const auto& [at, piece] : cut) {
                    action.addedSegments.append(segmentOf(where, {at, layer, at == cut.first().first ? one.place : -1, piece}));
                }
            }
        }
    });
    return action.addedSegments.isEmpty() ? std::nullopt : std::optional(action);
}

bool InkRemake::isRemade(const Document& document, const Where& where)
{
    const auto in = [&](const Page& page) {
        for (int l = 0; l < page.layerCount(); ++l) {
            for (const VectorStroke& stroke : page.layer(l)->strokes()) {
                if (stroke.isTidied() && (where.only.isEmpty() || where.only.contains(stroke.id))) {
                    return true;
                }
            }
        }
        return std::any_of(page.objects.cbegin(), page.objects.cend(), [&](const auto& object) {
            const auto* box = dynamic_cast<const TextBoxObject*>(object.get());
            return box && !box->ink.isEmpty() && (where.only.isEmpty() || where.only.contains(box->id));
        });
    };
    if (where.page >= 0) {
        const Page* page = document.isPageLoaded(where.page) ? document.page(where.page) : nullptr;
        return page && in(*page);
    }
    return std::any_of(where.tiles.cbegin(), where.tiles.cend(), [&](const Document::TileCoord& tile) {
        const Page* page = document.isTileLoaded(tile) ? document.getTile(tile.first, tile.second) : nullptr;
        return page && in(*page);
    });
}
