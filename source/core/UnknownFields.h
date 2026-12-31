#pragma once

// ============================================================================
// UnknownFields - what a notebook has that this version doesn't know
// ============================================================================
// A newer SpeedyNote may have written it, so it has to be there again after a
// save. Whatever is read from a notebook keeps the fields it has no name for,
// and starts with them when it is written:
//
//     static constexpr const char* kFields[] = {"id", "name"};
//     thing.unknown = UnknownFields::of(json, kFields);     // reading
//     QJsonObject json = unknown;                           // writing
//     json["id"] = id;
//
// kFields must have every name that is ever written, also those that are left
// out at times. Otherwise the old value would come back.
// ============================================================================

#include <QJsonObject>
#include <QLatin1String>

#include <algorithm>
#include <cstddef>
#include <iterator>

namespace UnknownFields {

template <std::size_t N>
bool contains(const char* const (&names)[N], const QString& name)
{
    return std::any_of(std::begin(names), std::end(names),
                       [&](const char* known) { return name == QLatin1String(known); });
}

/// The fields of @p json for which @p isKnown is false. Without any, the result
/// takes no more memory than a pointer.
template <typename IsKnown>
QJsonObject without(const QJsonObject& json, IsKnown isKnown)
{
    QJsonObject unknown;
    for (auto it = json.constBegin(); it != json.constEnd(); ++it) {
        const QString name = it.key();
        if (!isKnown(name)) {
            unknown.insert(name, it.value());
        }
    }
    return unknown;
}

template <std::size_t N>
QJsonObject of(const QJsonObject& json, const char* const (&known)[N])
{
    return without(json, [&](const QString& name) { return contains(known, name); });
}

} // namespace UnknownFields
