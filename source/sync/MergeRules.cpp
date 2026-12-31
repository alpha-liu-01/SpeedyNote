// ============================================================================
// MergeRules - Implementation
// ============================================================================

#include "MergeRules.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

#include <utility>

namespace Merge {

Relation relation(const Revision& a, const Revision& b)
{
    const ChangeStamp ofA = a.stamp();
    const ChangeStamp ofB = b.stamp();
    if (ofA == ofB) {
        return ofA.isNull() ? Relation::Concurrent : Relation::Same;
    }
    const bool aKnows = a.knows(ofB);
    const bool bKnows = b.knows(ofA);
    if (aKnows && bKnows) {
        return ofA < ofB ? Relation::Second : Relation::First;
    }
    return aKnows ? Relation::First : bKnows ? Relation::Second : Relation::Concurrent;
}

QString lastCommon(const Revision& a, const Revision& b)
{
    QString last;
    const auto look = [&last](const Revision& one, const Revision& other) {
        if (!one.at.isEmpty() && other.knows(one.stamp())) {
            last = std::max(last, one.at);
        }
    };
    look(a, b);
    look(b, a);
    for (const Revision::Row& x : a.known) {
        for (const Revision::Row& y : b.known) {
            if (x.by == y.by && x.from <= y.to && y.from <= x.to) {
                last = std::max(last, std::min(x.to, y.to));
            }
        }
    }
    return last;
}

QJsonObject contentOf(QJsonObject json)
{
    for (const char* field : {Revision::kNumber, Revision::kBy, Revision::kAt, Revision::kKnown}) {
        json.remove(QLatin1String(field));
    }
    return json;
}

bool same(const QJsonValue& a, const QJsonValue& b)
{
    return a == b || (a.isDouble() && b.isDouble() && a.toDouble() == b.toDouble());
}

Pair::Pair(const QJsonObject& a, const QJsonObject& b, const std::optional<QJsonObject>& base)
{
    const auto read = [](const QJsonObject& json) {
        const QJsonValue deleted = json.value(QLatin1String("deleted"));  // an object in the main file
        return Side{json, Revision::read(json),
                    ChangeList::read(json.value(QLatin1String("changed")).toArray()),
                    ChangeList::read(deleted.toArray())};
    };
    Side first = read(a);
    Side second = read(b);
    const Relation which = relation(first.revision, second.revision);
    if (which == Relation::First || which == Relation::Second) {
        m_swapped = which == Relation::First;
        m_newerKnowsAll = true;
    } else if (first.revision.stamp() == second.revision.stamp()) {
        m_swapped = QJsonDocument(b).toJson(QJsonDocument::Compact) < QJsonDocument(a).toJson(QJsonDocument::Compact);
    } else {
        m_swapped = second.revision.stamp() < first.revision.stamp();
    }
    m_sides[0] = m_swapped ? second : first;
    m_sides[1] = m_swapped ? first : second;

    if (base) {
        const ChangeStamp stamp = Revision::read(*base).stamp();
        if (!stamp.isNull() && knows(0, stamp) && knows(1, stamp)) {
            m_base = base;
        }
    }
    if (!m_base && !m_newerKnowsAll) {
        const QString common = lastCommon(m_sides[0].revision, m_sides[1].revision);
        m_longApart = !common.isEmpty()
            && Revision::toDateTime(common) < Revision::clock().addDays(-ChangeList::kKeepDays);
    }
}

bool Pair::hasNews(int side, const QStringList& keys) const
{
    return std::any_of(keys.cbegin(), keys.cend(), [&](const QString& key) {
        return !knows(1 - side, changed(side, key));
    });
}

Choice Pair::pick(const ChangeStamp& older, const ChangeStamp& newer, bool olderIsBefore, bool newerIsBefore) const
{
    const ChangeStamp later = older < newer ? newer : older;
    if (m_newerKnowsAll) {
        return {1, false, later};
    }
    if (older.isNull() && newer.isNull()) {
        if (olderIsBefore != newerIsBefore) {
            return {olderIsBefore ? 1 : 0, false, {}};
        }
        return {1, true, {}};
    }
    // A change that the other one knows of is an old one
    const bool olderIsNews = !knows(1, older);
    const bool newerIsNews = !knows(0, newer);
    if (olderIsNews != newerIsNews) {
        return {newerIsNews ? 1 : 0, false, later};
    }
    if (!olderIsNews && (older.isNull() || newer.isNull())) {
        // Known to the other one, which has something else all the same
        return {older.isNull() ? 0 : 1, false, later};
    }
    return {older < newer ? 1 : 0, olderIsNews, later};
}

Choice Pair::pick(const QString& key, const QJsonValue& older, const QJsonValue& newer, const QJsonValue& before) const
{
    return pick(changed(0, key), changed(1, key), m_base && same(older, before), m_base && same(newer, before));
}

bool Pair::stays(int side, const QString& id, const QStringList& keys, bool inBase, bool asInBase) const
{
    const int other = 1 - side;
    if (side == 0 && m_newerKnowsAll) {
        return false;
    }
    const auto gone = m_sides[other].deleted.constFind(id);
    if (gone != m_sides[other].deleted.cend()) {
        // It was brought back, or changed without knowing that
        return knows(side, *gone) || hasNews(side, keys);
    }
    if (m_base && inBase) {
        return !asInBase || hasNews(side, keys);
    }
    return true;
}

QString madeId(const QString& from, const QString& what)
{
    static const QUuid space(QStringLiteral("0a6f3c1e-6b0f-4b39-9d53-2f7f1ad0c6a4"));
    return QUuid::createUuidV5(space, from + QLatin1Char('|') + what).toString(QUuid::WithoutBraces);
}

} // namespace Merge
