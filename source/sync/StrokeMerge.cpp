// ============================================================================
// StrokeMerge - Implementation
// ============================================================================

#include "StrokeMerge.h"

#include <QJsonArray>

#include <cmath>
#include <limits>

namespace Merge {

namespace {

constexpr double kShortest = 0.5;  // see VectorStroke::MIN_FRAGMENT_LENGTH

double length(const QJsonArray& points)
{
    double sum = 0;
    for (qsizetype i = 1; i < points.size(); ++i) {
        const QJsonObject a = points.at(i - 1).toObject();
        const QJsonObject b = points.at(i).toObject();
        const auto distance = [&](const char* axis) {
            return b.value(QLatin1String(axis)).toDouble() - a.value(QLatin1String(axis)).toDouble();
        };
        sum += std::hypot(distance("x"), distance("y"));
    }
    return sum;
}

} // namespace

Strokes::Side Strokes::read(const QJsonObject& json)
{
    Side side;
    const QJsonArray layers = json.value(QLatin1String("layers")).toArray();
    for (const auto& value : layers) {
        const QJsonObject layer = value.toObject();
        const QJsonArray strokes = layer.value(QLatin1String("strokes")).toArray();
        for (const auto& stroke : strokes) {
            Item item;
            item.json = stroke.toObject();
            item.id = item.json.value(QLatin1String("id")).toString();
            item.layer = layer.value(QLatin1String("id")).toString();
            const qsizetype points = item.json.value(QLatin1String("points")).toArray().size();
            if (item.id.isEmpty() || side.items.contains(item.id)) {
                continue;
            }
            item.root = item.json.value(QLatin1String("part_of")).toString();
            const QJsonArray part = item.json.value(QLatin1String("part")).toArray();
            item.from = part.at(0).toDouble();
            item.to = part.at(1).toDouble();
            if (item.root.isEmpty() || part.size() != 2 || !(item.from >= 0 && item.to > item.from)
                || std::ceil(item.to) - std::floor(item.from) + 1 != double(points)) {
                item.root = item.id;
                item.from = 0;
                item.to = double(points - 1);
            }
            side.order.append(item.id);
            side.families[item.root].append(item.id);
            side.items.insert(item.id, item);
        }
    }
    return side;
}

Strokes::Strokes(const Pair& pair) : m_pair(pair)
{
    m_sides[0] = read(pair.json(0));
    m_sides[1] = read(pair.json(1));
    if (pair.base()) {
        m_base = read(*pair.base());
    }
    for (auto it = m_sides[0].families.cbegin(); it != m_sides[0].families.cend(); ++it) {
        mergeFamily(it.key());
    }
    for (auto it = m_sides[1].families.cbegin(); it != m_sides[1].families.cend(); ++it) {
        if (!m_sides[0].families.contains(it.key())) {
            mergeFamily(it.key());
        }
    }
    settleTidied();
}

void Strokes::settleTidied()
{
    const auto was = [](const Stroke& stroke) { return stroke.json.value(QLatin1String("was")).toObject(); };
    QHash<QString, QString> madeOf;  // the one that stays, by the ink it was made of
    const QStringList ids = m_result.keys();
    for (const QString& id : ids) {
        const Stroke own = m_result.value(id);
        const QString ink = was(own).value(QLatin1String("id")).toString();
        if (ink.isEmpty()) {
            continue;
        }
        const auto other = madeOf.constFind(ink);
        if (other == madeOf.cend()) {
            madeOf.insert(ink, id);
            continue;
        }
        const Stroke before = m_result.value(*other);
        if ((!before.layer[0].isEmpty() && !own.layer[0].isEmpty()) || (!before.layer[1].isEmpty() && !own.layer[1].isEmpty())) {
            continue;  // one device has both, so they are two
        }
        // The later one, in whichever order the devices meet
        const qint64 then = was(before).value(QLatin1String("made")).toInteger(), now = was(own).value(QLatin1String("made")).toInteger();
        const bool isLater = now != then ? now > then : id > *other;
        const QString gone = isLater ? *other : id, stays = isLater ? id : *other;
        handOn(gone, stays);
        forget(gone);
        madeOf[ink] = stays;
    }
    for (auto it = madeOf.cbegin(); it != madeOf.cend(); ++it) {
        // The ink is there as well, or what is left of it
        QStringList inks;
        bool isBack = false;
        for (const QString& id : ids) {
            const auto ink = m_result.constFind(id);
            if (ink == m_result.cend() || id == *it || (id != it.key() && ink->json.value(QLatin1String("part_of")).toString() != it.key())) {
                continue;
            }
            inks.append(id);
            const bool only[] = {ink->layer[1].isEmpty(), ink->layer[0].isEmpty()};
            isBack = isBack || (only[0] && m_pair.deleted(0, *it)) || (only[1] && m_pair.deleted(1, *it));
        }
        if (inks.isEmpty()) {
            continue;
        }
        if (isBack) {
            // Somebody went back to it, where the tidied one was known
            for (const QString& id : std::as_const(inks)) {
                handOn(*it, id);
            }
            forget(*it);
        } else {
            // It was given another colour, or a text, where nobody knew that it is tidied now
            for (const QString& id : std::as_const(inks)) {
                handOn(id, *it);
                forget(id);
            }
        }
    }
}

void Strokes::forget(const QString& id)
{
    m_result.remove(id);
    for (const QString& key : keys(id)) {
        m_changes.remove(key);
    }
}

void Strokes::handOn(const QString& from, const QString& to)
{
    const QJsonObject gone = m_result.value(from).json;
    QJsonObject& json = m_result[to].json;
    const QStringList olds = keys(from), news = keys(to);
    const QLatin1String fields[] = {QLatin1String("color"), QLatin1String("says")};
    const bool isWhole = !gone.contains(QLatin1String("part_of")) && !json.contains(QLatin1String("part_of"));
    for (qsizetype i = 0; i < olds.size(); ++i) {
        const ChangeStamp stamp = m_changes.value(olds[i]);
        if (i == 1 && !isWhole) {
            continue;  // what was typed is about all of it
        }
        if (stamp.isNull() || !(m_changes.value(news[i]) < stamp)) {
            continue;
        }
        m_changes.insert(news[i], stamp);
        if (gone.contains(fields[i])) {
            json[fields[i]] = gone.value(fields[i]);
        } else {
            json.remove(fields[i]);
        }
    }
}

void Strokes::mergeFamily(const QString& root)
{
    const QStringList older = m_sides[0].families.value(root);
    const QStringList newer = m_sides[1].families.value(root);
    const QStringList all = older + newer;
    if ((all.size() == 1 && all.first() == root) || (older.size() == 1 && older == newer)) {
        mergeOneByOne({all.first()});  // as nearly all
        return;
    }
    const auto knowsIt = [&](int side) {
        return m_sides[side].families.contains(root) || m_pair.deleted(side, root) || m_base.families.contains(root);
    };
    // Brought back by undo, after the other one's version was known: then it counts
    // piece by piece, else what one of them erased would be erased for good.
    const auto broughtBack = [&](int side) {
        const QStringList& own = side == 0 ? older : newer;
        return std::any_of(own.cbegin(), own.cend(), [&](const QString& id) {
            return m_pair.deleted(1 - side, id) && m_pair.knows(side, m_pair.deletions(1 - side).value(id));
        });
    };
    if (!knowsIt(0) || !knowsIt(1) || broughtBack(0) || broughtBack(1)) {
        QSet<QString> ids(all.cbegin(), all.cend());
        mergeOneByOne(QStringList(ids.cbegin(), ids.cend()));
    } else if (older.isEmpty() || newer.isEmpty()) {
        // One has erased all of it, so parts that the other one made go as well
        const int side = older.isEmpty() ? 1 : 0;
        QStringList changed;
        std::copy_if(all.cbegin(), all.cend(), std::back_inserter(changed),
                     [&](const QString& id) { return m_pair.hasNews(side, keys(id)); });
        mergeOneByOne(changed);
    } else {
        mergeParts(older, newer);
    }
}

void Strokes::mergeOneByOne(const QStringList& ids)
{
    QStringList left;
    for (const QString& id : ids) {
        const auto a = m_sides[0].items.constFind(id);
        const auto b = m_sides[1].items.constFind(id);
        const bool inA = a != m_sides[0].items.cend();
        const bool inB = b != m_sides[1].items.cend();
        if (!inA || !inB) {
            const int side = inA ? 0 : 1;
            const Item& item = inA ? *a : *b;
            const auto before = m_base.items.constFind(id);
            const bool inBase = before != m_base.items.cend();
            if (!m_pair.stays(side, id, keys(id), inBase, inBase && color(*before) == color(item) && says(*before) == says(item))) {
                continue;
            }
            m_maybeBack += m_pair.longApart() && !m_pair.deleted(1 - side, id) && !inBase;
        }
        left.append(id);
    }
    const auto item = [&](const QString& id, int side) -> const Item* {
        const auto it = m_sides[side].items.constFind(id);
        return it == m_sides[side].items.cend() ? nullptr : &*it;
    };
    const auto any = [&](const QString& id) { return item(id, 1) ? item(id, 1) : item(id, 0); };
    for (const QString& id : std::as_const(left)) {
        const Item& own = *any(id);
        // Not a second time what a whole one has already
        const bool covered = left.size() > 1 && std::any_of(left.cbegin(), left.cend(), [&](const QString& other) {
            const Item& o = *any(other);
            return other != id && o.root == own.root && o.from <= own.from && own.to <= o.to
                && (o.from < own.from || own.to < o.to || other < id);
        });
        if (!covered) {
            add(id, own.json, item(id, 0), item(id, 1));
        }
    }
}

void Strokes::mergeParts(const QStringList& older, const QStringList& newer)
{
    for (const QString& a : older) {
        for (const QString& b : newer) {
            addCommonPart(m_sides[0].items[a], m_sides[1].items[b]);
        }
    }
    // One erased a piece that the other one gave a new colour
    for (const int side : {0, 1}) {
        for (const QString& id : side == 0 ? older : newer) {
            const Item& item = m_sides[side].items[id];
            const QStringList& others = side == 0 ? newer : older;
            const bool erased = std::none_of(others.cbegin(), others.cend(), [&](const QString& other) {
                const Item& o = m_sides[1 - side].items[other];
                return o.from < item.to && item.from < o.to;
            });
            if (erased && m_pair.hasNews(side, keys(id))) {
                add(id, item.json, side == 0 ? &item : nullptr, side == 1 ? &item : nullptr);
            }
        }
    }
}

void Strokes::addCommonPart(const Item& a, const Item& b)
{
    const double from = std::max(a.from, b.from);
    const double to = std::min(a.to, b.to);
    if (!(to > from)) {
        return;
    }
    const bool isA = a.from == from && a.to == to;
    const bool isB = b.from == from && b.to == to;
    if (isA || isB) {
        const Item& item = isA && isB ? (a.id < b.id ? a : b) : isA ? a : b;
        add(item.id, item.json, &a, &b);
        return;
    }
    // Each end is one of a piece, and what is between them are points that both have
    const QJsonArray pointsA = a.json.value(QLatin1String("points")).toArray();
    const QJsonArray pointsB = b.json.value(QLatin1String("points")).toArray();
    QJsonArray points{a.from == from ? pointsA.first() : pointsB.first()};
    for (double place = std::floor(from) + 1; place < to; ++place) {
        points.append(pointsA.at(qsizetype(place - std::floor(a.from))));
    }
    points.append(a.to == to ? pointsA.last() : pointsB.last());
    if (length(points) < kShortest) {
        return;
    }
    QJsonObject json = b.json;
    const QString id = madeId(a.root, QStringLiteral("%1 %2").arg(from, 0, 'g', 17).arg(to, 0, 'g', 17));
    json[QStringLiteral("id")] = id;
    json[QStringLiteral("part_of")] = a.root;
    json[QStringLiteral("part")] = QJsonArray{from, to};
    json[QStringLiteral("points")] = points;
    // A joint belongs to the first or last line, as long as something is left of that
    if (std::floor(from) > std::floor(b.from)) {
        json.remove(QStringLiteral("joint_start"));
    }
    if (std::ceil(to) < std::ceil(b.to)) {
        json.remove(QStringLiteral("joint_end"));
    }
    add(id, json, &a, &b);
}

void Strokes::add(const QString& id, QJsonObject json, const Item* older, const Item* newer)
{
    Stroke stroke;
    stroke.layer[0] = older ? older->layer : QString();
    stroke.layer[1] = newer ? newer->layer : QString();
    ChangeStamp stamp;
    if (older && newer) {
        const ChangeStamp a = m_pair.changed(0, older->id);
        const ChangeStamp b = m_pair.changed(1, newer->id);
        if (color(*older) == color(*newer)) {
            stamp = a < b ? b : a;
        } else {
            const auto asBefore = [&](const Item& item) {
                const auto before = m_base.items.constFind(item.root);
                if (m_pair.base()) {
                    return before != m_base.items.cend() && color(*before) == color(item);
                }
                // Pieces don't say whether the stroke had another colour before it was
                // cut. A whole one does.
                const Item& other = &item == older ? *newer : *older;
                return item.id == item.root && other.id != other.root;
            };
            const Choice choice = m_pair.pick(a, b, asBefore(*older), asBefore(*newer));
            json[QStringLiteral("color")] = color(choice.side == 0 ? *older : *newer);
            stamp = choice.stamp;
        }
        // A merge may have taken a joint away that has its other half again
        for (const char* joint : {"joint_start", "joint_end"}) {
            const QLatin1String name(joint);
            if (id == older->id && id == newer->id && !json.contains(name) && older->json.contains(name)) {
                json[name] = older->json.value(name);
            }
        }
    } else {
        stamp = m_pair.changed(older ? 0 : 1, id);
    }
    if (!stamp.isNull()) {
        m_changes.insert(id, stamp);
    }
    // What was typed belongs to whole strokes. What is left of one doesn't have it
    ChangeStamp typed;
    if (older && newer && older->id == id && newer->id == id) {
        const ChangeStamp a = m_pair.changed(0, saysKey(id));
        const ChangeStamp b = m_pair.changed(1, saysKey(id));
        const QJsonObject x = says(*older), y = says(*newer);
        if (x == y) {
            typed = a < b ? b : a;
        } else if (a.isNull() && b.isNull() && !m_pair.newerKnowsAll() && (x.isEmpty() || y.isEmpty())
                   && !m_base.items.contains(id)) {
            // One has it from a notebook of an older version, where nobody noted it
            json[Says::field()] = x.isEmpty() ? y : x;
        } else {
            const auto asBefore = [&](const QJsonObject& own) {
                const auto before = m_base.items.constFind(id);
                return before != m_base.items.cend() && says(*before) == own;
            };
            const Choice choice = m_pair.pick(a, b, asBefore(x), asBefore(y));
            const QJsonObject& chosen = choice.side == 0 ? x : y;
            if (chosen.isEmpty()) {
                json.remove(Says::field());
            } else {
                json[Says::field()] = chosen;
            }
            typed = choice.stamp;
        }
    } else if (const int side = older && older->id == id ? 0 : 1; (side == 0 || (newer && newer->id == id)) && (!older || !newer || json.contains(Says::field()))) {
        typed = m_pair.changed(side, saysKey(id));
    }
    if (!typed.isNull() && !json.isEmpty()) {
        m_changes.insert(saysKey(id), typed);
    }
    stroke.json = json;
    m_result.insert(id, stroke);
}

QStringList Strokes::gone() const
{
    QSet<QString> ids;
    for (const Side& side : m_sides) {
        for (const QString& id : side.order) {
            if (!m_result.contains(id)) {
                ids.insert(id);
                // Whoever has other pieces of it has to know as well
                if (const QString root = side.items.value(id).root; !m_result.contains(root)) {
                    ids.insert(root);
                }
            }
        }
    }
    QStringList list(ids.cbegin(), ids.cend());
    list.sort();
    return list;
}

QStringList Strokes::order(int side) const
{
    // What is left of a stroke is where the stroke was
    struct Part { QString id; double from; double to; };
    QHash<QString, QList<Part>> ofRoot;
    const Side& own = m_sides[side];
    for (auto it = m_result.cbegin(); it != m_result.cend(); ++it) {
        if (own.items.contains(it.key())) {
            continue;
        }
        const QString root = it->json.value(QLatin1String("part_of")).toString();
        const QJsonArray part = it->json.value(QLatin1String("part")).toArray();
        if (root.isEmpty()) {
            ofRoot[it.key()].append({it.key(), 0, std::numeric_limits<double>::max()});
        } else {
            ofRoot[root].append({it.key(), part.at(0).toDouble(), part.at(1).toDouble()});
        }
    }
    for (QList<Part>& parts : ofRoot) {
        std::sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) {
            return a.from != b.from ? a.from < b.from : a.id < b.id;
        });
    }
    QStringList order;
    QSet<QString> done;
    for (const QString& id : own.order) {
        if (m_result.contains(id)) {
            order.append(id);
            continue;
        }
        const Item item = own.items.value(id);
        const QList<Part> parts = ofRoot.value(item.root);
        for (const Part& part : parts) {
            if (part.from < item.to && part.to > item.from && !done.contains(part.id)) {
                done.insert(part.id);
                order.append(part.id);
            }
        }
    }
    return order;
}

QPair<qint64, QString> Strokes::key(const QString& id) const
{
    const auto it = m_result.constFind(id);
    if (it == m_result.cend()) {
        return {0, id};
    }
    const QJsonArray points = it->json.value(QLatin1String("points")).toArray();
    for (const auto& point : points) {
        if (const double t = point.toObject().value(QLatin1String("t")).toDouble(); t > 0) {
            return {qint64(t), id};
        }
    }
    return {0, id};
}

} // namespace Merge
