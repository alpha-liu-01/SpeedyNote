#include "CliHandler.h"
#include "CliPlaces.h"
#include "CliSignal.h"

#include "../core/Document.h"
#include "../core/Page.h"
#include "../ocr/NotebookText.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <memory>

/**
 * @file CliText.cpp
 * @brief The "text" command.
 */

namespace Cli {

int handleText(const QCommandLineParser& parser)
{
    QTextStream err(stderr);
    const auto fail = [&err](const QString& text, int code) {
        err << QCoreApplication::translate("CLI", "Error: ") << text << "\n";
        return code;
    };
    if (parser.positionalArguments().size() != 1) {
        return fail(QCoreApplication::translate("CLI", "One notebook is needed. Use 'speedynote text --help' for usage."),
                    ExitCode::InvalidArgs);
    }
    QString problem;
    const std::unique_ptr<Document> document = Document::loadBundle(placeOf(parser.positionalArguments().constFirst()), &problem);
    if (!document) {
        return fail(problem, ExitCode::IoError);
    }
    int page = -1;
    if (parser.isSet(QStringLiteral("page"))) {
        bool isNumber = false;
        page = parser.value(QStringLiteral("page")).toInt(&isNumber) - 1;
        if (!isNumber || document->isEdgeless() || page < 0 || page >= document->pageCount()) {
            return fail(QCoreApplication::translate("CLI", "There is no such page."), ExitCode::InvalidArgs);
        }
    }

    InkReader reader;
    bool canRead = false;
    if (!parser.isSet(QStringLiteral("known"))) {
        QObject::connect(&reader, &InkReader::engineReady, &reader, [&](bool available) { canRead = available; });
        reader.setEngine(OcrEngine::createBest());
        reader.setLanguage(document->resolveOcrLanguage());
    }

    const bool json = parser.isSet(QStringLiteral("json"));
    QTextStream out(stdout);
    QJsonArray pages;
    bool isFirst = true;
    const NotebookText::Result result = NotebookText::of(*document, canRead ? &reader : nullptr, page, [&](const NotebookText::Part& part) {
        if (!part.lines.isEmpty() && json) {
            QJsonArray lines;
            for (const InkLine& line : part.lines) {
                lines.append(QJsonObject{{QStringLiteral("text"), line.text()},
                                         {QStringLiteral("x"), line.at.x()}, {QStringLiteral("y"), line.at.y()}});
            }
            QJsonObject own{{QStringLiteral("lines"), lines}};
            if (part.page >= 0) {
                own[QStringLiteral("page")] = part.page + 1;
            }
            pages.append(own);
        } else if (!part.lines.isEmpty()) {
            out << (isFirst ? "" : "\n");  // an empty line between two pages
            isFirst = false;
            for (const InkLine& line : part.lines) {
                out << line.text() << "\n";
            }
            out.flush();
        }
        return !wasCancelled();
    });
    if (json) {
        out << QJsonDocument(pages).toJson();
    }
    if (!result.isComplete) {
        return ExitCode::Cancelled;
    }
    if (result.notRead > 0) {
        err << (result.failure.isEmpty()
                    ? QCoreApplication::translate("CLI", "Some of the handwriting has not been read yet.")
                    : QCoreApplication::translate("CLI", "Some of the handwriting could not be read: %1").arg(result.failure))
            << "\n";
        return ExitCode::PartialFailure;
    }
    return ExitCode::Success;
}

} // namespace Cli
