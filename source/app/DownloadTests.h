#pragma once

// ============================================================================
// DownloadTests - one file, from servers that misbehave
// ============================================================================
// Run with: speedynote --test-download (debug-output builds)
//
// They are on this device. Each says in its own way that something is wrong: breaks off,
// gives another file, knows nothing of parts, or never answers.
//
// SN_TEST_REAL=1: also fetches the files for further languages from where the app gets them,
// and the 900 MB of the large model, from each place by itself. After an upload, or after a
// change in ReaderFiles.cpp.
// ============================================================================

#include "../ocr/ReaderFiles.h"
#include "Download.h"
#include "SettingsTests.h"

#include <QCryptographicHash>
#include <QFile>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

class DownloadTests : private AppTests
{
public:
    static bool runAllTests()
    {
        return run({
            {"a file", plain},
            {"a server that breaks off", breaks},
            {"stopped, and on again", resumes},
            {"the wrong file", wrong},
            {"nobody answers", nobody},
            {"the real places", real},
        });
    }

    /// Also for the tests of the UI
    struct Server : QTcpServer {
        QByteArray content;
        int status = 200;
        bool knowsParts = true;
        bool callsThemParts = true;  ///< ModelScope doesn't
        qint64 breaksAfter = -1;     ///< Bytes of each answer
        bool isSlow = false;
        int asked = 0;
        QList<qint64> from;          ///< Where each answer began

        explicit Server(const QByteArray& what) : content(what)
        {
            listen(QHostAddress::LocalHost);
            connect(this, &QTcpServer::newConnection, this, [this] {
                QTcpSocket* const socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { answer(socket); });
            });
        }
        QString place() const { return QStringLiteral("http://127.0.0.1:%1/file").arg(serverPort()); }
        void answer(QTcpSocket* socket)
        {
            const QByteArray request = socket->readAll();
            ++asked;
            const qsizetype at = request.toLower().indexOf("range: bytes=");
            const qint64 begin = at >= 0 && knowsParts ? request.mid(at + 13).split('-').first().toLongLong() : 0;
            from.append(begin);
            const QByteArray rest = status == 200 ? content.mid(begin) : QByteArray("not here");
            socket->write("HTTP/1.1 " + QByteArray::number(status != 200 ? status : begin > 0 && callsThemParts ? 206 : 200) + " x\r\nConnection: close\r\nContent-Length: "
                          + QByteArray::number(rest.size()) + "\r\n"
                          + (begin > 0 ? "Content-Range: bytes " + QByteArray::number(begin) + '-' + QByteArray::number(content.size() - 1) + '/' + QByteArray::number(content.size()) + "\r\n" : QByteArray())
                          + "\r\n");
            if (isSlow) {
                socket->write(rest.left(100000));
                return;  // and then nothing
            }
            socket->write(breaksAfter >= 0 ? rest.left(breaksAfter) : rest);
            socket->disconnectFromHost();
        }
    };

private:
    static QByteArray some(int size)
    {
        QByteArray data(size, Qt::Uninitialized);
        for (int i = 0; i < size; ++i) {
            data[i] = char((unsigned(i) * 7919u) >> 5);
        }
        return data;
    }

    struct Try {
        QTemporaryDir dir;
        Download download;
        Download::Trouble trouble = Download::Trouble::None;
        int ends = 0;
        qint64 bytes = 0;
        QString path = dir.filePath(QStringLiteral("sub/file.bin"));
        Try()
        {
            QObject::connect(&download, &Download::ended, &download, [this](Download::Trouble t) { trouble = t; ++ends; });
            QObject::connect(&download, &Download::moved, &download, [this](qint64 b) { bytes = b; });
        }
        void start(const QStringList& places, const QByteArray& content)
        {
            ends = 0;
            download.start({places, path, content.size(), QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex()});
        }
        bool ended(int ms = 20000) { return QTest::qWaitFor([this] { return ends == 1; }, ms) && !download.isRunning(); }
        QByteArray file() const
        {
            QFile in(path);
            return in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray();
        }
        bool hasPart() const { return QFile::exists(Download::partOf(path)); }
    };

    static void plain()
    {
        const QByteArray content = some(3000000);
        Server server(content);
        Try one;
        one.start({server.place()}, content);
        check(one.ended() && one.trouble == Download::Trouble::None && one.file() == content && !one.hasPart(), "there");
        check(server.asked == 1 && one.bytes > 0, "asked once");
        one.start({server.place()}, content);
        check(one.ended() && one.file() == content, "once more, over the old one");
    }

    static void breaks()
    {
        const QByteArray content = some(3000000);
        for (const bool parts : {true, false}) {
            Server server(content), other(content);
            server.breaksAfter = 1000000;
            server.knowsParts = parts;
            Try one;
            one.start(parts ? QStringList{server.place()} : QStringList{server.place(), other.place()}, content);
            check(one.ended() && one.trouble == Download::Trouble::None && one.file() == content, parts ? "in parts" : "the other place has it");
            check(parts ? server.from == QList<qint64>({0, 1000000, 2000000}) : other.from == QList<qint64>{1000000}, "nothing twice");
        }
        Server odd(content);
        odd.breaksAfter = 1000000;
        odd.callsThemParts = false;
        Try again;
        again.start({odd.place()}, content);
        check(again.ended() && again.file() == content && odd.from == QList<qint64>({0, 1000000, 2000000}), "parts that say they are all of it");
        // Gives only all of it, after a part came from elsewhere
        Server half(content), whole(content);
        half.breaksAfter = 500000;
        whole.knowsParts = false;
        Try one;
        one.start({half.place(), whole.place()}, content);
        check(one.ended() && one.file() == content, "from the beginning, if there is no other way");
    }

    static void resumes()
    {
        const QByteArray content = some(3000000);
        Server server(content);
        server.isSlow = true;
        Try one;
        one.start({server.place()}, content);
        check(QTest::qWaitFor([&] { return QFileInfo(Download::partOf(one.path)).size() > 0 || one.bytes > 0; }), "begun");
        QTest::qWait(100);
        QElapsedTimer time;
        time.start();
        one.download.stop();
        check(time.elapsed() < 1000 && !one.download.isRunning() && one.hasPart() && one.ends == 0, "stopped at once, without a word");
        server.isSlow = false;
        one.start({server.place()}, content);
        check(one.ended() && one.file() == content && server.from.size() == 2 && server.from.last() > 0, "it goes on where it was");
    }

    static void wrong()
    {
        const QByteArray content = some(400000);
        QByteArray changed = content;
        changed[200000] = char(changed[200000] + 1);
        Server bad(changed), good(content), page("<html>hello</html>");
        Try one;
        one.start({bad.place(), good.place()}, content);
        check(one.ended() && one.trouble == Download::Trouble::None && one.file() == content, "the other place has the right one");
        one.start({bad.place()}, content);
        check(one.ended() && one.trouble == Download::Trouble::WrongFile && one.file() == content && !one.hasPart(), "what is there stays");
        Try two;
        two.start({page.place()}, content);
        check(two.ended() && two.trouble == Download::Trouble::Network && two.file().isEmpty(), "a page that asks for a password or so");
        // The beginning of another file is there
        QDir().mkpath(QFileInfo(two.path).absolutePath());
        QFile part(Download::partOf(two.path));
        check(part.open(QIODevice::WriteOnly) && part.write(changed.left(300000)) == 300000, "written");
        part.close();
        two.start({good.place()}, content);
        check(two.ended() && two.file() == content, "a bad beginning is thrown away");
    }

    static void nobody()
    {
        const QByteArray content = some(1000);
        Server missing(content);
        missing.status = 404;
        QString closed;
        {
            const Server gone(content);
            closed = gone.place();
        }
        Try one;
        one.start({missing.place(), closed}, content);
        // (macOS says nothing of a connection that was refused, so there it takes as long as no answer)
        check(one.ended(60000) && one.trouble == Download::Trouble::Network && one.file().isEmpty(), "told");
        check(missing.asked == 2, qPrintable(QStringLiteral("after a second try: %1, trouble %2, ended %3").arg(missing.asked).arg(int(one.trouble)).arg(one.ends)));
        one.path = one.dir.path();  // a folder
        one.start({missing.place()}, content);
        check(one.ended() && one.trouble != Download::Trouble::None, "a place that can't be written to");
    }

    static void real()
    {
        if (!qEnvironmentVariableIsSet("SN_TEST_REAL")) {
            return;
        }
        for (const ReaderFiles::File& file : ReaderFiles::all() + ReaderFiles::large()) {
            for (const QString& place : ReaderFiles::places(file.name)) {
                Try one;
                one.download.start({{place}, one.path, file.size, file.sha256});
                const bool came = one.ended(file.isLarge ? 1800000 : 120000) && one.trouble == Download::Trouble::None && QFileInfo(one.path).size() == file.size;
                check(came, qPrintable(place));
            }
        }
    }
};
