#pragma once

// ============================================================================
// NotebookIndex - what is on the pages or tiles of a notebook, without opening them
// ============================================================================
// Which files a page uses, its links, its bookmark, how far the objects of a tile
// reach. The scroll bar, the list of notes and the cleanup of unused images ask
// for that about the whole notebook, whose pages may be thousands of files.
//
// It is kept on this device, not in the notebook (see DeviceStore). For each file
// it has the time and size the file had, and what is in it is believed only as long
// as these are the same: a sync program, or another version, may have changed it.
// So it can always be deleted, or be older than the notebook.
//
//   IndexCheck     compares it with the files and reads those that changed. Runs in
//                  the background after a notebook was opened (IndexReader).
//   IndexCleanup   after a notebook was closed: the same once more, then deletes the
//                  images nothing uses.
//   IndexWork      the cleanups that are running.
//
// Meanwhile Document keeps its index current with each page it saves.
// ============================================================================

#include "TileReach.h"
#include "../ui/sidebars/LinkOutlineEntry.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

class Page;

class NotebookIndex {
public:
    /// Tells whether a file is still the same.
    struct Stamp {
        qint64 time = 0;   ///< Of the last change, ms
        qint64 size = -1;  ///< -1: there is no file
        bool exists() const { return size >= 0; }
        bool operator==(const Stamp& o) const { return time == o.time && size == o.size; }
        static Stamp of(const QString& path);
    };

    /// Of one page or tile.
    struct Content {
        QStringList files;                 ///< See BundleAssets
        QVector<LinkOutlineEntry> links;   ///< All of them. Where the page is isn't filled in.
        TileReach::Span reach;             ///< Tiles only
        QString bookmark;                  ///< Null without one

        bool isEmpty() const
        {
            return files.isEmpty() && links.isEmpty() && reach.isNull() && bookmark.isNull();
        }
        static Content of(const Page& page, bool isTile);
        /// From the file, for which the strokes aren't needed.
        static Content of(const QJsonObject& json, bool isTile);
    };

    /// @p key is the name of the file without ".json": the page's id, or "x,y".
    void set(const QString& key, const Stamp& stamp, const Content& content);
    void remove(const QString& key);
    Stamp stamp(const QString& key) const { return m_stamps.value(key); }
    Content content(const QString& key) const { return m_contents.value(key); }
    /// Only those that aren't empty.
    const QHash<QString, Content>& contents() const { return m_contents; }
    int size() const { return static_cast<int>(m_stamps.size()); }

    QByteArray toData() const;
    /// Empty if it is damaged or of another version.
    static NotebookIndex fromData(const QByteArray& data);

private:
    QHash<QString, Stamp> m_stamps;
    QHash<QString, Content> m_contents;
};

/// Brings the index up to date with the files. On any thread.
struct IndexCheck {
    QString bundlePath;
    QString notebookId;         ///< Empty: nothing is kept on this device
    /// What is known, afterwards what is in the files. Without isKnown, it starts
    /// with what is kept on this device.
    NotebookIndex index;
    bool isKnown = false;

    bool complete = false;      ///< No file is damaged or can't be opened
    bool allSeen = false;       ///< Damaged ones don't count: they won't get better
    bool unusedImages = false;  ///< There seem to be some

    /// Unless cancelled, saves the result on this device.
    void run(const std::atomic_bool& cancelled);
};

/// Deletes the images that nothing uses. On any thread.
struct IndexCleanup {
    IndexCheck check;
    bool mayDelete = false;     ///< Otherwise only the index is saved
    QSet<QString> inUse;        ///< In addition to what the files say
    int deleted = 0;

    /// Deletes nothing if there is any doubt about what is in use.
    void run(const std::atomic_bool& cancelled);
};

/// Work on the folders of closed notebooks, in the background.
namespace IndexWork {

void start(const QString& bundlePath, std::function<void(const std::atomic_bool& cancelled)> work);
/// Before anything else happens to the notebook. Returns when none of its files is
/// open any more. What wasn't done is done another time.
void stop(const QString& bundlePath);
/// Before the app ends.
void finish();

} // namespace IndexWork
