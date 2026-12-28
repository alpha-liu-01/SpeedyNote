#include "CliHandler.h"

#include "../core/NotebookFile.h"
#include "../core/NotebookHistory.h"
#include "../core/NotebookLock.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QTextStream>

#include <algorithm>

/**
 * @file CliHistory.cpp
 * @brief The "history" command.
 */

namespace Cli {

namespace {

QString toText(qint64 time)
{
    return QDateTime::fromMSecsSinceEpoch(time).toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
}

QString toText(NotebookHistory::Kind kind)
{
    switch (kind) {
    case NotebookHistory::Kind::Opened: return QStringLiteral("opened");
    case NotebookHistory::Kind::BeforeRestore: return QStringLiteral("before restore");
    case NotebookHistory::Kind::Elsewhere: return QStringLiteral("changed elsewhere");
    case NotebookHistory::Kind::BeforeMerge: return QStringLiteral("before merge");
    case NotebookHistory::Kind::OtherCopy: return QStringLiteral("other copy");
    case NotebookHistory::Kind::Saved: break;
    }
    return QStringLiteral("saved");
}

} // namespace

bool isAppRunning()
{
    QLocalSocket socket;
    socket.connectToServer(QStringLiteral("SpeedyNote_SingleInstance"));
    return socket.waitForConnected(500);
}

int handleHistory(const QCommandLineParser& parser)
{
    QTextStream out(stdout);
    QTextStream err(stderr);
    const auto fail = [&err](const QString& text, int code) {
        err << QCoreApplication::translate("CLI", "Error: ") << text << "\n";
        return code;
    };
    if (parser.positionalArguments().size() != 1) {
        return fail(QCoreApplication::translate("CLI", "One notebook is needed. Use 'speedynote history --help' for usage."),
                    ExitCode::InvalidArgs);
    }
    const QString path = QDir::cleanPath(QDir::current().absoluteFilePath(parser.positionalArguments().constFirst()));
    const NotebookFile::Contents contents = NotebookFile::read(path);
    if (!contents.ok()) {
        return fail(contents.error, ExitCode::IoError);
    }
    NotebookHistory history(contents.id(), path);

    QString page = parser.value(QStringLiteral("page"));
    if (parser.isSet(QStringLiteral("page"))) {
        const QJsonArray pages = contents.json.value(QLatin1String("pages")).toArray();
        bool isNumber = false;
        const int number = page.toInt(&isNumber);
        if (isNumber) {
            page = pages.at(number - 1).toObject().value(QLatin1String("id")).toString();
        }
        if (page.isEmpty() || contents.isEdgeless()) {
            return fail(QCoreApplication::translate("CLI", "There is no such page."), ExitCode::InvalidArgs);
        }
    }
    const QList<NotebookHistory::Point> points =
        page.isEmpty() ? history.points() : history.pointsOf(QStringLiteral("pages/") + page);

    if (const QString when = parser.value(QStringLiteral("restore")); parser.isSet(QStringLiteral("restore"))) {
        // Of several in one second the last one
        const auto point = std::find_if(points.crbegin(), points.crend(), [&](const NotebookHistory::Point& p) {
            return toText(p.time) == when || QString::number(p.time) == when;
        });
        if (point == points.crend()) {
            return fail(QCoreApplication::translate("CLI", "There is no version of that time."), ExitCode::InvalidArgs);
        }
        if (!contents.mayEdit) {
            return fail(QCoreApplication::translate("CLI", "A newer SpeedyNote is needed to change this notebook."),
                        ExitCode::IoError);
        }
        const NotebookLock::Held lock = NotebookLock::take(path, 5000);
        if (isAppRunning() || !lock) {
            return fail(QCoreApplication::translate("CLI", "SpeedyNote is running. Close it first."), ExitCode::IoError);
        }
        if (!(page.isEmpty() ? history.restore(point->time) : history.restorePage(point->time, page))) {
            return fail(QCoreApplication::translate("CLI", "This version could not be restored."), ExitCode::TotalFailure);
        }
        if (!parser.isSet(QStringLiteral("json"))) {
            out << QCoreApplication::translate("CLI", "Restored.") << "\n";
        }
        return ExitCode::Success;
    }

    if (parser.isSet(QStringLiteral("json"))) {
        QJsonArray list;
        for (const NotebookHistory::Point& point : points) {
            list.append(QJsonObject{{QStringLiteral("time"), toText(point.time)},
                                    {QStringLiteral("id"), QString::number(point.time)},
                                    {QStringLiteral("kind"), toText(point.kind)}});
        }
        out << QJsonDocument(list).toJson();
        return ExitCode::Success;
    }
    if (points.isEmpty()) {
        out << QCoreApplication::translate("CLI", "There are no earlier versions.") << "\n";
    }
    for (const NotebookHistory::Point& point : points) {
        out << toText(point.time);
        if (point.kind != NotebookHistory::Kind::Saved) {
            out << "  (" << toText(point.kind) << ")";
        }
        out << "\n";
    }
    return ExitCode::Success;
}

} // namespace Cli
