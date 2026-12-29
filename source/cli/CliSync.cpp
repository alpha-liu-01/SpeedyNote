#include "CliHandler.h"
#include "CliPlaces.h"
#include "CliSignal.h"

#include "../batch/BundleDiscovery.h"
#include "../core/NotebookLibrary.h"
#include "../library/NotesFolders.h"
#include "../sync/FolderMerge.h"
#include "../sync/LocalMerge.h"
#include "../sync/ServerSync.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxyFactory>
#include <QTextStream>

/**
 * @file CliSync.cpp
 * @brief The "sync" command.
 */

namespace Cli {

namespace {

constexpr const char* kPasswordVariable = "SPEEDYNOTE_SYNC_PASSWORD";

QString tr(const char* text)
{
    return QCoreApplication::translate("CLI", text);
}

const char* nameOf(SyncResult::State state)
{
    switch (state) {
    case SyncResult::State::Nothing: return "unchanged";
    case SyncResult::State::Done: return "synced";
    case SyncResult::State::InUse: return "open";
    case SyncResult::State::Skipped: return "skipped";
    case SyncResult::State::DeletedHere: return "deleted here";
    case SyncResult::State::DeletedThere: return "deleted on the server";
    case SyncResult::State::Failed: return "failed";
    }
    return "";
}

QJsonObject toJson(const SyncResult& result)
{
    QJsonObject json{{QStringLiteral("path"), result.path}, {QStringLiteral("result"), QLatin1String(nameOf(result.state))}};
    const auto number = [&json](const char* name, int value) {
        if (value > 0) {
            json[QLatin1String(name)] = value;
        }
    };
    number("conflict_files", result.conflictFiles);
    number("from_history", result.fromHistory);
    number("merged", result.report.merged);
    number("twice", result.report.conflictCopies);
    number("joined_notes", result.report.joinedNotes);
    number("kept_pages", result.report.keptPages);
    number("maybe_back", result.report.maybeBack);
    number("fetched", result.fetched);
    number("sent", result.sent);
    number("deleted_on_server", result.deletedThere);
    if (result.report.orderChosen) {
        json[QStringLiteral("order_chosen")] = true;
    }
    if (!result.report.damaged.isEmpty()) {
        json[QStringLiteral("damaged")] = QJsonArray::fromStringList(result.report.damaged);
    }
    if (!result.left.isEmpty()) {
        json[QStringLiteral("unreadable_conflict_files")] = QJsonArray::fromStringList(result.left);
    }
    if (!result.movedFrom.isEmpty()) {
        json[QStringLiteral("moved_from")] = result.movedFrom;
    }
    if (!result.message.isEmpty()) {
        json[QStringLiteral("message")] = result.message;
    }
    return json;
}

/// What the user should look at
QStringList remarks(const SyncResult& result)
{
    QStringList lines;
    const Merge::Report& report = result.report;
    if (report.conflictCopies > 0) {
        lines << tr("Objects that were changed on both sides, and are there twice now: %1").arg(report.conflictCopies);
    }
    if (report.joinedNotes > 0) {
        lines << tr("Text notes that were changed on both sides, and have both texts now: %1").arg(report.joinedNotes);
    }
    if (report.keptPages > 0) {
        lines << tr("Pages that were deleted on one side and changed on the other, and stay: %1").arg(report.keptPages);
    }
    if (report.orderChosen) {
        lines << tr("Pages were moved on both sides: one order was taken");
    }
    if (report.maybeBack > 0) {
        lines << tr("After a long time without sync, things may be back that had been deleted: %1").arg(report.maybeBack);
    }
    QStringList damaged = report.damaged;
    damaged.removeIf([&result](const QString& file) { return result.left.contains(file); });
    if (!damaged.isEmpty()) {
        lines << tr("Damaged, so the other version was taken: %1").arg(damaged.join(QStringLiteral(", ")));
    }
    if (!result.left.isEmpty()) {
        lines << tr("Conflict files that can't be used stay where they are: %1").arg(result.left.join(QStringLiteral(", ")));
    }
    return lines;
}

QString toText(const SyncResult& result, bool dryRun)
{
    QStringList did;
    const auto count = [&did](int n, const QString& text) {
        if (n > 0) {
            did << text.arg(n);
        }
    };
    switch (result.state) {
    case SyncResult::State::Nothing: return tr("nothing to do");
    case SyncResult::State::InUse: return tr("open in SpeedyNote, next time");
    case SyncResult::State::Skipped: return tr("skipped: %1").arg(result.message);
    case SyncResult::State::Failed: return tr("failed: %1").arg(result.message);
    case SyncResult::State::DeletedHere:
        return tr("deleted here, still on the server. Delete it there as well, or use --bring-back");
    case SyncResult::State::DeletedThere:
        return tr("deleted on the server, still here. Delete it here as well, or use --bring-back");
    case SyncResult::State::Done: break;
    }
    if (!result.movedFrom.isEmpty()) {
        did << tr("was %1").arg(QFileInfo(result.movedFrom).fileName());
    }
    count(result.conflictFiles, tr("conflict files merged: %1"));
    count(result.fromHistory, tr("versions from the history merged: %1"));
    count(result.fetched, tr("files fetched: %1"));
    count(result.sent, dryRun ? tr("files to send: %1") : tr("files sent: %1"));
    count(result.deletedThere, dryRun ? tr("files to delete on the server: %1") : tr("files deleted on the server: %1"));
    if (!result.message.isEmpty()) {
        did.prepend(result.message);
    }
    return did.isEmpty() ? tr("done") : did.join(QStringLiteral(", "));
}

/// Never from the command line, where every program on the computer can read it.
QString readPassword(const QString& file, QByteArray& password)
{
    if (file.isEmpty()) {
        password = qgetenv(kPasswordVariable);
        return {};
    }
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly)) {
        return tr("Can't read the password from %1").arg(file);
    }
#ifndef Q_OS_WIN
    if (in.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther | QFileDevice::WriteGroup | QFileDevice::WriteOther)) {
        return tr("Others can read the password in %1. Change that with: chmod 600").arg(file);
    }
#endif
    password = in.readAll();
    while (password.endsWith('\n') || password.endsWith('\r')) {
        password.chop(1);
    }
    return password.isEmpty() ? tr("There is no password in %1").arg(file) : QString();
}

} // namespace

int handleSync(const QCommandLineParser& parser)
{
    QTextStream out(stdout);
    QTextStream err(stderr);
    const bool json = parser.isSet(QStringLiteral("json"));
    const bool verbose = parser.isSet(QStringLiteral("verbose"));
    const bool dryRun = parser.isSet(QStringLiteral("dry-run"));
    const auto fail = [&err](const QString& text, int code) {
        err << tr("Error: ") << text << "\n";
        return code;
    };

    QStringList inputs;
    const QStringList arguments = parser.positionalArguments();
    for (const QString& argument : arguments) {
        const QString path = placeOf(argument);
        if (!QFileInfo(path).isDir()) {
            return fail(tr("There is no folder %1").arg(argument), ExitCode::InvalidArgs);
        }
        inputs.append(path);
    }
    if (inputs.isEmpty()) {
        // The notes folder of the launcher. The first one, with a server: that is one folder.
        inputs = parser.value(QStringLiteral("server")).isEmpty() ? notesFolders() : QStringList{NotesFolders::main()};
        if (!inputs.isEmpty() && !QFileInfo(inputs.first()).isDir()) {
            if (dryRun || !QDir().mkpath(inputs.first())) {
                return fail(tr("There is no folder %1").arg(inputs.first()), ExitCode::InvalidArgs);
            }
        }
        if (inputs.isEmpty()) {
            return fail(tr("There is no folder %1").arg(NotesFolders::main()), ExitCode::InvalidArgs);
        }
        if (!json) {
            out << tr("Folder: %1").arg(inputs.join(QStringLiteral(", "))) << "\n";
            out.flush();
        }
    }

    int good = 0;
    int bad = 0;
    int failed = 0;
    int merged = 0;
    bool forLibrary = false;
    bool libraryChanged = false;
    QJsonArray list;
    QDir base(QFileInfo(inputs.first()).isDir() && !BatchOps::isValidBundle(inputs.first())
                  ? inputs.first() : QFileInfo(inputs.first()).path());
    const auto report = [&](const SyncResult& result) {
        result.isProblem() ? ++bad : ++good;
        failed += result.state == SyncResult::State::Failed;
        merged += result.state == SyncResult::State::Done;
        if (result.movedHere && !dryRun && !isAppRunning()) {
            NotebookLibrary::instance()->updateBundlePath(result.movedFrom, result.path);
            libraryChanged = true;
        }
        if (result.isNew && parser.isSet(QStringLiteral("add-to-library"))) {
            // The app writes its own list when it is running
            if (isAppRunning()) {
                forLibrary = true;
            } else {
                NotebookLibrary::instance()->addToRecent(result.path);
                libraryChanged = true;
            }
        }
        if (json) {
            if (verbose || result.state != SyncResult::State::Nothing) {
                list.append(toJson(result));
            }
            return;
        }
        if (!verbose && result.state == SyncResult::State::Nothing) {
            return;
        }
        QTextStream& to = result.state == SyncResult::State::Failed ? err : out;
        to << base.relativeFilePath(result.path) << ": " << toText(result, dryRun) << "\n";
        const QStringList lines = remarks(result);
        for (const QString& line : lines) {
            to << "    " << line << "\n";
        }
        to.flush();
    };
    const auto finish = [&](const QString& error, const QStringList& notes, int code) {
        if (json) {
            QJsonObject all{{QStringLiteral("notebooks"), list}};
            if (!notes.isEmpty()) {
                all[QStringLiteral("notes")] = QJsonArray::fromStringList(notes);
            }
            if (!error.isEmpty()) {
                all[QStringLiteral("error")] = error;
            }
            out << QJsonDocument(all).toJson();
            return code;
        }
        for (const QString& note : notes) {
            out << note << "\n";
        }
        out.flush();
        if (!error.isEmpty()) {
            err << tr("Error: ") << error << "\n";
        } else if (merged == 0 && bad == 0) {
            out << tr("Nothing to do.") << "\n";
        } else if (dryRun) {
            out << tr("Nothing was changed, as you asked.") << "\n";
        }
        return code;
    };
    const auto codeOf = [&] {
        return bad == 0 ? ExitCode::Success : good == 0 && failed == bad ? ExitCode::TotalFailure : ExitCode::PartialFailure;
    };

    const QString server = parser.value(QStringLiteral("server"));
    if (server.isEmpty()) {
        for (const char* option : {"user", "password-file", "bring-back", "add-to-library", "allow-http"}) {
            if (parser.isSet(QLatin1String(option))) {
                return fail(tr("--%1 only makes sense with --server.").arg(QLatin1String(option)), ExitCode::InvalidArgs);
            }
        }
        const QList<QStringList> twice = FolderMerge::run(inputs, {dryRun, parser.isSet(QStringLiteral("join"))}, [&](const SyncResult& result) {
            if (wasCancelled()) {
                return false;
            }
            report(result);
            return true;
        });
        if (wasCancelled()) {
            return finish(tr("Cancelled."), {}, ExitCode::Cancelled);
        }
        QStringList notes;
        for (const QStringList& paths : twice) {
            QStringList names;
            for (const QString& path : paths) {
                names << base.relativeFilePath(path);
            }
            notes << tr("The same notebook is there more than once: %1. Bring them together with --join, or leave it if it is a copy you made.")
                         .arg(names.join(QStringLiteral(", ")));
        }
        return finish(QString(), notes, codeOf());
    }

    if (parser.isSet(QStringLiteral("join"))) {
        return fail(tr("--join only works without --server."), ExitCode::InvalidArgs);
    }
    if (inputs.size() != 1) {
        return fail(tr("With a server, there can only be one folder."), ExitCode::InvalidArgs);
    }
    ServerSync::Options options;
    options.folder = inputs.first();
    if (BatchOps::isValidBundle(options.folder)) {
        options.only = QFileInfo(options.folder).fileName();
        options.folder = QFileInfo(options.folder).path();
    }
    options.login.folder = QUrl(server, QUrl::StrictMode);
    options.login.user = parser.value(QStringLiteral("user"));
    options.login.allowUnencrypted = parser.isSet(QStringLiteral("allow-http"));
    options.dryRun = dryRun;
    options.bringBack = parser.isSet(QStringLiteral("bring-back"));
    options.cancelled = getCancellationFlag();
    if (const QString problem = WebDav::problemOf(options.login); !problem.isEmpty()) {
        return fail(problem, ExitCode::InvalidArgs);
    }
    if (const QString problem = readPassword(parser.value(QStringLiteral("password-file")), options.login.password);
        !problem.isEmpty()) {
        return fail(problem, ExitCode::InvalidArgs);
    }
    if (!options.login.user.isEmpty() && options.login.password.isEmpty()) {
        return fail(tr("There is no password. Put it into the variable %1, or into a file that only you can read, "
                       "and name that with --password-file.").arg(QLatin1String(kPasswordVariable)),
                    ExitCode::InvalidArgs);
    }
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    ServerSync sync(options);
    const bool done = sync.run(report);
    if (libraryChanged) {
        NotebookLibrary::instance()->save();  // it would wait for an event loop
    }
    if (forLibrary) {
        err << tr("SpeedyNote is running, so new notebooks aren't in its list. Open them there once.") << "\n";
    }
    if (verbose && !json) {
        const WebDav& dav = sync.server();
        out << tr("Requests: %1, fetched: %2 KB, sent: %3 KB").arg(dav.requests())
                   .arg(dav.bytesReceived() / 1024).arg(dav.bytesSent() / 1024) << "\n";
    }
    if (done) {
        return finish(QString(), sync.notes(), codeOf());
    }
    return finish(sync.message(), sync.notes(),
                  sync.error() == WebDav::Error::Cancelled ? ExitCode::Cancelled : ExitCode::IoError);
}

} // namespace Cli
