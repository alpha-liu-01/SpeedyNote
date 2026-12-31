#pragma once

// ============================================================================
// ChangeList - which things in a file were deleted or changed, by whom and when
// ============================================================================
// In files: [{"at": "<time>", "by": "<device id>", "ids": ["...", ...]}, ...], an
// entry for each save. `deleted` and `changed` of pages, tiles and the main file
// have this form.
// ============================================================================

#include "Revision.h"

#include <QHash>
#include <QJsonArray>
#include <QSet>
#include <QString>
#include <QStringList>

namespace ChangeList {

/// Entries are dropped after this time.
inline constexpr int kKeepDays = 90;

/// @p list as it is after a save: with @p added, noted as @p now, without those that
/// @p dropped says, and without old entries. Each id is in there once.
template <typename Dropped>
QJsonArray next(const QJsonArray& list, const QStringList& added, const ChangeStamp& now, Dropped dropped)
{
    const QSet<QString> fresh(added.cbegin(), added.cend());
    const QDateTime limit = QDateTime::currentDateTimeUtc().addDays(-kKeepDays);
    QJsonArray kept;
    for (const auto& value : list) {
        QJsonObject group = value.toObject();
        if (Revision::toDateTime(group.value(QLatin1String("at")).toString()) < limit) {
            continue;
        }
        const QJsonArray before = group.value(QLatin1String("ids")).toArray();
        QJsonArray still;
        for (const auto& id : before) {
            if (!fresh.contains(id.toString()) && !dropped(id.toString())) {
                still.append(id);
            }
        }
        if (!still.isEmpty()) {
            group[QLatin1String("ids")] = still;
            kept.append(group);
        }
    }
    if (!added.isEmpty()) {
        kept.append(QJsonObject{{QStringLiteral("at"), now.at},
                                {QStringLiteral("by"), now.by},
                                {QStringLiteral("ids"), QJsonArray::fromStringList(added)}});
    }
    return kept;
}

QHash<QString, ChangeStamp> read(const QJsonArray& list);
/// The same whatever the order in @p changes: entries by time, ids by name.
QJsonArray write(const QHash<QString, ChangeStamp>& changes);

} // namespace ChangeList
