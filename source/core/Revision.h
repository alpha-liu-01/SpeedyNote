#pragma once

// ============================================================================
// Revision - who changed a file of a notebook last, and how often it was changed
// ============================================================================
// notebook.json and every page and tile have
//
//     "rev": 12, "modified_by": "<device id>", "modified_at": "<time>",
//     "known": [["<device id>", "<from>", "<to>"], ...]
//
// Whoever changes a file that they have read writes a higher rev, so of two
// versions where one came from the other, rev tells the newer one. The time only
// matters for changes that were made without knowing of each other.
//
// `known` tells these two cases apart. It has the versions that this one was made
// from, itself included: each entry is a row of changes that one device made one
// after the other. A version is known if its device is there and its time is in
// that row. Very old rows are left out, so "not known" can also mean "can't tell".
//
// The time is that of this device, but never before the change it follows, so a
// clock that is slow doesn't make a later change look older. A clock that is far
// ahead isn't followed: one device with a wrong date would otherwise put its date
// on everybody's changes.
// ============================================================================

#include <QByteArray>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

/// One change: a device and its time. Null: from before anybody took note.
struct ChangeStamp {
    QString by;
    QString at;

    bool isNull() const { return at.isEmpty(); }
    bool operator==(const ChangeStamp& o) const { return by == o.by && at == o.at; }
    /// Later. The same for everybody, also if two have the same time.
    bool operator<(const ChangeStamp& o) const { return at != o.at ? at < o.at : by < o.by; }
};

struct Revision {
    /// Changes that a device made one after the other
    struct Row {
        QString by;
        QString from;
        QString to;
    };

    qint64 number = 0;
    QString by;
    QString at;
    QList<Row> known;  ///< In the order of `from`

    /// One more change, made here and now. @p since: if something in it has an earlier time
    /// of its own, like what was deleted.
    void next(const QString& since = {});

    ChangeStamp stamp() const { return {by, at}; }
    /// Whether this version was made from that one, or is that one.
    bool knows(const ChangeStamp& change) const;
    /// What comes of two versions. The same on every device, whichever comes first, if
    /// the @p content is the same as well.
    static Revision merged(const Revision& a, const Revision& b, const QByteArray& content);

    static Revision read(const QJsonObject& json);
    /// Writes nothing if there never was a revision.
    void write(QJsonObject& json) const;

    static constexpr const char* kNumber = "rev";
    static constexpr const char* kBy = "modified_by";
    static constexpr const char* kAt = "modified_at";
    static constexpr const char* kKnown = "known";
    /// More rows than this are not kept. One has about 100 bytes.
    static constexpr int kMostRows = 40;

    /// All of @p rows, those that overlap as one.
    static QList<Row> united(QList<Row> rows);
    static QJsonArray toJson(const QList<Row>& known);
    static QList<Row> rowsFrom(const QJsonArray& json);

    /// Times are "2026-12-25T14:03:11.123Z", with "/0001" and so on after it if
    /// several share a millisecond. Comparing the text compares the times.
    static QString timeAfter(const QString& previous, const QDateTime& now = clock());
    static QDateTime toDateTime(const QString& time);

    /// What time it is. Tests set another one.
    static inline QDateTime (*clock)() = &QDateTime::currentDateTimeUtc;

private:
    void shorten();
};
