// ============================================================================
// ChangeList - Implementation
// ============================================================================

#include "ChangeList.h"

#include <map>

namespace ChangeList {

QHash<QString, ChangeStamp> read(const QJsonArray& list)
{
    QHash<QString, ChangeStamp> changes;
    for (const auto& value : list) {
        const QJsonObject group = value.toObject();
        const ChangeStamp stamp{group.value(QLatin1String("by")).toString(),
                                group.value(QLatin1String("at")).toString()};
        const QJsonArray ids = group.value(QLatin1String("ids")).toArray();
        for (const auto& id : ids) {
            ChangeStamp& last = changes[id.toString()];
            if (last < stamp) {
                last = stamp;
            }
        }
    }
    return changes;
}

QJsonArray write(const QHash<QString, ChangeStamp>& changes)
{
    std::map<ChangeStamp, QStringList> groups;
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        groups[it.value()].append(it.key());
    }
    QJsonArray list;
    for (auto& [stamp, ids] : groups) {
        ids.sort();
        list.append(QJsonObject{{QStringLiteral("at"), stamp.at},
                                {QStringLiteral("by"), stamp.by},
                                {QStringLiteral("ids"), QJsonArray::fromStringList(ids)}});
    }
    return list;
}

} // namespace ChangeList
