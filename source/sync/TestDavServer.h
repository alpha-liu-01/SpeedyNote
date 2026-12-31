#pragma once

// ============================================================================
// TestDavServer - a WebDAV server that misbehaves on demand (test-only)
// ============================================================================
// Everything is in memory. Before it answers a request it asks `fault` whether
// something goes wrong this time: it breaks off before or after doing what it was
// asked, sends half of a file, takes its time, or never answers at all.
//
// The switches stand for servers that exist: some don't look at If-Match, some give
// no tags when a file is put, some mark new tags as weak.
// ============================================================================

#include <QCryptographicHash>
#include <QDateTime>
#include <QHash>
#include <QHostAddress>
#include <QMap>
#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QXmlStreamReader>

#include <functional>

class TestDavServer : public QObject {
public:
    struct Request {
        int number = 0;       ///< From 1 on
        QByteArray method;
        QString path;         ///< Below the folder of the notebooks, no slash at the ends
        QMap<QByteArray, QByteArray> headers;
        QByteArray body;
    };
    enum class Fault {
        None,
        BreakBefore,   ///< Nothing is done, no answer
        BreakAfter,    ///< It is done, but no answer
        HalfAnswer,    ///< Breaks off in the middle
        ShortAnswer,   ///< Half of it, and says that this is all
        Busy,          ///< 503
        Never,         ///< No answer, and doesn't hang up either
        Late,          ///< After a while
    };
    struct File {
        bool folder = false;
        QByteArray data;
        QString tag;
        QDateTime modified;
        int puts = 0;
    };

    // Servers that exist
    bool looksAtConditions = true;
    bool acceptsRightTag = true;   ///< False: every If-Match is refused
    bool tagInPut = true;
    bool tags = true;              ///< In lists and answers
    bool weakTags = false;         ///< The first time a file is looked at
    bool otherTagInGet = false;    ///< Says it differently than in the list
    bool deepTags = false;         ///< As Nextcloud: folders change with their content
    bool digest = false;
    QByteArray password = "secret word";
    int redirectTo = 0;            ///< A port
    int lateMs = 30;

    std::function<Fault(const Request&)> fault;
    std::function<void(const Request&)> afterChange;

    QMap<QString, File> files;     ///< "" is the folder itself
    QList<Request> requests;

    explicit TestDavServer(bool withFolder = true)
    {
        if (withFolder) {
            files.insert(QString(), {true, {}, newTag(), QDateTime::currentDateTimeUtc(), 0});
        }
        QObject::connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = m_server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
                QObject::connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                    m_buffers.remove(socket);
                    socket->deleteLater();
                });
            }
        });
        m_server.listen(QHostAddress::LocalHost);
    }

    ~TestDavServer() override
    {
        const QList<QTcpSocket*> sockets = m_server.findChildren<QTcpSocket*>();
        for (QTcpSocket* socket : sockets) socket->disconnect(this);
    }

    int port() const { return m_server.serverPort(); }
    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1/some%20where/Notes").arg(port())); }

    void put(const QString& path, const QByteArray& data)
    {
        for (qsizetype slash = path.indexOf(QLatin1Char('/')); slash > 0; slash = path.indexOf(QLatin1Char('/'), slash + 1)) {
            if (!files.contains(path.left(slash))) {
                files.insert(path.left(slash), {true, {}, newTag(), QDateTime::currentDateTimeUtc(), 0});
            }
        }
        File& file = files[path];
        file.data = data;
        file.tag = newTag();
        file.modified = QDateTime::currentDateTimeUtc();
        ++file.puts;
    }
    void remove(const QString& path)
    {
        const QStringList names = files.keys();
        for (const QString& name : names) {
            if (name == path || name.startsWith(path + QLatin1Char('/'))) files.remove(name);
        }
    }
    /// The files of a notebook
    QMap<QString, QByteArray> under(const QString& folder) const
    {
        QMap<QString, QByteArray> found;
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            if (!it->folder && it.key().startsWith(folder + QLatin1Char('/'))) found.insert(it.key().mid(folder.size() + 1), it->data);
        }
        return found;
    }

private:
    static constexpr const char* kRoot = "/some where/Notes";

    QString newTag() { return QStringLiteral("t%1").arg(++m_tags); }

    QString tagOf(const QString& path) const
    {
        const File& file = files[path];
        if (!file.folder || !deepTags) return file.tag;
        QCryptographicHash hash(QCryptographicHash::Sha1);
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            if (path.isEmpty() || it.key().startsWith(path + QLatin1Char('/'))) hash.addData((it.key() + it->tag).toUtf8());
        }
        return QString::fromLatin1(hash.result().toHex());
    }

    void read(QTcpSocket* socket)
    {
        QByteArray& buffer = m_buffers[socket];
        buffer += socket->readAll();
        for (;;) {
            const qsizetype end = buffer.indexOf("\r\n\r\n");
            if (end < 0) return;
            const QList<QByteArray> lines = buffer.left(end).split('\n');
            Request request;
            for (const QByteArray& line : lines.mid(1)) {
                const qsizetype colon = line.indexOf(':');
                request.headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
            }
            const qsizetype length = request.headers.value("content-length").toLongLong();
            if (buffer.size() < end + 4 + length) return;
            request.body = buffer.mid(end + 4, length);
            buffer.remove(0, end + 4 + length);
            const QList<QByteArray> first = lines.first().trimmed().split(' ');
            request.method = first.value(0);
            request.path = pathOf(first.value(1));
            request.number = int(requests.size()) + 1;
            requests.append(request);
            const Fault what = fault ? fault(request) : Fault::None;
            if (what == Fault::Late) {
                QTimer::singleShot(lateMs, socket, [=, this] { answer(socket, request, Fault::None); });
            } else {
                answer(socket, request, what);
            }
            if (!m_buffers.contains(socket)) return;  // hung up
        }
    }

    QString pathOf(const QByteArray& encoded) const
    {
        QString path = QUrl::fromEncoded(encoded).path(QUrl::FullyDecoded);
        while (path.endsWith(QLatin1Char('/'))) path.chop(1);
        return path.startsWith(QLatin1String(kRoot)) ? path.mid(int(qstrlen(kRoot)) + 1) : QStringLiteral("outside") + path;
    }

    struct Answer {
        int status = 200;
        QByteArray body;
        QList<QPair<QByteArray, QByteArray>> headers;
    };

    void answer(QTcpSocket* socket, const Request& request, Fault what)
    {
        if (what == Fault::Never) return;
        if (what == Fault::BreakBefore) {
            hangUp(socket);
            return;
        }
        Answer a;
        if (what == Fault::Busy) {
            a.status = 503;
        } else {
            a = handle(request);
        }
        if (what == Fault::BreakAfter) {
            hangUp(socket);
            return;
        }
        QByteArray body = a.body;
        if (what == Fault::ShortAnswer) body = body.left(body.size() / 2);
        QByteArray data = "HTTP/1.1 " + QByteArray::number(a.status) + " x\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n";
        for (const auto& [name, value] : a.headers) data += name + ": " + value + "\r\n";
        data += "\r\n" + body;
        if (what == Fault::HalfAnswer) data = data.left(data.size() - qMax<qsizetype>(body.size() / 2, 5));
        socket->write(data);
        if (what == Fault::HalfAnswer) {
            socket->flush();
            hangUp(socket);
        }
    }
    void hangUp(QTcpSocket* socket)
    {
        m_buffers.remove(socket);
        socket->disconnectFromHost();
    }

    bool allowed(const Request& r, Answer& a) const
    {
        const auto tagFits = [&](const QByteArray& wanted) {
            return acceptsRightTag && files.contains(r.path) && wanted == '"' + files[r.path].tag.toUtf8() + '"';
        };
        if (looksAtConditions && ((r.headers.contains("if-match") && !tagFits(r.headers["if-match"]))
                                  || (r.headers.value("if-none-match") == "*" && files.contains(r.path)))) {
            a.status = 412;
            return false;
        }
        return true;
    }

    Answer handle(const Request& r)
    {
        Answer a;
        if (digest) {
            if (!r.headers.value("authorization").startsWith("Digest ") || !digestFits(r)) {
                a.status = 401;
                a.headers.append(QPair<QByteArray, QByteArray>{"WWW-Authenticate", "Digest realm=\"x\", nonce=\"abc\", qop=\"auth\", algorithm=MD5"});
                return a;
            }
        } else if (r.headers.value("authorization") != "Basic " + ("ann:" + password).toBase64()) {
            a.status = 401;
            a.headers.append(QPair<QByteArray, QByteArray>{"WWW-Authenticate", "Basic realm=\"x\""});
            return a;
        }
        if (redirectTo) {
            a.status = 301;
            a.headers.append(QPair<QByteArray, QByteArray>{"Location", "http://127.0.0.1:" + QByteArray::number(redirectTo) + "/elsewhere/"});
            return a;
        }
        const QString parent = r.path.contains(QLatin1Char('/')) ? r.path.section(QLatin1Char('/'), 0, -2) : QString();
        const bool exists = files.contains(r.path);
        if (r.method == "PROPFIND") {
            if (!exists) {
                a.status = 404;
                return a;
            }
            a.status = 207;
            a.body = "<?xml version=\"1.0\"?><D:multistatus xmlns:D=\"DAV:\" xmlns:oc=\"http://owncloud.org/ns\">" + describe(r.path);
            for (auto it = files.cbegin(); r.headers.value("depth") == "1" && it != files.cend(); ++it) {
                const bool inside = !it.key().isEmpty() && (r.path.isEmpty() || it.key().startsWith(r.path + QLatin1Char('/')));
                if (inside && !it.key().mid(r.path.isEmpty() ? 0 : r.path.size() + 1).contains(QLatin1Char('/'))) a.body += describe(it.key());
            }
            a.body += "</D:multistatus>";
        } else if (r.method == "GET") {
            if (!exists || files[r.path].folder) {
                a.status = 404;
                return a;
            }
            a.body = files[r.path].data;
            if (tags) a.headers.append(QPair<QByteArray, QByteArray>{"ETag", QByteArray(otherTagInGet ? "\"get-" : "\"") + files[r.path].tag.toUtf8() + '"'});
        } else if (r.method == "PUT") {
            if (!files.contains(parent)) {
                a.status = 409;
            } else if (allowed(r, a)) {
                put(r.path, r.body);
                a.status = exists ? 204 : 201;
                if (tags && tagInPut) a.headers.append(QPair<QByteArray, QByteArray>{"ETag", '"' + files[r.path].tag.toUtf8() + '"'});
                if (afterChange) afterChange(r);
            }
        } else if (r.method == "MKCOL") {
            a.status = exists ? 405 : files.contains(parent) || r.path.isEmpty() ? 201 : 409;
            if (a.status == 201) files.insert(r.path, {true, {}, newTag(), QDateTime::currentDateTimeUtc(), 0});
        } else if (r.method == "DELETE") {
            if (!exists) {
                a.status = 404;
            } else if (allowed(r, a)) {
                remove(r.path);
                a.status = 204;
                if (afterChange) afterChange(r);
            }
        } else if (r.method == "MOVE") {
            const QString to = pathOf(r.headers.value("destination"));
            if (!exists || files.contains(to)) {
                a.status = exists ? 412 : 404;
                return a;
            }
            QMap<QString, File> moved;
            for (auto it = files.cbegin(); it != files.cend(); ++it) {
                const bool inside = it.key() == r.path || it.key().startsWith(r.path + QLatin1Char('/'));
                moved.insert(inside ? to + it.key().mid(r.path.size()) : it.key(), it.value());
            }
            files = moved;
            a.status = 201;
        } else {
            a.status = 405;
        }
        return a;
    }

    bool digestFits(const Request& r) const
    {
        const auto value = [&r](const char* name) {
            const QByteArray h = r.headers["authorization"];
            qsizetype at = h.indexOf(QByteArray(name) + '=');
            if (at < 0) return QByteArray();
            at += qsizetype(qstrlen(name)) + 1;
            const bool quoted = h.at(at) == '"';
            const qsizetype end = h.indexOf(quoted ? '"' : ',', at + 1);
            return quoted ? h.mid(at + 1, end - at - 1) : h.mid(at, end < 0 ? -1 : end - at).trimmed();
        };
        const auto md5 = [](const QByteArray& data) { return QCryptographicHash::hash(data, QCryptographicHash::Md5).toHex(); };
        const QByteArray one = md5("ann:x:" + password), two = md5(r.method + ':' + value("uri"));
        return value("response") == md5(one + ":abc:" + value("nc") + ':' + value("cnonce") + ":auth:" + two);
    }

    QByteArray describe(const QString& path)
    {
        File& file = files[path];
        QByteArray href = QUrl::toPercentEncoding(QLatin1String(kRoot) + (path.isEmpty() ? QString() : QLatin1Char('/') + path), "/");
        if (file.folder) href += '/';
        const bool weak = weakTags && !file.folder && !m_looked.contains(file.tag);
        m_looked.insert(file.tag, true);
        return "<D:response><D:href>" + href + "</D:href><D:propstat><D:prop>"
            + (tags ? QByteArray("<D:getetag>") + (weak ? "W/" : "") + "&quot;" + tagOf(path).toUtf8() + "&quot;</D:getetag>" : QByteArray())
            + (file.folder ? QByteArray("<D:resourcetype><D:collection/></D:resourcetype>")
                           : "<D:resourcetype/><D:getcontentlength>" + QByteArray::number(file.data.size()) + "</D:getcontentlength>")
            + "<D:getlastmodified>" + file.modified.toString(Qt::RFC2822Date).toUtf8() + "</D:getlastmodified>"
            + (deepTags ? QByteArray("<oc:id>1</oc:id>") : QByteArray())
            + "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat>"
              "<D:propstat><D:prop><D:quota/></D:prop><D:status>HTTP/1.1 404 Not Found</D:status></D:propstat></D:response>";
    }

    QTcpServer m_server;
    QHash<QTcpSocket*, QByteArray> m_buffers;
    QHash<QString, bool> m_looked;
    int m_tags = 0;
};
