// ============================================================================
// ContainerMerge - Implementation
// ============================================================================

#include "ContainerMerge.h"

#include "StrokeMerge.h"

#include "../core/BundleAssets.h"
#include "../core/Page.h"
#include "../core/UnknownFields.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>

namespace Merge {

namespace {

const QString kLayers = QStringLiteral("layers");
const QString kObjects = QStringLiteral("objects");
const QString kStrokes = QStringLiteral("strokes");
const QString kId = QStringLiteral("id");
const QString kLayer = QStringLiteral("layer");

constexpr double kShift = 24;       // of a copy
constexpr double kTileSize = 1024;  // see docs/FORMAT_V4.md

QString idOf(const QJsonValue& value)
{
    return value.toObject().value(kId).toString();
}

QByteArray compact(const QJsonObject& json)
{
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}

/// The things in a list of the file, with their order.
struct List {
    QStringList order;
    QHash<QString, QJsonObject> things;

    static List of(const QJsonValue& value)
    {
        List list;
        const QJsonArray array = value.toArray();
        for (const auto& entry : array) {
            const QString id = idOf(entry);
            if (!id.isEmpty() && !list.things.contains(id)) {
                list.order.append(id);
                list.things.insert(id, entry.toObject());
            }
        }
        return list;
    }
    bool has(const QString& id) const { return things.contains(id); }
};

QStringList filtered(const QStringList& ids, const std::function<bool(const QString&)>& keep)
{
    QStringList left;
    std::copy_if(ids.cbegin(), ids.cend(), std::back_inserter(left), keep);
    return left;
}

/// Whose order counts, of what both have.
int leading(const Pair& pair, const QString& key, const List (&lists)[2], const List& base)
{
    QStringList shared[2];
    for (const int side : {0, 1}) {
        shared[side] = filtered(lists[side].order, [&](const QString& id) { return lists[1 - side].has(id); });
    }
    if (shared[0] == shared[1]) {
        return 1;
    }
    const auto asBefore = [&](int side) {
        const auto inBoth = [&](const QString& id) { return base.has(id) && lists[0].has(id) && lists[1].has(id); };
        return pair.base().has_value() && filtered(lists[side].order, inBoth) == filtered(base.order, inBoth);
    };
    return pair.pick(pair.changed(0, key), pair.changed(1, key), asBefore(0), asBefore(1)).side;
}

} // namespace

// ===== The file =====

File File::of(const QJsonObject& json, const Revision& other)
{
    File file;
    file.json = contentOf(json);
    file.deleted = ChangeList::read(json.value(QLatin1String("deleted")).toArray());
    file.changed = ChangeList::read(json.value(QLatin1String("changed")).toArray());
    file.json.remove(QStringLiteral("deleted"));
    file.json.remove(QStringLiteral("changed"));
    file.from[0] = Revision::read(json);
    file.from[1] = other;
    return file;
}

QJsonObject File::finished() const
{
    QJsonObject content = json;
    content[QStringLiteral("deleted")] = ChangeList::write(deleted);
    content[QStringLiteral("changed")] = ChangeList::write(changed);
    content[QStringLiteral("gone")] = QJsonArray::fromStringList(gone);
    const Revision revision = Revision::merged(from[0], from[1], compact(content));

    QHash<QString, ChangeStamp> all = deleted;
    for (const QString& id : gone) {
        all.insert(id, revision.stamp());
    }
    QJsonObject result = json;
    if (!all.isEmpty()) {
        result[QStringLiteral("deleted")] = ChangeList::write(all);
    }
    if (!changed.isEmpty()) {
        result[QStringLiteral("changed")] = ChangeList::write(changed);
    }
    revision.write(result);
    return result;
}

bool settleTile(QJsonObject& tile)
{
    QJsonArray layers;
    const QJsonArray all = tile.value(kLayers).toArray();
    for (const auto& layer : all) {
        if (!layer.toObject().value(kStrokes).toArray().isEmpty()) {
            layers.append(layer);
        }
    }
    static constexpr const char* kNothing[] = {
        "coord_x", "coord_y", "empty", "layers", "objects", "assets", "deleted", "changed",
        Revision::kNumber, Revision::kBy, Revision::kAt, Revision::kKnown};
    const bool empty = layers.isEmpty() && tile.value(kObjects).toArray().isEmpty()
        && UnknownFields::of(tile, kNothing).isEmpty();
    if (empty) {
        tile[QStringLiteral("empty")] = true;
        tile[kLayers] = QJsonArray();
        tile.remove(kObjects);
        tile.remove(QStringLiteral("assets"));
    } else {
        tile.remove(QStringLiteral("empty"));
    }
    return empty;
}

// ===== Objects =====

QJsonObject objectPart(const QJsonObject& object, const QString& part)
{
    QJsonObject fields;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key() != QLatin1String("layerAffinity") && Page::objectPart(it.key()) == part) {
            fields.insert(it.key(), it.value());
        }
    }
    return fields;
}

void takePart(QJsonObject& object, const QJsonObject& from, const QString& part)
{
    const QJsonObject old = objectPart(object, part);
    for (auto it = old.constBegin(); it != old.constEnd(); ++it) {
        object.remove(it.key());
    }
    const QJsonObject fields = objectPart(from, part);
    for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
        object.insert(it.key(), it.value());
    }
}

std::optional<QJsonObject> conflictCopy(const QJsonObject& loser, const QJsonObject& winner)
{
    const auto differ = [&](const char* field) {
        return !same(loser.value(QLatin1String(field)), winner.value(QLatin1String(field)));
    };
    const QString type = loser.value(QLatin1String("type")).toString();
    bool matters = differ("type");
    if (type == QLatin1String("textbox")) {
        matters = matters || (differ("text") && !loser.value(QLatin1String("text")).toString().trimmed().isEmpty());
    } else if (type == QLatin1String("link")) {
        matters = matters || differ("description") || differ("slots") || differ("region");
    } else if (type != QLatin1String("image") && type != QLatin1String("ocr_text")) {  // (older versions)
        matters = matters || objectPart(loser, QString()) != objectPart(winner, QString());
    }
    if (!matters) {
        return {};
    }
    QJsonObject copy = loser;
    const QByteArray content = compact(objectPart(loser, QString()));
    copy[kId] = madeId(idOf(loser), QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex()));
    // Made of ink: it goes back to it once, unless this one was made of more
    const QLatin1String ink("ink");
    const auto strokesOf = [&](const QJsonObject& box) {
        QSet<QString> ids;
        const QJsonArray strokes = box.value(ink).toObject().value(QLatin1String("strokes")).toArray();
        for (const auto& stroke : strokes) ids.insert(stroke.toObject().value(kId).toString());
        return ids;
    };
    if (copy.contains(ink) && strokesOf(winner).contains(strokesOf(loser))) {
        copy.remove(ink);
    }
    for (const char* axis : {"x", "y"}) {
        const double at = loser.value(QLatin1String(axis)).toDouble();
        // It stays in its tile, and on its page
        copy[QLatin1String(axis)] = at + kShift < kTileSize ? at + kShift : at - kShift;
    }
    return copy;
}

// ===== Pages and tiles =====

namespace {

class Merger {
public:
    Merger(const Pair& pair, const CanvasLayers* canvas, Counts& counts)
        : m_pair(pair), m_canvas(canvas), m_counts(counts), m_strokes(pair)
    {
        for (const int side : {0, 1}) {
            m_layers[side] = List::of(pair.json(side).value(kLayers));
            m_objects[side] = List::of(pair.json(side).value(kObjects));
        }
        if (pair.base()) {
            m_baseLayers = List::of(pair.base()->value(kLayers));
            m_baseObjects = List::of(pair.base()->value(kObjects));
        }
    }

    File run()
    {
        m_file.from[0] = m_pair.revision(0);
        m_file.from[1] = m_pair.revision(1);
        m_counts.maybeBack += m_strokes.maybeBack();
        fields();
        chooseLayers();
        objects();
        layers();
        lists();
        if (m_canvas) {
            settleTile(m_file.json);
        }
        return m_file;
    }

private:
    // ----- Layers -----

    bool hasLayer(const QString& id) const { return m_canvas ? m_canvas->has(id) : m_present.contains(id); }

    void chooseLayers()
    {
        if (!m_canvas) {
            for (const int side : {0, 1}) {
                for (const QString& id : std::as_const(m_layers[side].order)) {
                    const bool inBase = m_baseLayers.has(id);
                    // A new name alone doesn't bring back a deleted layer
                    if (m_layers[1 - side].has(id) || m_pair.stays(side, id, {}, inBase, inBase)) {
                        m_present.insert(id);
                    }
                }
            }
        }
        QSet<QString> needed;
        const auto into = [this](const QString& id) { return m_canvas && !id.isEmpty() ? m_canvas->into(id) : id; };
        for (auto it = m_strokes.result().cbegin(); it != m_strokes.result().cend(); ++it) {
            const QString a = into(it->layer[0]);
            const QString b = into(it->layer[1]);
            QString layer = b.isEmpty() ? a : b;
            if (!a.isEmpty() && !b.isEmpty() && a != b) {
                layer = hasLayer(a) != hasLayer(b) ? (hasLayer(a) ? a : b) : hasLayer(b) ? b : std::min(a, b);
            }
            if (!hasLayer(layer)) {
                m_canvas ? m_canvas->need(layer) : void(needed.insert(layer));
            }
            m_onLayer[layer].insert(it.key());
        }
        m_present.unite(needed);
        if (!m_canvas && m_present.isEmpty()) {
            // Each has deleted what the other one kept
            QStringList all = m_layers[0].order + m_layers[1].order;
            all.sort();
            if (!all.isEmpty()) {
                m_present.insert(all.first());
            }
        }
    }

    QStringList layerOrder() const
    {
        if (m_canvas) {
            QStringList ids(m_onLayer.keyBegin(), m_onLayer.keyEnd());
            std::sort(ids.begin(), ids.end(), [this](const QString& a, const QString& b) {
                const int x = m_canvas->position(a);
                const int y = m_canvas->position(b);
                return x != y ? x < y : a < b;
            });
            return ids;
        }
        const auto present = [this](const QString& id) { return m_present.contains(id); };
        return mergeOrder(filtered(m_layers[0].order, present), filtered(m_layers[1].order, present),
                          leading(m_pair, kLayers, m_layers, m_baseLayers) == 1, [](const QString& id) { return id; });
    }

    void layers()
    {
        const QStringList strokes = mergeOrder(m_strokes.order(0), m_strokes.order(1), true,
                                               [this](const QString& id) { return m_strokes.key(id); });
        QHash<QString, QJsonArray> strokesOf;
        for (auto it = m_onLayer.cbegin(); it != m_onLayer.cend(); ++it) {
            QJsonArray& list = strokesOf[it.key()];
            for (const QString& id : strokes) {
                if (it->contains(id)) {
                    list.append(m_strokes.result().value(id).json);
                }
            }
        }
        const QStringList order = layerOrder();
        QJsonArray list;
        for (const QString& id : order) {
            QJsonObject layer = m_layers[1].things.value(id, m_layers[0].things.value(id));
            layer[kId] = id;
            if (m_layers[0].has(id) && m_layers[1].has(id)) {
                const QJsonObject older = m_layers[0].things.value(id);
                const QJsonObject newer = m_layers[1].things.value(id);
                const QJsonObject before = m_baseLayers.things.value(id);
                for (const QString& name : names(older, newer)) {
                    if (name != kStrokes) {
                        pickField(layer, name, id + QLatin1Char('/') + name, older, newer, before);
                    }
                }
            }
            layer[kStrokes] = strokesOf.value(id);
            list.append(layer);
        }
        m_file.json[kLayers] = list;

        if (m_canvas) {
            return;
        }
        const auto active = [this](int side) {
            return m_layers[side].order.value(m_pair.json(side).value(QLatin1String("activeLayerIndex")).toInt());
        };
        const qsizetype index = std::max(order.indexOf(active(1)), order.indexOf(active(0)));
        m_file.json[QStringLiteral("activeLayerIndex")] = std::max<qsizetype>(index, 0);
    }

    // ----- Objects -----

    void objects()
    {
        QHash<QString, QJsonObject> left;
        QList<QJsonObject> copies;
        for (const int side : {0, 1}) {
            for (const QString& id : std::as_const(m_objects[side].order)) {
                if (left.contains(id)) {
                    continue;
                }
                const QJsonObject own = m_objects[side].things.value(id);
                if (m_objects[1 - side].has(id)) {
                    left.insert(id, mergeObject(id, copies));
                    continue;
                }
                const bool inBase = m_baseObjects.has(id);
                if (m_pair.stays(side, id, {id, id + QStringLiteral("/place"), id + QStringLiteral("/size")},
                                 inBase, m_baseObjects.things.value(id) == own)) {
                    left.insert(id, own);
                    m_counts.maybeBack += m_pair.longApart() && !inBase && !m_pair.deleted(1 - side, id);
                }
            }
        }
        const auto isLeft = [&left](const QString& id) { return left.contains(id); };
        const auto before = m_objects[0].order + m_objects[1].order;
        for (const QString& id : before) {
            if (!left.contains(id)) {
                m_objectsGone.insert(id);
            }
        }
        QStringList order = mergeOrder(filtered(m_objects[0].order, isLeft), filtered(m_objects[1].order, isLeft),
                                       true, [](const QString& id) { return id; });
        std::sort(copies.begin(), copies.end(), [](const QJsonObject& a, const QJsonObject& b) { return idOf(a) < idOf(b); });
        for (const QJsonObject& copy : std::as_const(copies)) {
            const QString id = idOf(copy);
            if (!left.contains(id) && !m_pair.deleted(0, id) && !m_pair.deleted(1, id)) {
                left.insert(id, copy);
                order.append(id);
                ++m_counts.conflictCopies;
            }
        }
        QJsonArray list;
        for (const QString& id : std::as_const(order)) {
            QJsonObject object = left.value(id);
            const QString layer = object.value(kLayer).toString();
            // On a canvas, the notebook says where it belongs then
            if (!m_canvas && !layer.isEmpty() && !hasLayer(layer)) {
                object[kLayer] = layerBelow(layer);
            }
            list.append(object);
            m_presentObjects.insert(id);
        }
        if (!list.isEmpty()) {
            m_file.json[kObjects] = list;
        }
    }

    QString layerBelow(const QString& id) const
    {
        for (const int side : {1, 0}) {
            for (qsizetype at = m_layers[side].order.indexOf(id); at >= 0; --at) {
                if (m_present.contains(m_layers[side].order.at(at))) {
                    return m_layers[side].order.at(at);
                }
            }
        }
        const QStringList order = layerOrder();
        return m_layers[0].has(id) || m_layers[1].has(id) ? order.value(0) : id;
    }

    QJsonObject mergeObject(const QString& id, QList<QJsonObject>& copies)
    {
        const QJsonObject older = m_objects[0].things.value(id);
        const QJsonObject newer = m_objects[1].things.value(id);
        QJsonObject result = newer;
        if (older == newer) {
            return result;
        }
        const QJsonObject before = m_baseObjects.things.value(id);
        for (const QString& part : {QString(), QStringLiteral("/place"), QStringLiteral("/size")}) {
            const QJsonObject a = objectPart(older, part);
            const QJsonObject b = objectPart(newer, part);
            if (a == b) {
                continue;
            }
            const Choice choice = m_pair.pick(id + part, a, b, objectPart(before, part));
            const QJsonObject& winner = choice.side == 1 ? newer : older;
            const QJsonObject& loser = choice.side == 1 ? older : newer;
            takePart(result, winner, part);
            if (part.isEmpty() && choice.conflict) {
                if (const std::optional<QJsonObject> copy = conflictCopy(loser, winner)) {
                    copies.append(*copy);
                }
            }
        }
        return result;
    }

    // ----- The rest -----

    static QStringList names(const QJsonObject& a, const QJsonObject& b)
    {
        QStringList names = a.keys();
        const QStringList more = b.keys();
        for (const QString& name : more) {
            if (!a.contains(name)) {
                names.append(name);
            }
        }
        return names;
    }

    void pickField(QJsonObject& into, const QString& name, const QString& key,
                   const QJsonObject& older, const QJsonObject& newer, const QJsonObject& before) const
    {
        const QJsonValue a = older.value(name);
        const QJsonValue b = newer.value(name);
        const QJsonValue value = same(a, b) || m_pair.pick(key, a, b, before.value(name)).side == 1 ? b : a;
        value.isUndefined() ? into.remove(name) : void(into[name] = value);
    }

    void fields()
    {
        static constexpr const char* kOthers[] = {
            "layers", "objects", "deleted", "changed", "activeLayerIndex", "empty", "assets",
            Revision::kNumber, Revision::kBy, Revision::kAt, Revision::kKnown};
        const QJsonObject& older = m_pair.json(0);
        const QJsonObject& newer = m_pair.json(1);
        const QJsonObject before = m_pair.base().value_or(QJsonObject());
        QHash<QString, int> sides;  // what belongs together comes from the same one
        const auto partOf = [](const QJsonObject& json, const QString& part) {
            QJsonObject fields;
            for (auto it = json.constBegin(); it != json.constEnd(); ++it) {
                if (Page::pagePart(it.key()) == part) {
                    fields.insert(it.key(), it.value());
                }
            }
            return fields;
        };
        for (const QString& name : names(older, newer)) {
            if (UnknownFields::contains(kOthers, name)) {
                continue;
            }
            const QString part = Page::pagePart(name);
            // An empty tile knows nothing of the rest
            const bool nothing[2] = {older.value(QLatin1String("empty")).toBool(), newer.value(QLatin1String("empty")).toBool()};
            if (nothing[0] != nothing[1]) {
                const QJsonValue value = (nothing[0] ? newer : older).value(name);
                if (!value.isUndefined()) {
                    m_file.json[name] = value;
                }
            } else if (part.isEmpty()) {
                pickField(m_file.json, name, name, older, newer, before);
            } else {
                if (!sides.contains(part)) {
                    const QJsonObject a = partOf(older, part);
                    const QJsonObject b = partOf(newer, part);
                    sides[part] = a == b ? 1 : m_pair.pick(part, a, b, partOf(before, part)).side;
                }
                const QJsonValue value = (sides[part] == 1 ? newer : older).value(name);
                if (!value.isUndefined()) {
                    m_file.json[name] = value;
                }
            }
        }
        QStringList assets = BundleAssets::listed(newer);
        const QStringList more = BundleAssets::listed(older);
        for (const QString& file : more) {
            if (!assets.contains(file)) {
                assets.append(file);
            }
        }
        if (!assets.isEmpty()) {
            assets.sort();
            m_file.json[QStringLiteral("assets")] = QJsonArray::fromStringList(assets);
        }
    }

    void lists()
    {
        const auto isStroke = [this](const QString& id) { return m_strokes.result().contains(id); };
        const QStringList strokesGone = m_strokes.gone();
        QSet<QString> gone(strokesGone.cbegin(), strokesGone.cend());
        gone.unite(m_objectsGone);
        QSet<QString> layers;
        if (!m_canvas) {
            for (const List& list : m_layers) {
                for (const QString& id : list.order) {
                    m_present.contains(id) ? layers.insert(id) : gone.insert(id);
                }
            }
        } else {
            layers = QSet<QString>(m_onLayer.keyBegin(), m_onLayer.keyEnd());
        }
        for (const int side : {0, 1}) {
            for (auto it = m_pair.deletions(side).cbegin(); it != m_pair.deletions(side).cend(); ++it) {
                if (!isStroke(it.key()) && !m_presentObjects.contains(it.key()) && !layers.contains(it.key())) {
                    ChangeStamp& last = m_file.deleted[it.key()];
                    last = std::max(last, it.value());
                }
            }
            for (auto it = m_pair.changes(side).cbegin(); it != m_pair.changes(side).cend(); ++it) {
                const QString id = it.key().section(QLatin1Char('/'), 0, 0);
                // Changed and then deleted here, but kept as the other one has it
                const bool ofOther = m_presentObjects.contains(id) && !m_objects[side].has(id)
                    && m_objects[1 - side].has(id);
                if (!isStroke(id) && !ofOther
                    && (!gone.contains(id) || (id == it.key() && m_objectsGone.contains(id)))) {
                    ChangeStamp& last = m_file.changed[it.key()];
                    last = std::max(last, it.value());
                }
            }
        }
        for (auto it = m_strokes.changes().cbegin(); it != m_strokes.changes().cend(); ++it) {
            m_file.changed.insert(it.key(), it.value());
        }
        for (const QString& id : std::as_const(gone)) {
            if (!m_file.deleted.contains(id)) {
                m_file.gone.append(id);
            }
        }
        m_file.gone.sort();
    }

    const Pair& m_pair;
    const CanvasLayers* m_canvas;
    Counts& m_counts;
    Strokes m_strokes;
    List m_layers[2];
    List m_objects[2];
    List m_baseLayers;
    List m_baseObjects;
    QSet<QString> m_present;              ///< Layers; not on a canvas
    QMap<QString, QSet<QString>> m_onLayer;
    QSet<QString> m_presentObjects;
    QSet<QString> m_objectsGone;
    File m_file;
};

} // namespace

File mergeContainer(const Pair& pair, const CanvasLayers* canvas, Counts& counts)
{
    return Merger(pair, canvas, counts).run();
}

} // namespace Merge
