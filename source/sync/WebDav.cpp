// ============================================================================
// WebDav - Implementation
// ============================================================================

#include "WebDav.h"

#include <QAuthenticator>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QXmlStreamReader>

#include <algorithm>

namespace {

constexpr qint64 kMostXml = 256 * 1024 * 1024;

/// Some servers mark a tag as weak ("W/") as long as the file is new, and drop the mark later.
QString cleanTag(QString tag)
{
    tag = tag.trimmed();
    if (tag.startsWith(QLatin1String("W/"))) {
        tag.remove(0, 2);
    }
    if (tag.size() >= 2 && tag.startsWith(QLatin1Char('"')) && tag.endsWith(QLatin1Char('"'))) {
        tag = tag.mid(1, tag.size() - 2);
    }
    if (tag.endsWith(QLatin1String("-gzip"))) {
        tag.chop(5);
    }
    return tag;
}

QString tagIn(const QNetworkReply& reply)
{
    const QByteArray tag = reply.rawHeader("ETag");
    return cleanTag(QString::fromUtf8(tag.isEmpty() ? reply.rawHeader("OC-ETag") : tag));
}

bool isThisComputer(const QUrl& url)
{
    const QString host = url.host();
    return host == QLatin1String("localhost") || QHostAddress(host).isLoopback();
}

} // namespace

struct WebDav::Running {
    Job* job = nullptr;
    QPointer<QNetworkReply> reply;
    std::unique_ptr<QFile> file;
    QByteArray data;       ///< Of an answer that isn't a file
    int tries = 0;
    int waitMs = 0;
    bool diskFull = false;
    bool tooLarge = false;
    bool again = false;
    bool done = false;
};

QString WebDav::Entry::signature(const QString& tag, qint64 size, const QString& modified)
{
    if (!tag.isEmpty()) {
        return tag + QLatin1Char('|') + QString::number(size);
    }
    return size >= 0 && !modified.isEmpty() ? QStringLiteral("|%1|%2").arg(size).arg(modified) : QString();
}

WebDav::WebDav(const Login& login, const std::atomic<bool>* cancelled)
    : m_login(login)
    , m_cancelled(cancelled)
    , m_network(std::make_unique<QNetworkAccessManager>())
{
    QString path = m_login.folder.path(QUrl::FullyEncoded);
    if (!path.endsWith(QLatin1Char('/'))) {
        path += QLatin1Char('/');
    }
    m_login.folder.setPath(path, QUrl::StrictMode);
    m_login.folder.setQuery(QString());
    m_login.folder.setFragment(QString());
    connect(m_network.get(), &QNetworkAccessManager::authenticationRequired, this,
            [this](QNetworkReply* reply, QAuthenticator* authenticator) {
        // Only for Digest: with the other kind, the password was sent and is wrong
        if (m_digest && !reply->property("asked").toBool()) {
            reply->setProperty("asked", true);
            authenticator->setUser(m_login.user);
            authenticator->setPassword(QString::fromUtf8(m_login.password));
        }
    });
}

WebDav::~WebDav() = default;

QString WebDav::problemOf(const Login& login)
{
    const QUrl& url = login.folder;
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || url.host().isEmpty() || (scheme != QLatin1String("https") && scheme != QLatin1String("http"))) {
        return tr("The address of the server has to start with https://");
    }
    if (!url.userInfo().isEmpty()) {
        return tr("The name and the password don't belong in the address of the server.");
    }
    if (scheme == QLatin1String("http") && !login.allowUnencrypted && !isThisComputer(url)) {
        return tr("With http://, everybody on the way can read the password and the notebooks. Use https://");
    }
    return {};
}

bool WebDav::isSafeName(const QString& name)
{
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..") || name.contains(QLatin1Char('/'))
        || name.toUtf8().size() > 250) {
        return false;
    }
    for (const QChar c : name) {
        if (c.unicode() < 32 || c == QLatin1Char('\\') || c.unicode() == 127) {
            return false;
        }
    }
#if defined(Q_OS_WIN) || defined(Q_OS_ANDROID)
    static const QRegularExpression notAllowed(QStringLiteral(R"([:*?"<>|])"));
    if (name.contains(notAllowed)) {
        return false;
    }
#endif
#ifdef Q_OS_WIN
    static const QRegularExpression device(QStringLiteral(R"(^(con|prn|aux|nul|com\d|lpt\d)(\..*)?$)"),
                                           QRegularExpression::CaseInsensitiveOption);
    if (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')) || name.contains(device)) {
        return false;
    }
#endif
    return true;
}

QUrl WebDav::urlOf(const QString& path, bool folder) const
{
    QString encoded = m_login.folder.path(QUrl::FullyEncoded);
    const QStringList names = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (qsizetype i = 0; i < names.size(); ++i) {
        encoded += QString::fromLatin1(QUrl::toPercentEncoding(names[i], ",()"));
        if (folder || i + 1 < names.size()) {
            encoded += QLatin1Char('/');
        }
    }
    QUrl url = m_login.folder;
    url.setPath(encoded, QUrl::StrictMode);
    return url;
}

void WebDav::fail(Job& job, Error error, const QString& text) const
{
    job.error = error;
    job.text = text;
}

WebDav::Job WebDav::run(Job job)
{
    QList<Job> jobs{std::move(job)};
    run(jobs);
    return jobs.takeFirst();
}

void WebDav::run(QList<Job>& jobs, const std::function<bool(Job&)>& done)
{
    QEventLoop loop;
    QList<std::shared_ptr<Running>> running;
    qsizetype next = 0;
    bool goOn = true;
    const auto isCancelled = [this] { return m_cancelled && m_cancelled->load(); };

    // Finished ones are only marked in between, as their signals come from anywhere
    m_wake = [&loop] { loop.quit(); };
    QTimer watch;
    connect(&watch, &QTimer::timeout, &loop, [&] {
        if (isCancelled()) {
            loop.quit();
        }
    });
    watch.start(100);

    for (;;) {
        if (isCancelled()) {
            goOn = false;
            for (const auto& one : std::as_const(running)) {
                one->done = true;
                fail(*one->job, Error::Cancelled, tr("Cancelled."));
                if (one->reply) {
                    one->reply->disconnect(this);
                    one->reply->abort();
                    one->reply->deleteLater();
                }
                if (one->job->kind == Job::Get && one->file) {
                    one->file->remove();
                }
            }
            running.clear();
            break;
        }
        for (qsizetype i = 0; i < running.size();) {
            if (running[i]->done) {
                Job& job = *running[i]->job;
                running.removeAt(i);
                goOn = (!done || done(job)) && goOn;
            } else {
                ++i;
            }
        }
        while (goOn && next < jobs.size() && running.size() < kAtOnce) {
            auto one = std::make_shared<Running>();
            one->job = &jobs[next++];
            running.append(one);
            start(one);
        }
        if (running.isEmpty()) {
            break;
        }
        if (std::none_of(running.cbegin(), running.cend(), [](const auto& one) { return one->done; })) {
            loop.exec();
        }
    }
    m_wake = {};
    for (; next < jobs.size(); ++next) {
        fail(jobs[next], Error::Cancelled, tr("Cancelled."));
    }
}

void WebDav::start(const std::shared_ptr<Running>& running)
{
    Job& job = *running->job;
    ++running->tries;
    ++m_requests;
    running->data.clear();
    running->again = false;
    job.entries.clear();
    job.refused.clear();

    const auto stop = [&](const QString& text) {
        fail(job, Error::Disk, text);
        running->done = true;
    };
    // Apache insists on the slash at the end
    const bool isFolder = job.kind == Job::Look || job.kind == Job::MakeFolder || job.kind == Job::Move;
    QNetworkRequest request(urlOf(job.path, isFolder));
    // To another server, the password would go along
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    // The server may think about a large file for a while when all of it is there
    request.setTransferTimeout(job.kind == Job::Put ? s_timeoutMs * 3 : s_timeoutMs);
#endif
    request.setRawHeader("User-Agent", "SpeedyNote");
    request.setRawHeader("Accept-Encoding", "identity");
    if (!m_digest && !m_login.user.isEmpty()) {
        request.setRawHeader("Authorization",
                             "Basic " + (m_login.user.toUtf8() + ':' + m_login.password).toBase64());
    }
    if (!job.onlyIf.isEmpty()) {
        request.setRawHeader("If-Match", '"' + job.onlyIf.toUtf8() + '"');
    } else if (job.onlyIfNew) {
        request.setRawHeader("If-None-Match", "*");
    }

    QNetworkReply* reply = nullptr;
    switch (job.kind) {
    case Job::Look:
    case Job::LookAtOne: {
        static const QByteArray question =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<d:propfind xmlns:d=\"DAV:\" xmlns:oc=\"http://owncloud.org/ns\"><d:prop><d:getetag/><d:getcontentlength/>"
            "<d:getlastmodified/><d:resourcetype/><oc:id/></d:prop></d:propfind>";
        request.setRawHeader("Depth", job.kind == Job::Look ? "1" : "0");
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/xml; charset=utf-8"));
        reply = m_network->sendCustomRequest(request, "PROPFIND", question);
        break;
    }
    case Job::Get:
        QDir().mkpath(QFileInfo(job.file).path());
        running->file = std::make_unique<QFile>(job.file + QStringLiteral(".part"));
        if (!running->file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            stop(tr("Can't write to %1").arg(job.file));
            return;
        }
        reply = m_network->get(request);
        break;
    case Job::Put:
        running->file = std::make_unique<QFile>(job.file);
        if (!running->file->open(QIODevice::ReadOnly)) {
            stop(tr("Can't read %1").arg(job.file));
            return;
        }
        job.size = running->file->size();
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/octet-stream"));
        request.setHeader(QNetworkRequest::ContentLengthHeader, job.size);
        reply = m_network->put(request, running->file.get());
        break;
    case Job::MakeFolder:
        reply = m_network->sendCustomRequest(request, "MKCOL");
        break;
    case Job::Delete:
        reply = m_network->deleteResource(request);
        break;
    case Job::Move:
        request.setRawHeader("Destination", urlOf(job.to, true).toEncoded());
        request.setRawHeader("Overwrite", "F");
        reply = m_network->sendCustomRequest(request, "MOVE");
        break;
    }
    running->reply = reply;
    reply->setProperty("job", int(job.kind));
    connect(reply, &QNetworkReply::readyRead, this, [this, running, reply] {
        const QByteArray data = reply->readAll();
        m_received += data.size();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (running->job->kind == Job::Get && status == 200) {
            if (running->file->write(data) != data.size()) {
                running->diskFull = true;
                reply->abort();
            }
        } else if (running->data.size() + data.size() > kMostXml) {
            running->tooLarge = true;
            reply->abort();
        } else {
            running->data += data;
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, running] { finished(running); });
}

void WebDav::finished(const std::shared_ptr<Running>& running)
{
    if (running->done || !running->reply) {
        return;
    }
    Job& job = *running->job;
    const bool again = judge(*running);
    running->reply->deleteLater();
    running->reply = nullptr;
    if (job.kind == Job::Get && running->file) {
        const QString part = running->file->fileName();
        const bool written = running->file->flush();
        running->file->close();
        if (job.ok() && !again) {
            job.size = QFileInfo(part).size();
            QFile::remove(job.file);
            if (!written || !QFile::rename(part, job.file)) {
                fail(job, Error::Disk, tr("Can't write to %1").arg(job.file));
            }
        }
        if (!job.ok() || again) {
            QFile::remove(part);
        }
    } else if (job.kind == Job::Put && job.ok() && !again) {
        m_sent += job.size;
    }
    running->file.reset();

    if (again) {
        const int wait = running->again ? 0 : std::max(running->waitMs, s_waitMs << (running->tries - 1));
        QTimer::singleShot(wait, this, [this, running] {
            if (!running->done) {
                running->job->error = Error::None;
                running->job->text.clear();
                start(running);
                if (running->done && m_wake) {
                    m_wake();
                }
            }
        });
        return;
    }
    running->done = true;
    if (m_wake) {
        m_wake();
    }
}

bool WebDav::judge(Running& running)
{
    Job& job = *running.job;
    const QNetworkReply& reply = *running.reply;
    const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool mayTry = running.tries < kTries;
    const QString host = m_login.folder.host();
    job.error = Error::None;

    if (running.diskFull) {
        fail(job, Error::Disk, tr("There is no space left on the disk."));
        return false;
    }
    if (running.tooLarge) {
        fail(job, Error::NotWebDav, tr("The answer of %1 has no end.").arg(host));
        return false;
    }
    switch (reply.error()) {
    case QNetworkReply::SslHandshakeFailedError:
        fail(job, Error::Encryption, tr("The connection to %1 isn't safe: %2").arg(host, reply.errorString()));
        return false;
    case QNetworkReply::HostNotFoundError:
        fail(job, Error::Network, tr("%1 can't be found. Is the address right, and is there a network?").arg(host));
        return false;
    default:
        break;
    }
    // Nothing, or only a part, whatever the first line said
    const bool brokeOff = reply.error() != QNetworkReply::NoError && (status == 0 || (status >= 200 && status < 300));
    if (brokeOff) {
        fail(job, Error::Network, reply.error() == QNetworkReply::OperationCanceledError
                 ? tr("%1 doesn't answer.").arg(host)
                 : tr("The connection to %1 breaks off: %2").arg(host, reply.errorString()));
        return mayTry && reply.error() != QNetworkReply::ConnectionRefusedError;
    }

    switch (status) {
    case 401:
        if (!m_digest && reply.rawHeader("WWW-Authenticate").toLower().contains("digest")
            && !reply.rawHeader("WWW-Authenticate").toLower().contains("basic")) {
            m_digest = true;
            return running.again = true;
        }
        if (m_digest && running.tries == 1) {
            return running.again = true;  // was sent before it was known
        }
        fail(job, Error::Login, m_login.password.isEmpty()
                 ? tr("%1 wants a name and a password.").arg(host)
                 : tr("%1 doesn't accept the name or the password. Some servers want an app password.").arg(host));
        return false;
    case 403:
        fail(job, Error::Forbidden, tr("%1 doesn't allow this: %2").arg(host, job.path.isEmpty() ? m_login.folder.path() : job.path));
        return false;
    case 404:
    case 410:
        if (job.kind != Job::Delete) {
            fail(job, Error::NotFound, tr("Not on the server: %1").arg(job.path.isEmpty() ? m_login.folder.path() : job.path));
        }
        return false;
    case 409:  // the folder it belongs in isn't there
        fail(job, Error::NotFound, tr("The folder isn't on the server: %1").arg(job.path));
        return false;
    case 405:
        if (job.kind == Job::MakeFolder) {
            return false;  // there is one already
        }
        fail(job, Error::NotWebDav, tr("There is no WebDAV at %1. Look for the right address in the settings of the server.")
                                        .arg(m_login.folder.toDisplayString()));
        return false;
    case 412:
        fail(job, Error::Changed, tr("It has changed on the server: %1").arg(job.path));
        return false;
    case 413:
    case 507:
        fail(job, Error::NoSpace, status == 413 ? tr("Too large for the server: %1").arg(job.path) : tr("There is no space left on the server."));
        return false;
    case 423:
    case 425:
    case 429:
        running.waitMs = std::clamp(reply.rawHeader("Retry-After").toInt(), 0, 120) * 1000;
        fail(job, Error::Server, status == 423 ? tr("Somebody has locked it on the server: %1").arg(job.path) : tr("%1 is busy.").arg(host));
        return mayTry;
    default:
        break;
    }
    if (status >= 300 && status < 400) {
        const QUrl to = reply.url().resolved(QUrl::fromEncoded(reply.rawHeader("Location")));
        fail(job, Error::Moved, tr("%1 sends us to another address: %2. If that is the right one, use it.")
                                    .arg(host, to.toDisplayString(QUrl::RemoveUserInfo | QUrl::RemoveQuery)));
        return false;
    }
    if (status >= 500) {
        running.waitMs = std::clamp(reply.rawHeader("Retry-After").toInt(), 0, 120) * 1000;
        fail(job, Error::Server, tr("%1 has a problem (%2).").arg(host).arg(status));
        return mayTry && status != 501;
    }
    if (status < 200 || status >= 300) {
        fail(job, Error::Server, tr("%1 answers with %2 for %3").arg(host).arg(status).arg(job.path));
        return false;
    }

    switch (job.kind) {
    case Job::Look:
    case Job::LookAtOne:
        if (status != 207 || !readEntries(running.data, reply.url(), job)) {
            const bool cut = status == 207 && mayTry;  // some break off in the middle and call it done
            fail(job, Error::NotWebDav, status == 207 ? tr("The answer of %1 is damaged.").arg(host)
                     : tr("There is no WebDAV at %1. Look for the right address in the settings of the server.")
                           .arg(m_login.folder.toDisplayString()));
            return cut;
        }
        break;
    case Job::Get:
        if (status != 200) {
            fail(job, Error::Server, tr("%1 answers with %2 for %3").arg(host).arg(status).arg(job.path));
            return false;
        }
        job.tag = tagIn(reply);
        break;
    case Job::Put:
        job.tag = tagIn(reply);
        break;
    case Job::MakeFolder:
        job.made = true;
        break;
    default:
        if (status == 207) {  // some of what is in the folder failed
            fail(job, Error::Server, tr("The server couldn't do it all: %1").arg(job.path));
        }
        break;
    }
    return false;
}

bool WebDav::readEntries(const QByteArray& data, const QUrl& asked, Job& job) const
{
    struct Found {
        QStringList names;  // of its whole path
        Entry entry;
        bool safe = true;
    };
    const auto namesOf = [](const QUrl& url, bool& safe) {
        QStringList names;
        const QList<QByteArray> parts = url.path(QUrl::FullyEncoded).toUtf8().split('/');
        for (const QByteArray& part : parts) {
            if (!part.isEmpty()) {
                names.append(QString::fromUtf8(QByteArray::fromPercentEncoding(part)));
                safe = safe && !names.last().contains(QLatin1Char('/'));
            }
        }
        return names;
    };
    const QLatin1String dav("DAV:");

    QList<Found> all;
    QXmlStreamReader xml(data);
    bool isAnswer = false;
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement || xml.namespaceUri() != dav) {
            continue;
        }
        if (xml.name() == QLatin1String("multistatus")) {
            isAnswer = true;
        } else if (isAnswer && xml.name() == QLatin1String("response")) {
            Found found;
            bool gone = false;
            // Each group of properties has its own status, which comes last
            while (xml.readNextStartElement()) {
                if (xml.namespaceUri() == dav && xml.name() == QLatin1String("href")) {
                    found.names = namesOf(asked.resolved(QUrl(xml.readElementText().trimmed(), QUrl::TolerantMode)), found.safe);
                } else if (xml.namespaceUri() == dav && xml.name() == QLatin1String("status")) {
                    gone = !xml.readElementText().contains(QLatin1String(" 200"));
                } else if (xml.namespaceUri() == dav && xml.name() == QLatin1String("propstat")) {
                    Entry entry;
                    bool good = true;
                    while (xml.readNextStartElement()) {
                        if (xml.name() == QLatin1String("status")) {
                            good = xml.readElementText().contains(QLatin1String(" 200"));
                        } else if (xml.name() == QLatin1String("prop")) {
                            while (xml.readNextStartElement()) {
                                if (xml.name() == QLatin1String("getetag")) {
                                    entry.tag = cleanTag(xml.readElementText());
                                } else if (xml.name() == QLatin1String("getcontentlength")) {
                                    bool ok = false;
                                    const qint64 size = xml.readElementText().trimmed().toLongLong(&ok);
                                    entry.size = ok ? size : -1;
                                } else if (xml.name() == QLatin1String("getlastmodified")) {
                                    entry.modified = xml.readElementText().trimmed();
                                } else if (xml.name() == QLatin1String("resourcetype")) {
                                    while (xml.readNextStartElement()) {
                                        entry.folder = entry.folder || xml.name() == QLatin1String("collection");
                                        xml.skipCurrentElement();
                                    }
                                } else if (xml.name() == QLatin1String("id") && xml.namespaceUri() != dav) {
                                    // Nextcloud and ownCloud. Only they promise this of a folder's tag.
                                    entry.deepTag = !xml.readElementText().trimmed().isEmpty();
                                } else {
                                    xml.skipCurrentElement();
                                }
                            }
                        } else {
                            xml.skipCurrentElement();
                        }
                    }
                    if (good) {
                        found.entry = entry;
                    }
                } else {
                    xml.skipCurrentElement();
                }
            }
            if (!gone) {
                all.append(found);
            }
        }
    }
    if (xml.hasError() || !isAnswer || all.isEmpty()) {
        return false;
    }

    // The folder itself is one of them. A server behind another one may give paths that
    // start differently, so if none is what was asked for, it is the shortest.
    bool ignored = true;
    const QStringList self = namesOf(asked, ignored);
    qsizetype depth = self.size();
    if (std::none_of(all.cbegin(), all.cend(), [&](const Found& f) { return f.names == self; })) {
        depth = std::min_element(all.cbegin(), all.cend(), [](const Found& a, const Found& b) {
            return a.names.size() < b.names.size();
        })->names.size();
    }
    for (Found& found : all) {
        found.entry.path = job.path;
        if (job.kind == Job::LookAtOne) {
            if (found.names.size() == depth) {
                job.entries = {found.entry};
                return true;
            }
        } else if (found.names.size() == depth + 1 && found.safe && isSafeName(found.names.last())) {
            found.entry.path = (job.path.isEmpty() ? QString() : job.path + QLatin1Char('/')) + found.names.last();
            job.entries.append(found.entry);
        } else if (found.names.size() == depth + 1) {
            job.refused.append(found.names.last());
        } else if (found.names.size() == depth && !found.entry.folder) {
            return false;  // a file was asked for as if it were a folder
        }
    }
    return job.kind == Job::Look;
}
