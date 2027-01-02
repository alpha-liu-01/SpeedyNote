#pragma once

// ============================================================================
// NewId - ids for whatever is new in a notebook
// ============================================================================
// Random, so that two devices never make the same one. A test can ask for a row
// of ids that is the same each time, or a failure couldn't be repeated: what
// comes first in a notebook can depend on the ids.
// ============================================================================

#include <QMutex>
#include <QString>
#include <QUuid>

#include <optional>
#include <random>

class NewId {
public:
    /// "xxxxxxxx-xxxx-4xxx-xxxx-xxxxxxxxxxxx"
    static QString make()
    {
        {
            const QMutexLocker locker(&s_mutex);
            if (s_row) {
                return fromRow(*s_row);
            }
        }
        return QUuid::createUuid().toString(QUuid::WithoutBraces);
    }

    /// One that follows from another: the same on every device.
    static QString from(const QString& id, const QString& name)
    {
        static const QUuid space(QStringLiteral("6f0d1f0e-3a55-4c0b-9a39-5b1f0c7f2a61"));
        return QUuid::createUuidV5(space, id + QLatin1Char('/') + name).toString(QUuid::WithoutBraces);
    }

    /// While it lives, the ids are those of @p number. Tests only.
    class Row {
    public:
        explicit Row(quint64 number)
        {
            const QMutexLocker locker(&s_mutex);
            m_before = s_row;
            s_row.emplace(number);
        }
        ~Row()
        {
            const QMutexLocker locker(&s_mutex);
            s_row = m_before;
        }
        Row(const Row&) = delete;
        Row& operator=(const Row&) = delete;

    private:
        std::optional<std::mt19937_64> m_before;
    };

private:
    static QString fromRow(std::mt19937_64& row)
    {
        const quint64 a = row();
        const quint64 b = row();
        return QUuid(uint(a >> 32), ushort(a >> 16), ushort((a & 0x0fff) | 0x4000),
                     uchar(((b >> 56) & 0x3f) | 0x80), uchar(b >> 48), uchar(b >> 40), uchar(b >> 32),
                     uchar(b >> 24), uchar(b >> 16), uchar(b >> 8), uchar(b))
            .toString(QUuid::WithoutBraces);
    }

    static inline QMutex s_mutex;
    static inline std::optional<std::mt19937_64> s_row;
};
