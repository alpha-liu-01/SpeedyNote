// ============================================================================
// Revision - Implementation
// ============================================================================

#include "Revision.h"

#include "DeviceStore.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QUuid>

#include <algorithm>
#include <tuple>

namespace {

constexpr int kFollowSecs = 24 * 60 * 60;  // clocks that are off by a time zone are common
constexpr int kTimeLength = 24;            // without a counter

QString format(const QDateTime& time)
{
    return time.toUTC().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.zzz")) + QLatin1Char('Z');
}

} // namespace

QDateTime Revision::toDateTime(const QString& time)
{
    return QDateTime::fromString(time.left(kTimeLength), Qt::ISODateWithMs);
}

QString Revision::timeAfter(const QString& previous, const QDateTime& now)
{
    const QDateTime before = toDateTime(previous);
    if (!before.isValid() || before < now || now.secsTo(before) > kFollowSecs) {
        return format(now);
    }
    const int counter = previous.mid(kTimeLength + 1).toInt() + 1;
    return format(before) + QStringLiteral("/%1").arg(counter, 4, 10, QLatin1Char('0'));
}

namespace {

/// Merging makes the id of a version from those of the two others (version 5 of a
/// UUID), while devices have random ones.
bool isOfMerge(const QString& by)
{
    return by.size() == 36 && by.at(14) == QLatin1Char('5');
}

bool isIn(const QList<Revision::Row>& rows, const ChangeStamp& change)
{
    return std::any_of(rows.cbegin(), rows.cend(), [&](const Revision::Row& row) {
        return row.by == change.by && row.from <= change.at && change.at <= row.to;
    });
}

} // namespace

void Revision::next(const QString& since)
{
    const ChangeStamp before = stamp();
    if (!before.isNull() && !isIn(known, before)) {
        known.append({before.by, before.at, before.at});
    }
    ++number;
    by = DeviceStore::deviceId();
    at = timeAfter(at);
    // Only what follows on the last change of this device goes in the same row. If
    // somebody else's version replaced ours in between, ours may not be in this one.
    const auto row = std::find_if(known.begin(), known.end(), [&](const Row& r) {
        return before.by == by && r.by == by && r.to == before.at;
    });
    if (row != known.end()) {
        row->to = at;
    } else {
        known.append({by, since.isEmpty() ? at : std::min(since, at), at});
    }
    shorten();
}

void Revision::shorten()
{
    std::sort(known.begin(), known.end(), [](const Row& a, const Row& b) {
        return std::tie(a.from, a.by, a.to) < std::tie(b.from, b.by, b.to);
    });
    // The first says who made it. Nothing but whole versions refers to merges.
    for (const bool merges : {true, false}) {
        for (qsizetype i = 1; i < known.size() && known.size() > kMostRows;) {
            merges && !isOfMerge(known[i].by) ? void(++i) : known.removeAt(i);
        }
    }
}

bool Revision::knows(const ChangeStamp& change) const
{
    return change.isNull() || change == stamp() || isIn(known, change);
}

QList<Revision::Row> Revision::united(QList<Row> rows)
{
    QList<Row> all;
    std::sort(rows.begin(), rows.end(), [](const Row& x, const Row& y) {
        return std::tie(x.by, x.from, x.to) < std::tie(y.by, y.from, y.to);
    });
    for (const Row& row : std::as_const(rows)) {
        if (!all.isEmpty() && all.last().by == row.by && row.from <= all.last().to) {
            all.last().to = std::max(all.last().to, row.to);
        } else {
            all.append(row);
        }
    }
    return all;
}

Revision Revision::merged(const Revision& a, const Revision& b, const QByteArray& content)
{
    const bool aFirst = a.stamp() < b.stamp();
    const Revision& older = aFirst ? a : b;
    const Revision& newer = aFirst ? b : a;
    Revision all;
    all.number = std::max(a.number, b.number) + 1;
    all.at = timeAfter(newer.at, toDateTime(newer.at));
    static const QUuid space(QStringLiteral("b7f8b3f0-55a1-4f0e-8d2c-6f1f0c9d5e21"));
    const QByteArray versions = (older.by + older.at + newer.by + newer.at).toUtf8();
    all.by = QUuid::createUuidV5(space, versions + QCryptographicHash::hash(content, QCryptographicHash::Sha256))
                 .toString(QUuid::WithoutBraces);

    QList<Row> rows = a.known + b.known;
    for (const Revision* one : {&older, &newer}) {
        if (!one->at.isEmpty()) {
            rows.append({one->by, one->at, one->at});
        }
    }
    all.known = united(rows);
    all.known.append({all.by, all.at, all.at});
    all.shorten();
    return all;
}

QJsonArray Revision::toJson(const QList<Row>& known)
{
    QJsonArray rows;
    for (const Row& row : known) {
        rows.append(QJsonArray{row.by, row.from, row.to});
    }
    return rows;
}

QList<Revision::Row> Revision::rowsFrom(const QJsonArray& json)
{
    QList<Row> rows;
    for (const auto& value : json) {
        const QJsonArray row = value.toArray();
        if (row.size() >= 3) {
            rows.append({row.at(0).toString(), row.at(1).toString(), row.at(2).toString()});
        }
    }
    return rows;
}

Revision Revision::read(const QJsonObject& json)
{
    return {json.value(QLatin1String(kNumber)).toInteger(), json.value(QLatin1String(kBy)).toString(),
            json.value(QLatin1String(kAt)).toString(), rowsFrom(json.value(QLatin1String(kKnown)).toArray())};
}

void Revision::write(QJsonObject& json) const
{
    if (number > 0) {
        json[QLatin1String(kNumber)] = number;
        json[QLatin1String(kBy)] = by;
        json[QLatin1String(kAt)] = at;
        if (!known.isEmpty()) {
            json[QLatin1String(kKnown)] = toJson(known);
        }
    }
}
