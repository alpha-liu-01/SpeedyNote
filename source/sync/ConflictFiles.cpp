// ============================================================================
// ConflictFiles - Implementation
// ============================================================================

#include "ConflictFiles.h"

#include "../core/BundleSave.h"

#include <QRegularExpression>

namespace {

/// Of one more version. Empty if it isn't one.
QString shorter(const QString& folder, const QString& name)
{
    // Whatever the file is, also if it's one that this version doesn't know
    static const QRegularExpression named[] = {
        QRegularExpression(QStringLiteral(R"(^(.+)\.sync-conflict-\d{8}-\d{6}(?:-[A-Z0-9]+)?(\.[^/]*)?$)")),
        QRegularExpression(QStringLiteral(R"(^(.+?)[ _]\([^()]*conflicted copy[^()]*\)(\.[^/]*)?$)"),
                           QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(QStringLiteral(R"(^(.+?)_conflict-[^/.]*\d{8}-\d{6}(\.[^/]*)?$)")),
    };
    for (const QRegularExpression& expression : named) {
        if (const QRegularExpressionMatch match = expression.match(name); match.hasMatch()) {
            return match.captured(1) + match.captured(2);
        }
    }

    // The notebook's own names, and something after them
    static const QString kUuid = QStringLiteral("[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}");
    static const QString kMore = QStringLiteral(R"([ _(\-.][^/]*)");
    static const QRegularExpression page(QStringLiteral(R"(^(%1(?:\.ocr)?)%2(\.json)$)").arg(kUuid, kMore));
    static const QRegularExpression tile(QStringLiteral(R"(^(-?\d+,-?\d+(?:\.ocr)?)%1(\.json)$)").arg(kMore));
    static const QRegularExpression note(QStringLiteral(R"(^(%1)%2(\.md)$)").arg(kUuid, kMore));
    static const QRegularExpression main(QStringLiteral(R"(^(notebook)%1(\.json)$)").arg(kMore));
    const QRegularExpression* expression = folder == QLatin1String("pages/") ? &page
        : folder == QLatin1String("tiles/") ? &tile
        : folder == QLatin1String("assets/notes/") ? &note
        : folder.isEmpty() ? &main : nullptr;
    if (!expression || name.endsWith(QLatin1String(".ocr.json")) || name.contains(QLatin1String(".unreadable-"))) {
        return {};
    }
    const QRegularExpressionMatch match = expression->match(name);
    return match.hasMatch() ? match.captured(1) + match.captured(2) : QString();
}

} // namespace

QString ConflictFiles::originalOf(const QString& file)
{
    const qsizetype slash = file.lastIndexOf(QLatin1Char('/')) + 1;
    const QString folder = file.left(slash);
    QString name = file.mid(slash);
    QString original;
    // There may be another version of another version
    for (QString next = shorter(folder, name); !next.isEmpty() && next != name; next = shorter(folder, name)) {
        name = next;
        original = folder + name;
    }
    return original;
}

bool ConflictFiles::isLeftover(const QString& file)
{
    const QString name = file.mid(file.lastIndexOf(QLatin1Char('/')) + 1);
    return file.startsWith(QLatin1String(BundleSave::kFolder) + QLatin1Char('/'))
        || file.startsWith(QLatin1String(".unsaved/")) || file == QLatin1String(".snb_marker")
        || name.startsWith(QLatin1String(".syncthing.")) || name.startsWith(QLatin1String("~syncthing~"))
        || name.startsWith(QLatin1String(".nextcloudsync")) || name.startsWith(QLatin1String("._sync_"))
        || name.startsWith(QLatin1String(".~")) || name == QLatin1String(".DS_Store") || name == QLatin1String("desktop.ini");
}
