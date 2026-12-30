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
bool send(const QString&) { return false; }
void listen(QObject*, std::function<void(const QString&)>) {}
void leave() {}
} // namespace OneInstance

#else

#include <QDebug>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QSharedMemory>
#include <QTimer>

#include <memory>

namespace {

const QString kName = QStringLiteral("SpeedyNote_SingleInstance");
std::unique_ptr<QSharedMemory> s_memory;

bool take()
{
    s_memory = std::make_unique<QSharedMemory>(kName);
    return s_memory->create(1);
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
        QLocalSocket other;
        other.connectToServer(kName);
        if (other.waitForConnected(500)) {
            return true;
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

bool send(const QString& path)
{
    QLocalSocket other;
    other.connectToServer(kName);
    if (!other.waitForConnected(3000)) {
        return false;
    }
    other.write(path.toUtf8() + '\n' + qgetenv("XDG_ACTIVATION_TOKEN"));
    other.waitForBytesWritten(3000);
    other.disconnectFromServer();
    return true;
}

void listen(QObject* window, std::function<void(const QString&)> open)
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
            // A file or nothing, and what lets this window come to the front (Wayland)
            const QString all = QString::fromUtf8(other->readAll());
            const QString file = all.section(QLatin1Char('\n'), 0, 0);
            if (const QByteArray token = all.section(QLatin1Char('\n'), 1, 1).toUtf8(); !token.isEmpty()) {
                qputenv("XDG_ACTIVATION_TOKEN", token);
            }
            // Later: opening may ask something, and the other one waits
            QTimer::singleShot(0, window, [open, file] { open(file); });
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
