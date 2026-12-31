// ============================================================================
// OneInstance - Implementation
// ============================================================================

#include "OneInstance.h"

#include <QtGlobal>

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_HARMONY)

// Not on HarmonyOS in particular: its shared memory stays when the system ends the app, and
// from then on SpeedyNote would take itself for the second one, until the device restarts.
namespace OneInstance {
bool isRunning() { return false; }
bool send(const QStringList&) { return false; }
void listen(QObject*, std::function<void(const QStringList&)>) {}
void leave() {}
} // namespace OneInstance

#else

#include <QDateTime>
#include <QDebug>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QSharedMemory>
#include <QTimer>

#include <QThread>

#include <memory>

#ifndef Q_OS_WIN
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace {

const QString kName = QStringLiteral("SpeedyNote_SingleInstance");
std::unique_ptr<QSharedMemory> s_memory;

/// Of the one that runs, as it began. It can't be asked before its window is there.
struct Start {
    qint64 when = 0;  ///< ms since 1970
    qint64 process = 0;
};
constexpr qint64 kLongestStart = 15000;

bool take()
{
    s_memory = std::make_unique<QSharedMemory>(kName);
    if (!s_memory->create(sizeof(Start))) {
        return false;
    }
#ifndef Q_OS_WIN
    if (s_memory->lock()) {
        *static_cast<Start*>(s_memory->data()) = {QDateTime::currentMSecsSinceEpoch(), qint64(getpid())};
        s_memory->unlock();
    }
#endif
    return true;
}

#ifndef Q_OS_WIN
/// The other one has only just begun, so that nobody listens yet.
bool isStarting()
{
    QSharedMemory memory(kName);
    if (!memory.attach(QSharedMemory::ReadOnly) || memory.size() < int(sizeof(Start)) || !memory.lock()) {
        return false;
    }
    const Start start = *static_cast<const Start*>(memory.constData());
    memory.unlock();
    const qint64 age = QDateTime::currentMSecsSinceEpoch() - start.when;
    return age >= 0 && age < kLongestStart && !(kill(pid_t(start.process), 0) != 0 && errno == ESRCH);
}
#endif

bool connectTo(QLocalSocket& other, int ms)
{
    other.connectToServer(kName);
    return other.waitForConnected(ms);
}

} // namespace

namespace OneInstance {

bool isRunning()
{
    if (take()) {
        return false;
    }
#ifndef Q_OS_WIN
    // It stays there if SpeedyNote has crashed. Whoever runs, answers.
    if (s_memory->error() == QSharedMemory::AlreadyExists) {
        while (true) {
            QLocalSocket other;
            if (connectTo(other, 500)) {
                return true;
            }
            if (!isStarting()) {
                break;
            }
            QThread::msleep(100);
        }
        if (take()) {
            return false;  // it has ended meanwhile
        }
        s_memory = std::make_unique<QSharedMemory>(kName);
        if (s_memory->attach()) {
            s_memory->detach();  // the last one to do so removes it
        }
        if (take()) {
            return false;
        }
#ifdef Q_OS_MACOS
        qWarning() << "Shared memory of an earlier run can't be removed";
        return false;  // better twice than never
#else
        QProcess::execute(QStringLiteral("sh"),
                          {QStringLiteral("-c"), QStringLiteral("ipcs -m | grep $(whoami) | awk '/SpeedyNote/{print $2}' | xargs -r ipcrm -m")});
        if (take()) {
            return false;
        }
        qWarning() << "Shared memory of an earlier run can't be removed";
#endif
    }
#endif
    return true;
}

bool send(const QStringList& paths)
{
    QLocalSocket other;
    // On Windows it is known to run, but not that it listens already
    for (qint64 waited = 0; !connectTo(other, 500); waited += 100) {
        if (waited >= kLongestStart) {
            return false;
        }
        QThread::msleep(100);
    }
    // What came first in 1.x: a file or nothing, and what lets the window come to the front (Wayland)
    other.write(paths.value(0).toUtf8() + '\n' + qgetenv("XDG_ACTIVATION_TOKEN") + '\n'
                + paths.mid(1).join(QLatin1Char('\n')).toUtf8());
    other.waitForBytesWritten(3000);
    other.disconnectFromServer();
    return true;
}

void listen(QObject* window, std::function<void(const QStringList&)> open)
{
    auto* server = new QLocalServer(window);
    QLocalServer::removeServer(kName);  // left behind if SpeedyNote has crashed
    if (!server->listen(kName)) {
        qWarning() << "Failed to start single instance server:" << server->errorString();
        return;
    }
    QObject::connect(server, &QLocalServer::newConnection, window, [window, server, open] {
        QLocalSocket* other = server->nextPendingConnection();
        if (!other) {
            return;
        }
        other->setParent(window);
        QObject::connect(other, &QLocalSocket::readyRead, window, [window, open, other] {
            QStringList files = QString::fromUtf8(other->readAll()).split(QLatin1Char('\n'));
            const QByteArray token = files.size() > 1 ? files.takeAt(1).toUtf8() : QByteArray();
            if (!token.isEmpty()) {
                qputenv("XDG_ACTIVATION_TOKEN", token);
            }
            files.removeAll(QString());
            // Later: opening may ask something, and the other one waits
            QTimer::singleShot(0, window, [open, files] { open(files); });
            QTimer::singleShot(10, other, [other] { other->disconnectFromServer(); });
        });
        QObject::connect(other, &QLocalSocket::errorOccurred, other, [other] { other->disconnectFromServer(); });
        QObject::connect(other, &QLocalSocket::disconnected, other, &QObject::deleteLater);
        QTimer::singleShot(3000, other, [other] { other->disconnectFromServer(); });
    });
}

void leave() { s_memory.reset(); }

} // namespace OneInstance

#endif
