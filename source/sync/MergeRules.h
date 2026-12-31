#pragma once

// ============================================================================
// MergeRules - which of two versions counts
// ============================================================================
// docs/2.0_rework/06_SYNC.md has the rules in words, with an example for each.
//
// Two versions of a file are either the same, or one was made from the other (then
// that one counts), or both were changed without knowing of each other. For these,
// the lists in the files say what was deleted and what was changed, and when. A
// change that the other version knows of, though it has something else there, was
// changed again since.
//
// A common earlier version helps where the lists say nothing: entries are dropped
// after 90 days, and older files have none. It is never needed.
//
// Whatever is decided here must not depend on which of the two is "mine". So the
// two are put in order first: [0] is the older one, [1] the newer.
// ============================================================================

#include "../core/ChangeList.h"
#include "../core/Revision.h"

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QSet>
#include <QString>

#include <algorithm>
#include <optional>

namespace Merge {

enum class Relation {
    Same,        ///< The same version
    First,       ///< The first one was made from the second
    Second,      ///< The second one was made from the first
    Concurrent,  ///< Neither, or nobody can tell
};
Relation relation(const Revision& a, const Revision& b);

/// The latest time of which both know. Empty if there is none.
QString lastCommon(const Revision& a, const Revision& b);

/// JSON without the fields that say who changed it and when.
QJsonObject contentOf(QJsonObject json);

/// Equal, also if one has 3 and the other 3.0.
bool same(const QJsonValue& a, const QJsonValue& b);

struct Choice {
    int side = 1;
    bool conflict = false;  ///< Both have changed it, or nobody can tell
    ChangeStamp stamp;      ///< To be noted for what was chosen
};

/// Two versions of a page, a tile or the main file.
class Pair {
public:
    /// In any order. @p base is only used if both were made from it.
    Pair(const QJsonObject& a, const QJsonObject& b, const std::optional<QJsonObject>& base);

    const QJsonObject& json(int side) const { return m_sides[side].json; }
    const Revision& revision(int side) const { return m_sides[side].revision; }
    /// Whether @p a of the constructor is now [1].
    bool swapped() const { return m_swapped; }
    /// [1] was made from [0]
    bool newerKnowsAll() const { return m_newerKnowsAll; }
    const std::optional<QJsonObject>& base() const { return m_base; }

    ChangeStamp changed(int side, const QString& key) const { return m_sides[side].changed.value(key); }
    const QHash<QString, ChangeStamp>& changes(int side) const { return m_sides[side].changed; }
    const QHash<QString, ChangeStamp>& deletions(int side) const { return m_sides[side].deleted; }
    bool deleted(int side, const QString& id) const { return m_sides[side].deleted.contains(id); }

    /// Whether @p side was made with this change in it
    bool knows(int side, const ChangeStamp& change) const { return m_sides[side].revision.knows(change); }
    /// Whether @p side changed one of these without the other one knowing.
    bool hasNews(int side, const QStringList& keys) const;

    /// Which value counts, if they differ. Missing ones are undefined.
    Choice pick(const QString& key, const QJsonValue& older, const QJsonValue& newer, const QJsonValue& before) const;
    /// The same if the two have other names for it.
    Choice pick(const ChangeStamp& older, const ChangeStamp& newer, bool olderIsBefore, bool newerIsBefore) const;

    /**
     * @brief Whether something stays that only @p side has.
     * @param keys    What is noted if it changes
     * @param inBase  Whether the common earlier version has it
     * @param asInBase  And has it like this
     */
    bool stays(int side, const QString& id, const QStringList& keys, bool inBase, bool asInBase) const;

    /// Neither the lists nor an earlier version can say whether this was new or deleted
    /// long ago.
    bool longApart() const { return m_longApart; }

private:
    struct Side {
        QJsonObject json;
        Revision revision;
        QHash<QString, ChangeStamp> changed;
        QHash<QString, ChangeStamp> deleted;
    };
    Side m_sides[2];
    std::optional<QJsonObject> m_base;
    bool m_swapped = false;
    bool m_newerKnowsAll = false;
    bool m_longApart = false;
};

/**
 * @brief One order out of two.
 *
 * What both have is in the order of @p leading, one of the two. What only one has goes
 * after what it followed there. If both have something of their own in the same place,
 * @p key decides, but nothing overtakes what was before it in its own list. So it
 * makes no difference in which order three or more lists are put together.
 */
template <typename Key>
QStringList mergeOrder(const QStringList& a, const QStringList& b, bool leadingIsB, Key key)
{
    const QSet<QString> inA(a.cbegin(), a.cend());
    const QSet<QString> inB(b.cbegin(), b.cend());
    using Runs = QHash<QString, QStringList>;  // after what: ids, "" for the start
    const auto runs = [](const QStringList& list, const QSet<QString>& other) {
        Runs result;
        QString after;
        for (const QString& id : list) {
            other.contains(id) ? void(after = id) : result[after].append(id);
        }
        return result;
    };
    const Runs runsA = runs(a, inB);
    const Runs runsB = runs(b, inA);

    QStringList order;
    const auto addAfter = [&](const QString& id) {
        const QStringList x = runsA.value(id);
        const QStringList y = runsB.value(id);
        qsizetype i = 0, j = 0;
        auto keyX = x.isEmpty() ? key(QString()) : key(x.first());
        auto keyY = y.isEmpty() ? key(QString()) : key(y.first());
        while (i < x.size() || j < y.size()) {
            if (j == y.size() || (i < x.size() && keyX < keyY)) {
                order.append(x.at(i++));
                if (i < x.size()) keyX = std::max(keyX, key(x.at(i)));
            } else {
                order.append(y.at(j++));
                if (j < y.size()) keyY = std::max(keyY, key(y.at(j)));
            }
        }
    };
    addAfter(QString());
    for (const QString& id : leadingIsB ? b : a) {
        if (inA.contains(id) && inB.contains(id)) {
            order.append(id);
            addAfter(id);
        }
    }
    return order;
}

/// The id of something that merging makes: the same wherever it is done.
QString madeId(const QString& from, const QString& what);

} // namespace Merge
