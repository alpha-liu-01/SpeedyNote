#pragma once

// ============================================================================
// Download - one file from the internet
// ============================================================================
// What has come stays beside the file as "….part": after a break, a lost network or a new
// start of the app it goes on from there, also from another place. It only becomes the file
// if it is the one that was wanted (size and SHA-256).
//
// Everything happens on a thread of its own, signals come on the thread of this object.
// ============================================================================

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

class DownloadThread;

class Download final : public QObject
{
    Q_OBJECT

public:
    struct What {
        QStringList places;    ///< URLs of the same file. If one doesn't answer, the next
        QString path;          ///< Where it goes. Folders are made
        qint64 size = 0;
        QByteArray sha256;     ///< As hex
    };
    enum class Trouble { None, Network, NoSpace, Disk, WrongFile };
    Q_ENUM(Trouble)

    explicit Download(QObject* parent = nullptr);
    /// Ends as stop() does.
    ~Download() override;

    void start(const What& what);
    /// What is there is kept. Says nothing any more.
    void stop();
    bool isRunning() const { return m_thread != nullptr; }

    static QString partOf(const QString& path) { return path + QStringLiteral(".part"); }

signals:
    void moved(qint64 bytes);              ///< That are there now. A few times each second
    void ended(Download::Trouble trouble);

private:
    std::shared_ptr<DownloadThread> m_thread;
    std::shared_ptr<DownloadThread> m_leaving;  ///< Stopped, but not at its end yet
};
