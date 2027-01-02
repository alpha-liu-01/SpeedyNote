#pragma once

// ============================================================================
// StrokeMerge - which strokes are left of two versions of a page or tile
// ============================================================================
// The points of a stroke never change: moving or cutting it makes new strokes with
// new ids, and only the colour and what was typed for it (Says) change in place. So
// strokes are merged by id.
//
// Except for parts. If one device erased the start of a stroke and the other its
// end, each has other pieces, and none has what is left when both are erased. Pieces
// say which part of which stroke they are (StrokePart), so the result is what both
// still have. Without that, both pieces stay and erased parts come back.
//
// What was tidied says of which ink it was made (StrokeWas), so the same ink isn't there twice.
// ============================================================================

#include "MergeRules.h"
#include "../strokes/Says.h"

#include <QHash>
#include <QMap>
#include <QStringList>

namespace Merge {

class Strokes {
public:
    /// What is left, by id.
    struct Stroke {
        QJsonObject json;
        QString layer[2];  ///< Where the two had it; empty if one of them hadn't
    };

    explicit Strokes(const Pair& pair);

    const QMap<QString, Stroke>& result() const { return m_result; }
    /// To be noted as changed.
    const QHash<QString, ChangeStamp>& changes() const { return m_changes; }
    /// Ids of both that are gone.
    QStringList gone() const;
    /// Strokes that may have been deleted long ago.
    int maybeBack() const { return m_maybeBack; }

    /// The order one of the two had, in terms of the result.
    QStringList order(int side) const;
    /// For what is in the same place: by the time it was drawn.
    QPair<qint64, QString> key(const QString& id) const;

private:
    struct Item {
        QJsonObject json;
        QString id;
        QString layer;
        QString root;     ///< The stroke it is a part of, or itself
        double from = 0;  ///< The part, see StrokePart
        double to = 0;
    };
    struct Side {
        QHash<QString, Item> items;
        QStringList order;
        QHash<QString, QStringList> families;  ///< By root
    };
    static Side read(const QJsonObject& json);
    static QString color(const Item& item) { return item.json.value(QLatin1String("color")).toString(); }
    static QJsonObject says(const Item& item) { return item.json.value(Says::field()).toObject(); }
    /// What is noted if something changes in place
    static QStringList keys(const QString& id) { return {id, saysKey(id)}; }
    static QString saysKey(const QString& id) { return id + QLatin1Char('/') + Says::field(); }

    void mergeFamily(const QString& root);
    /// The same ink, tidied by both, or by one while the other changed it: it is there once
    void settleTidied();
    /// What was changed last of one is the other one's as well
    void handOn(const QString& from, const QString& to);
    void forget(const QString& id);
    void mergeOneByOne(const QStringList& ids);
    void mergeParts(const QStringList& older, const QStringList& newer);
    /// The part that both have, or nothing.
    void addCommonPart(const Item& a, const Item& b);
    void add(const QString& id, QJsonObject json, const Item* older, const Item* newer);

    const Pair& m_pair;
    Side m_sides[2];
    Side m_base;
    QMap<QString, Stroke> m_result;
    QHash<QString, ChangeStamp> m_changes;
    int m_maybeBack = 0;
};

} // namespace Merge
