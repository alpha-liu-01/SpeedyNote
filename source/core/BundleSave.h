#pragma once

// ============================================================================
// BundleSave - changes several files of a notebook, all of them or none
// ============================================================================
// A notebook is a folder, and one save touches many of its files. Written one by
// one, a crash in between leaves pages of two different versions, or a list of
// pages that does not match the files.
//
// So the new files go to a folder of their own first (".saving", inside the
// notebook), then a note that lists them. From then on the save counts: the
// files are moved to their places, and if that is interrupted, whoever opens the
// notebook next finishes it. Without the note, nothing has happened.
//
//     BundleSave save(bundlePath);
//     save.write("pages/1.json", data);
//     save.remove("pages/2.json");
//     if (!save.commit()) { ... }    // nothing was changed, or not all is in place yet
//
// Older versions ignore the folder. It exists only during a save.
// ============================================================================

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <functional>

class BundleSave {
public:
    explicit BundleSave(const QString& bundlePath);
    ~BundleSave();
    BundleSave(const BundleSave&) = delete;
    BundleSave& operator=(const BundleSave&) = delete;

    /// @p file is relative to the bundle, with "/" between folders.
    bool write(const QString& file, const QByteArray& data);
    /// Like write(), with what is in the file @p source.
    bool copy(const QString& source, const QString& file);
    /// Missing files are fine.
    void remove(const QString& file);

    /**
     * @brief Makes the changes.
     *
     * False if any of them failed. Then either nothing has changed, or finish()
     * has work left: the save counts, but a file could not be put in its place
     * (on Windows, because another program had it open).
     */
    bool commit();

    /// Completes a save that was interrupted. True if nothing is left to do.
    /// To be called before anything else writes to the bundle.
    static bool finish(const QString& bundlePath);

    /// Where @p file is to be read from, also while a save is unfinished.
    static QString currentPath(const QString& bundlePath, const QString& file);

    /// Copies @p source over @p target, in one step where the file system can.
    static bool copyFile(const QString& source, const QString& target);

    /**
     * @brief Copies the notebook in @p from to the folder @p to.
     *
     * The files keep their times: these tell pages that wait to be recovered from
     * leftovers. @p from must not have an unfinished save.
     * @param choose Gets each file and returns where to take it from. An empty
     *               text leaves the file out. Without it, all files are copied.
     */
    static bool copyFolder(const QString& from, const QString& to,
                           const std::function<QString(const QString& file)>& choose = {});

    static constexpr const char* kFolder = ".saving";

private:
    QString m_bundle;
    QString m_staging;
    QStringList m_files;
    QStringList m_removed;
    bool m_ok = true;         ///< False after the first failure
    bool m_started = false;   ///< The staging folder is this save's
    bool m_committed = false;
};
