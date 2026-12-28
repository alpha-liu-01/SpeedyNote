#pragma once

// ============================================================================
// WebDav - files on a server
// ============================================================================
// Just what sync needs of WebDAV: look into a folder, get and put files, and only
// replace a file if it is still the one that was seen before.
//
// Several requests are made at the same time. run() returns when all are done, and
// keeps an event loop going until then, so it can be used on any thread.
//
// Connections break, and servers are busy: then a request is made again, a few times.
// All of them can be repeated without harm. A PUT that did arrive is refused the second
// time, as the file has changed, and whoever asked looks again.
//
// The password goes to the server in the address, to nobody else, and only encrypted.
// It is never part of a message.
// ============================================================================

#include <QByteArray>
#include <QCoreApplication>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <atomic>
#include <functional>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

class WebDav : public QObject {
    Q_OBJECT
public:
    enum class Error {
        None,
        Cancelled,
        Network,     ///< Not reached, or it broke off each time
        Encryption,  ///< The certificate isn't right
        Login,
        Forbidden,
        NotFound,
        Changed,     ///< It isn't the file that was seen before
        NoSpace,
        NotWebDav,
        Moved,       ///< The server says another address
        Server,      ///< Anything else that it says
        Disk,        ///< On this device
    };

    /// What is on the server.
    struct Entry {
        QString path;       ///< From the folder of the login on, "a/b.json"
        bool folder = false;
        QString tag;        ///< The server gives each version of a file another one. May be empty.
        qint64 size = -1;
        QString modified;
        /// Folders: the tag is another one whenever anything below it has changed
        bool deepTag = false;

        /// The same as long as the file is. Empty if the server says too little.
        QString signature() const { return signature(tag, size, modified); }
        static QString signature(const QString& tag, qint64 size, const QString& modified);
    };

    struct Job {
        enum Kind { Look, LookAtOne, Get, Put, MakeFolder, Delete, Move };
        Kind kind = Look;
        QString path;
        QString file;         ///< Get: where to. Put: what.
        QString to;           ///< Move. Of folders only.
        QString onlyIf;       ///< Put, Delete: only if it still has this tag
        bool onlyIfNew = false;

        Error error = Error::None;
        QString text;         ///< For the user, if there is an error
        QList<Entry> entries; ///< Look: what is in the folder. LookAtOne: itself.
        QStringList refused;  ///< Look: names that can't be files on this device
        QString tag;          ///< Get, Put: of the version that was sent. May be empty.
        qint64 size = 0;      ///< Get, Put
        bool made = false;    ///< MakeFolder: it wasn't there before

        bool ok() const { return error == Error::None; }
    };

    struct Login {
        QUrl folder;
        QString user;
        QByteArray password;
        bool allowUnencrypted = false;
    };

    explicit WebDav(const Login& login, const std::atomic<bool>* cancelled = nullptr);
    ~WebDav() override;

    /// Why this address can't be used. Empty if it can.
    static QString problemOf(const Login& login);

    /// @p done is called for each one as soon as it is done. If it returns false, no more
    /// are started. Those that weren't are Cancelled.
    void run(QList<Job>& jobs, const std::function<bool(Job&)>& done = {});
    Job run(Job job);

    /// A name in a folder that can be a file on this device, and isn't meant to do harm.
    static bool isSafeName(const QString& name);

    // Tests change these
    static inline int s_timeoutMs = 60 * 1000;   ///< Without a byte in either direction
    static inline int s_waitMs = 1000;           ///< Before trying again. Doubles each time.
    static constexpr int kTries = 5;
    static constexpr int kAtOnce = 6;

    qint64 bytesSent() const { return m_sent; }
    qint64 bytesReceived() const { return m_received; }
    int requests() const { return m_requests; }

private:
    struct Running;
    void start(const std::shared_ptr<Running>& running);
    void finished(const std::shared_ptr<Running>& running);
    /// Whether it is worth trying again.
    bool judge(Running& running);
    QUrl urlOf(const QString& path, bool folder) const;
    bool readEntries(const QByteArray& xml, const QUrl& asked, Job& job) const;
    void fail(Job& job, Error error, const QString& text) const;

    Login m_login;
    const std::atomic<bool>* m_cancelled;
    std::unique_ptr<QNetworkAccessManager> m_network;
    bool m_digest = false;  ///< The server wants another kind of login
    std::function<void()> m_wake;
    qint64 m_sent = 0;
    qint64 m_received = 0;
    int m_requests = 0;
};
