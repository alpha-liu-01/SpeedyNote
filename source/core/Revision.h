#pragma once

// ============================================================================
// Revision - who changed a file of a notebook last, and how often it was changed
// ============================================================================
// notebook.json and every page and tile have
//
//     "rev": 12, "modified_by": "<device id>", "modified_at": "<time>"
//
// Whoever changes a file that they have read writes a higher rev, so of two
// versions where one came from the other, rev tells the newer one. The time only
// matters for changes that were made without knowing of each other.
//
// The time is that of this device, but never before the change it follows, so a
// clock that is slow doesn't make a later change look older. A clock that is far
// ahead isn't followed: one device with a wrong date would otherwise put its date
// on everybody's changes.
// ============================================================================

#include <QDateTime>
#include <QJsonObject>
#include <QString>

struct Revision {
    qint64 number = 0;
    QString by;
    QString at;

    /// One more change, made here and now.
    void next();

    static Revision read(const QJsonObject& json);
    /// Writes nothing if there never was a revision.
    void write(QJsonObject& json) const;

    static constexpr const char* kNumber = "rev";
    static constexpr const char* kBy = "modified_by";
    static constexpr const char* kAt = "modified_at";

    /// Times are "2026-12-25T14:03:11.123Z", with "/0001" and so on after it if
    /// several share a millisecond. Comparing the text compares the times.
    static QString timeAfter(const QString& previous, const QDateTime& now = clock());
    static QDateTime toDateTime(const QString& time);

    /// What time it is. Tests set another one.
    static inline QDateTime (*clock)() = &QDateTime::currentDateTimeUtc;
};
