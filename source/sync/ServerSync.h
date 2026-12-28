#pragma once

// ============================================================================
// ServerSync - keeps a folder of notebooks and a folder on a WebDAV server the same
// ============================================================================
// For each notebook: look what has changed on the server since the last time, fetch
// that, merge it with what has changed here, and send the result.
//
// Several devices do this whenever they like, without knowing of each other. So
//
//  - A file on the server is only replaced if it is still the one that was fetched. If
//    not, another device was faster: look and merge again.
//  - Files are sent in the order of a save: pictures, then pages, then the main file
//    that lists them. What is deleted goes last. Whoever looks in between sees a
//    complete notebook.
//  - A new notebook starts with a file ".sending" that has its id, so two devices don't
//    fill the same folder with different notebooks. It goes when the main file is there.
//  - It can be interrupted anywhere. What is known about the server is written down
//    after it is true, never before. What isn't written down is looked at again, and
//    merging the same thing twice does nothing.
//
// Notebooks are never deleted because they are missing on the other side. That is
// only said. Renamed ones are recognised by their id.
//
// What is noted, for each folder and server (DeviceStore):
//
//     notebooks/<hash>.json   of each notebook: its files, as they were on both sides
//     work/<hash>/            what was fetched, until it is merged
// ============================================================================

#include "LocalMerge.h"
#include "WebDav.h"

#include <QCoreApplication>
#include <QHash>
#include <QMap>
#include <QSet>

#include <functional>
#include <memory>

class QLockFile;

class ServerSync {
    Q_DECLARE_TR_FUNCTIONS(ServerSync)
public:
    struct Options {
        WebDav::Login login;
        QString folder;          ///< On this device
        QString only;            ///< One notebook in it. Empty: all.
        bool dryRun = false;     ///< Changes nothing, here or there. It does fetch.
        bool bringBack = false;  ///< Notebooks that were deleted on one side
        const std::atomic<bool>* cancelled = nullptr;
    };
    using Report = std::function<void(const SyncResult&)>;

    explicit ServerSync(const Options& options);
    ~ServerSync();

    /// Calls @p report for each notebook. False if it had to stop: see error().
    bool run(const Report& report);

    WebDav::Error error() const { return m_error; }
    QString message() const { return m_message; }
    /// What the user should know apart from single notebooks
    const QStringList& notes() const { return m_notes; }
    const WebDav& server() const { return m_dav; }

    // For tests: called before each step that something could happen in between
    static inline std::function<void(const char* step)> s_before;

    static constexpr const char* kSending = ".sending";
    /// Other devices may be faster so many times.
    static constexpr int kTries = 6;

private:
    /// A file as it was the same here and there.
    struct Known {
        QString signature;   ///< There. Empty: it was sent, but the server didn't give a tag.
        QByteArray hash;
        qint64 size = 0;     ///< Here
        qint64 modified = 0; ///< Here. 0: look at the content.
    };
    struct State {
        QString path;       ///< In the folder
        QString id;
        QString folderTag;  ///< When all was the same
        QMap<QString, Known> files;
    };
    struct Fetched {
        QString signature;
        QString tag;
        QByteArray hash;
    };
    enum class Next { GoOn, Done, Again, Stop };

    bool prepare();
    bool lookAround();
    bool probe();
    bool stop(WebDav::Error error, const QString& message);
    /// False if it had to stop.
    bool followRenamed(const Report& report);
    SyncResult sync(const QString& path);
    /// GoOn: all is done.
    Next attempt(const QString& path, SyncResult& result, bool first);
    Next arrive(const QString& path, SyncResult& result);
    Next lookInto(const QString& path, const QString& id, SyncResult& result);
    Next fetch(const QString& path, QStringList files, SyncResult& result);
    Next fetchSome(const QString& path, const QStringList& files, SyncResult& result);
    Next send(const QString& path, State& state, const QStringList& files, const QStringList& gone,
              const QMap<QString, Known>& local, SyncResult& result);
    Next putAll(const QString& path, State& state, const QStringList& files, const QMap<QString, Known>& local,
                SyncResult& result);
    /// Folders on the server, those they are in as well.
    Next makeFolders(const QStringList& folders, SyncResult& result);
    /// Whether these files on the server are still as they were seen. For servers that
    /// don't check that themselves.
    Next checkFirst(const QString& path, const QStringList& files, SyncResult& result);
    bool syncPdfs();
    bool isAsKnown(const QString& path, const State& state) const;
    void wait(int ms);

    /// Fills in the result, and says how it goes on.
    Next failed(const WebDav::Job& job, SyncResult& result);

    State readState(const QString& path) const;
    void writeState(const State& state);
    void forgetState(const QString& path);
    void removeOldWork(const QSet<QString>& paths) const;
    QString stateFile(const QString& path) const;
    QString workFolder(const QString& path) const;
    void readFetched(const QString& path);
    void writeFetched(const QString& path) const;
    QString here(const QString& path) const { return m_folder + QLatin1Char('/') + path; }
    /// A file here. Its hash is from the notes if it hasn't changed since.
    static Known lookHere(const QString& file, const Known& before);

    Options m_options;
    WebDav m_dav;
    QString m_folder;
    QString m_store;
    std::unique_ptr<QLockFile> m_lock;
    WebDav::Error m_error = WebDav::Error::None;
    QString m_message;
    QStringList m_notes;
    int m_troubles = 0;         ///< Notebooks with which the server had a problem
    bool m_checkFirst = false;  ///< The server replaces files whatever it is told

    QStringList m_here;                       ///< Notebooks
    QMap<QString, WebDav::Entry> m_there;     ///< The same on the server
    QMap<QString, WebDav::Entry> m_otherFiles;///< Next to notebooks, on the server
    QSet<QString> m_foldersThere;
    QMap<QString, QString> m_known;           ///< Notebooks that were on both sides: their ids
    QSet<QString> m_leaveOut;                 ///< This time

    QMap<QString, SyncResult> m_moved;        ///< Renamed just now: new name -> what is to be said

    // Of the notebook that is being looked at
    bool m_changedHere = false;
    QMap<QString, WebDav::Entry> m_files;
    bool m_isBeingSent = false;         ///< There is a kSending on the server
    QHash<QString, Fetched> m_fetched;
    QHash<QString, QString> m_refused;  ///< File -> signature with which it was not replaced
};
