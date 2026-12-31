#pragma once

// ============================================================================
// NotebookHistory - earlier versions of a notebook, on this device
// ============================================================================
// A version is a point in time. Before a file of the notebook is replaced or deleted,
// it is copied to here with the time at which it stopped being the current one:
//
//     <device store>/<notebook>/<place>/history/
//         points.json                            the points in time
//         files/pages/<id>.json/1766670000000.z  what was in it until then
//         files/pages/<id>.json/1766671000000.none   there was no such file until then
//
// So what a file had at a point is in the first of its copies that are later, or in
// the notebook itself if there is none.
//
// Every save would be too much. There is one point a minute, or for each save after
// which nothing changed for that long, and a file is only copied if there has been a
// point since its last copy. Thinning out removes
// points first, and then the copies that no point needs any more: whatever points
// are left, they are complete.
//
// The functions that write may be called from any thread.
// ============================================================================

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <utility>

class NotebookHistory {
public:
    enum class Kind {
        Saved,
        Opened,         ///< As it was when the user opened it
        BeforeRestore,  ///< The user went back to an earlier version after this
        Elsewhere,      ///< Has what another device, or program, had changed
        BeforeMerge,    ///< What was here before it was merged with a changed copy
        OtherCopy,      ///< The same notebook, with what that copy had
    };
    struct Point {
        qint64 time = 0;  ///< ms since 1970, a different one for each
        Kind kind = Kind::Saved;
        qint64 opened = 0;  ///< For Opened: see Before
    };

    NotebookHistory(const QString& notebookId, const QString& bundlePath);

    // ===== Keeping =====

    struct Before {
        qint64 openedAt = 0;  ///< When the notebook was opened. The first change since makes a point.
        std::optional<Kind> kind;  ///< Makes a point of what is there now.
    };
    /// These files are about to be replaced, deleted or made.
    void replacing(const QStringList& files, const Before& before);
    /// That is done.
    void replaced();
    /// Instead of replaced(), after merging: what each of the other copies had of the
    /// files (file -> where that is) becomes a version of its own, before the merged one.
    void replacedByMerge(const QList<QMap<QString, QString>>& others);
    /// Nothing uses this file any more, so it is about to be deleted. False if it could
    /// not be copied although it is needed.
    bool keep(const QString& file);
    /// For when the notebook changes without all of the above.
    void clear() { forget(0); }

    // ===== Looking =====

    /// Oldest first.
    QList<Point> points() const;
    /// The file as it was then; nothing if there was none.
    std::optional<QByteArray> at(qint64 point, const QString& file) const;
    /// The latest earlier version of a file that @p fits.
    std::optional<QByteArray> latest(const QString& file, const std::function<bool(const QByteArray&)>& fits) const;
    /// Files that have been replaced, deleted or made since then.
    QStringList changedSince(qint64 point) const;
    /// The notebook's main file, in format 4 whatever it was then.
    QJsonObject mainFileAt(qint64 point) const;
    /// The points at which the page or tile ("pages/<id>" or "tiles/x,y") was different
    /// from the next one, and from now. Oldest first.
    QList<Point> pointsOf(const QString& stem) const;

    // ===== Going back =====

    /// The whole notebook, which mustn't be open. What is there now becomes a point.
    bool restore(qint64 point);
    /// One page, also if it was deleted since. The rest stays.
    bool restorePage(qint64 point, const QString& pageId);

    // ===== Limits: see StorageCare =====

    static constexpr const char* kFolder = "history";
    /// The least time between two points. Tests change this and the clock.
    static inline qint64 everyMs = 60 * 1000;
    static qint64 (*clock)();
    static constexpr int kDays = 30;

    /// The point of the opened notebook stays as long as this exists.
    class Pin {
    public:
        Pin(const QString& notebookId, qint64 openedAt);
        ~Pin();
        Pin(const Pin&) = delete;
        Pin& operator=(const Pin&) = delete;
    private:
        std::pair<QString, qint64> m_pin;
    };

    /// All points of the last hour, one for each hour of a day, one for each day of a
    /// month. Without @p folder's other limits.
    static void thinOut(const QString& folder, qint64 now);
    /// What dropping points would free: for each, the bytes only it and older ones need.
    static QList<std::pair<qint64, qint64>> costs(const QString& folder);
    /// Drops all points up to this one, except pinned ones.
    static void dropUntil(const QString& folder, qint64 time);

private:
    struct Copy {
        qint64 until = 0;
        QString path;
        bool none = false;
    };
    QString copiesOf(const QString& file) const { return m_folder + QStringLiteral("/files/") + file; }
    /// Oldest first.
    static QList<Copy> copies(const QString& folder);
    static bool store(const QString& source, const QString& folder, qint64 until);
    enum class Found { Yes, No, Damaged };
    /// What the file had at that point.
    Found look(qint64 point, const QString& file, QByteArray& data) const;
    static QStringList filesIn(const QString& folder);
    /// Points from @p from on aren't complete any more.
    void forget(qint64 from);
    /// Keeps the points @p keep says and the copies they need.
    template <typename Keep> static void reduce(const QString& folder, Keep keep);

    QString m_id;
    QString m_bundle;
    QString m_folder;  ///< Empty if nothing is kept
};
