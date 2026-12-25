// ============================================================================
// Revision - Implementation
// ============================================================================

#include "Revision.h"

#include "DeviceStore.h"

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

void Revision::next()
{
    ++number;
    by = DeviceStore::deviceId();
    at = timeAfter(at);
}

Revision Revision::read(const QJsonObject& json)
{
    return {json.value(QLatin1String(kNumber)).toInteger(), json.value(QLatin1String(kBy)).toString(),
            json.value(QLatin1String(kAt)).toString()};
}

void Revision::write(QJsonObject& json) const
{
    if (number > 0) {
        json[QLatin1String(kNumber)] = number;
        json[QLatin1String(kBy)] = by;
        json[QLatin1String(kAt)] = at;
    }
}
