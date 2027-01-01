// ============================================================================
// Download - Implementation
// ============================================================================

#include "Download.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QStorageInfo>
#include <QThread>
#include <QWaitCondition>

#include <algorithm>
#include <atomic>
#include <functional>
#include <utility>
#include <vector>

#ifdef Q_OS_ANDROID
#include <QJniEnvironment>
#include <QJniObject>
#else
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#endif

namespace {

constexpr int kPatienceMs = 20000;  // without a single byte

/// Of an answer, before anything is taken from it
struct Head {
    int status = 0;
    qint64 from = -1;     ///< Where it begins in the file. -1: it isn't a part
    qint64 length = -1;   ///< Of what comes. -1: it doesn't say
};
/// False: no more, please
using Begins = std::function<bool(const Head&)>;
using Take = std::function<bool(const char* data, qint64 size)>;

/// "bytes 100-199/200"
qint64 beginOf(const QString& range)
{
    bool ok = false;
    const qint64 from = range.section(QLatin1Char(' '), 1).section(QLatin1Char('-'), 0, 0).toLongLong(&ok);
    return ok ? from : -1;
}

} // namespace

class DownloadThread final : public QThread
{
    Q_OBJECT
public:
    /// @p before: one that may still write into the same file
    DownloadThread(const Download::What& what, std::shared_ptr<DownloadThread> before)
        : m_what(what), m_before(std::move(before)) {}
    void stop()
    {
        const QMutexLocker lock(&m_mutex);
        m_stop = true;
        m_wake.wakeAll();
        emit stopping();
    }

signals:
    void stopping();
    void moved(qint64 bytes);
    void ended(Download::Trouble trouble);

protected:
    void run() override
    {
        if (const auto before = std::move(m_before)) {
            before->QThread::wait();
        }
        const Download::Trouble trouble = get();
        if (!m_stop) {
            emit ended(trouble);
        }
    }

private:
    Download::Trouble get();
    bool open();
    bool take(const char* data, qint64 size);
    void rest(int ms)
    {
        QMutexLocker lock(&m_mutex);
        if (!m_stop) {
            m_wake.wait(&m_mutex, static_cast<unsigned long>(ms));
        }
    }
    /// Asks for what comes after @p from. Returns when it has ended, or was stopped
    void fetch(const QString& place, qint64 from, const Begins& begins, const Take& take);

    const Download::What m_what;
    std::shared_ptr<DownloadThread> m_before;
    QFile m_part;
    QCryptographicHash m_sum{QCryptographicHash::Sha256};
    qint64 m_here = 0;
    bool m_diskFull = false;
    QElapsedTimer m_told;
    QMutex m_mutex;
    QWaitCondition m_wake;
    std::atomic<bool> m_stop{false};
};

bool DownloadThread::open()
{
    m_part.close();
    m_part.setFileName(Download::partOf(m_what.path));
    m_sum.reset();
    m_here = 0;
    if (!QDir().mkpath(QFileInfo(m_what.path).absolutePath()) || !m_part.open(QIODevice::ReadWrite)) {
        return false;
    }
    if (m_part.size() > m_what.size && !m_part.resize(0)) {
        return false;
    }
    QByteArray block;
    while (!m_stop && !(block = m_part.read(1 << 20)).isEmpty()) {
        m_sum.addData(block);
        m_here += block.size();
    }
    return m_part.seek(m_here);
}

bool DownloadThread::take(const char* data, qint64 size)
{
    if (m_stop || m_here + size > m_what.size) {
        m_here += m_stop ? 0 : size;  // another file than the one wanted
        return false;
    }
    if (m_part.write(data, size) != size) {
        m_diskFull = true;
        return false;
    }
    m_sum.addData(QByteArray::fromRawData(data, qsizetype(size)));
    m_here += size;
    if (!m_told.isValid() || m_told.elapsed() > 150) {
        m_told.start();
        emit moved(m_here);
    }
    return true;
}

Download::Trouble DownloadThread::get()
{
    using Trouble = Download::Trouble;
    if (!open()) {
        return Trouble::Disk;
    }
    if (QStorageInfo disk(QFileInfo(m_what.path).absolutePath()); disk.isValid() && disk.bytesAvailable() < m_what.size - m_here + (8 << 20)) {
        return Trouble::NoSpace;
    }
    emit moved(m_here);
    const int places = int(m_what.places.size());
    int place = 0, failures = 0, wrong = 0;
    while (!m_stop && places > 0) {
        const qint64 before = m_here;
        if (m_here < m_what.size) {
            fetch(m_what.places.at(place), m_here, [this](const Head& head) {
                if (head.status != 200 && head.status != 206) {
                    return false;
                }
                if (head.from >= 0) {
                    return head.from == m_here;  // a part. (ModelScope says 200 for that, too)
                }
                if (head.length >= 0 && head.length != m_what.size) {
                    return false;  // a page that says that there is nothing
                }
                return m_here == 0 || (m_part.resize(0) && open());  // it only gives all of it
            }, [this](const char* data, qint64 size) { return take(data, size); });
        }
        if (m_stop) {
            break;
        }
        if (m_diskFull) {
            return Trouble::NoSpace;
        }
        if (m_here >= m_what.size) {
            if (m_here == m_what.size && m_sum.result().toHex() == m_what.sha256) {
                if (!m_part.flush()) {
                    return Trouble::NoSpace;
                }
                m_part.close();
                QFile::remove(m_what.path);
                return m_part.rename(m_what.path) ? Trouble::None : Trouble::Disk;
            }
            // Its beginning may be from another place. So each gets a chance to give all of it
            if (++wrong > places) {
                m_part.remove();
                return Trouble::WrongFile;
            }
            if (!m_part.resize(0) || !open()) {
                return Trouble::Disk;
            }
        } else if (m_here - before > (256 << 10)) {
            failures = 0;  // it does work, if badly
        } else if (++failures >= 2 * places) {
            return Trouble::Network;
        }
        place = (place + 1) % places;
        if (failures > 0) {
            rest(500 * failures);
        }
    }
    return Trouble::Network;
}

#ifdef Q_OS_ANDROID

// Qt has no OpenSSL there, and Android's own has the certificates that the user trusts.
void DownloadThread::fetch(const QString& place, qint64 from, const Begins& begins, const Take& take)
{
    QJniEnvironment env;
    const auto failed = [&env] { return env.checkAndClearExceptions(QJniEnvironment::OutputMode::Silent); };
    const QJniObject url("java/net/URL", "(Ljava/lang/String;)V", QJniObject::fromString(place).object<jstring>());
    if (failed() || !url.isValid()) {
        return;
    }
    const QJniObject connection = url.callObjectMethod("openConnection", "()Ljava/net/URLConnection;");
    if (failed() || !connection.isValid()) {
        return;
    }
    connection.callMethod<void>("setConnectTimeout", "(I)V", jint(kPatienceMs));
    connection.callMethod<void>("setReadTimeout", "(I)V", jint(kPatienceMs));
    const auto header = [&connection](const QString& name, const QString& value) {
        connection.callMethod<void>("setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V",
                                    QJniObject::fromString(name).object<jstring>(), QJniObject::fromString(value).object<jstring>());
    };
    header(QStringLiteral("Accept-Encoding"), QStringLiteral("identity"));
    header(QStringLiteral("User-Agent"), QStringLiteral("SpeedyNote"));
    if (from > 0) {
        header(QStringLiteral("Range"), QStringLiteral("bytes=%1-").arg(from));
    }
    Head head;
    head.status = connection.callMethod<jint>("getResponseCode", "()I");
    if (!failed() && head.status > 0) {
        const auto said = [&connection](const QString& name) {
            return connection.callObjectMethod("getHeaderField", "(Ljava/lang/String;)Ljava/lang/String;",
                                               QJniObject::fromString(name).object<jstring>()).toString();
        };
        bool ok = false;
        const qint64 length = said(QStringLiteral("Content-Length")).toLongLong(&ok);
        head.length = ok ? length : -1;
        head.from = beginOf(said(QStringLiteral("Content-Range")));
        failed();
        if (begins(head)) {
            const QJniObject stream = connection.callObjectMethod("getInputStream", "()Ljava/io/InputStream;");
            constexpr jint kBlock = 64 << 10;
            const jbyteArray block = env->NewByteArray(kBlock);
            QByteArray bytes(kBlock, Qt::Uninitialized);
            while (!failed() && stream.isValid() && block && !m_stop) {
                const jint size = stream.callMethod<jint>("read", "([B)I", block);
                if (failed() || size < 0) {
                    break;
                }
                env->GetByteArrayRegion(block, 0, size, reinterpret_cast<jbyte*>(bytes.data()));
                if (!take(bytes.constData(), size)) {
                    break;
                }
            }
            if (block) {
                env->DeleteLocalRef(block);
            }
        }
    }
    connection.callMethod<void>("disconnect", "()V");
    failed();
}

#else

void DownloadThread::fetch(const QString& place, qint64 from, const Begins& begins, const Take& take)
{
    QNetworkAccessManager network;
    QNetworkRequest request{QUrl(place)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(kPatienceMs);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setRawHeader("User-Agent", "SpeedyNote");
    if (from > 0) {
        request.setRawHeader("Range", "bytes=" + QByteArray::number(from) + '-');
    }
    const std::unique_ptr<QNetworkReply> reply(network.get(request));
    reply->setReadBufferSize(1 << 20);
    QEventLoop loop;  // of this thread, which has nothing else to do
    bool begun = false;
    const auto read = [&] {
        if (!begun) {
            Head head;
            head.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            bool ok = false;
            const qint64 length = reply->rawHeader("Content-Length").toLongLong(&ok);
            head.length = ok ? length : -1;
            head.from = beginOf(QString::fromLatin1(reply->rawHeader("Content-Range")));
            begun = true;
            if (!begins(head)) {
                reply->abort();
                return;
            }
        }
        while (true) {
            const QByteArray bytes = reply->read(64 << 10);
            if (bytes.isEmpty()) {
                return;
            }
            if (!take(bytes.constData(), bytes.size())) {
                reply->abort();
                return;
            }
        }
    };
    connect(reply.get(), &QIODevice::readyRead, &loop, read);
    connect(reply.get(), &QNetworkReply::finished, &loop, [&] {
        if (reply->error() == QNetworkReply::NoError && reply->bytesAvailable() > 0) {
            read();
        }
        loop.quit();
    });
    connect(this, &DownloadThread::stopping, &loop, [&loop] { loop.quit(); });
    if (!m_stop && !reply->isFinished()) {
        loop.exec();
    }
    reply->disconnect(&loop);
    reply->abort();
}

#endif

// ============================================================================

Download::Download(QObject* parent) : QObject(parent) {}

Download::~Download()
{
    stop();
    if (m_leaving && !m_leaving->isFinished()) {
        // It waits for an answer that may never come. The app doesn't
        static std::vector<std::shared_ptr<DownloadThread>>& lost = *new std::vector<std::shared_ptr<DownloadThread>>;
        lost.push_back(std::move(m_leaving));
    }
}

void Download::start(const What& what)
{
    stop();
    m_thread = std::make_shared<DownloadThread>(what, std::exchange(m_leaving, nullptr));
    connect(m_thread.get(), &DownloadThread::moved, this, &Download::moved);
    connect(m_thread.get(), &DownloadThread::ended, this, [this](Trouble trouble) {
        m_thread->wait();
        m_thread.reset();
        emit ended(trouble);
    });
    m_thread->start(QThread::LowPriority);
}

void Download::stop()
{
    if (const auto thread = std::exchange(m_thread, nullptr)) {
        thread->disconnect(this);
        thread->stop();
        if (!thread->wait(200)) {
            m_leaving = thread;
        }
    }
}

#include "Download.moc"
