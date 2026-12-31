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
// Everything before commit() only takes note of what is to be done. So a save can
// be put together on the GUI thread and carried out on another one.
//
// Older versions ignore the folder. It exists only during a save.
// ============================================================================

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

class BundleSave {
public:
    /// Makes the content of a file, or returns nothing if it can't.
    using Make = std::function<std::optional<QByteArray>()>;

    explicit BundleSave(const QString& bundlePath);
    BundleSave(const BundleSave&) = delete;
    BundleSave& operator=(const BundleSave&) = delete;

    /// @p file is relative to the bundle, with "/" between folders.
    void write(const QString& file, const QByteArray& data);
    /// @p make is called by commit(), on its thread.
    void write(const QString& file, Make make);
    /// Like write(), with what is in the file @p source.
    void copy(const QString& source, const QString& file);
    /// Missing files are fine.
    void remove(const QString& file);

    /// All files that were named so far.
    QStringList files() const;

    /// Called by commit() when all new files are ready, with those that are about to be
    /// replaced, removed or made.
    void setBeforeReplacing(std::function<void(const QStringList& files)> call) { m_beforeReplacing = std::move(call); }

    /**
     * @brief Makes the changes. Once.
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

    /// Gets the bytes that were written since the last call, every megabyte. False stops.
    using Wrote = std::function<bool(qint64 bytes)>;

    /// Copies @p source over @p target, in one step where the file system can.
    /// False if it was stopped; then the target is as before.
    static bool copyFile(const QString& source, const QString& target, const Wrote& wrote = {});

    /**
     * @brief Copies the notebook in @p from to the folder @p to.
     *
     * The files keep their times: these tell pages that wait to be recovered from
     * leftovers. @p from must not have an unfinished save.
     * @param choose Gets each file and returns where to take it from. An empty
     *               text leaves the file out. Without it, all files are copied.
     * @param wrote Can stop it, also in the middle of a large file. What is there
     *              then is up to the caller.
     */
    static bool copyFolder(const QString& from, const QString& to,
                           const std::function<QString(const QString& file)>& choose = {}, const Wrote& wrote = {});

    /// Moves a notebook that isn't open, also to another disk. @p to mustn't exist.
    /// If it fails, the notebook is where it was.
    static bool moveFolder(const QString& from, const QString& to);

    static constexpr const char* kFolder = ".saving";

private:
    struct NewFile {
        QString file;
        Make make;       ///< Empty: a copy of source
        QString source;
    };
    bool stage(const NewFile& file) const;

    QString m_bundle;
    std::vector<NewFile> m_files;
    QStringList m_removed;
    std::function<void(const QStringList&)> m_beforeReplacing;
};
