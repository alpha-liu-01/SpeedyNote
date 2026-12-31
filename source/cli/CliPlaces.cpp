// ============================================================================
// CliPlaces - Implementation
// ============================================================================

#include "CliPlaces.h"

#include "../batch/BundleDiscovery.h"
#include "../library/NotesFolders.h"

#include <QDir>
#include <QFileInfo>

namespace Cli {

QStringList notesFolders()
{
    QStringList folders = NotesFolders::roots();
    folders.removeIf([](const QString& folder) { return !QFileInfo(folder).isDir(); });
    return folders;
}

QString placeOf(const QString& argument)
{
    const QString here = QDir::cleanPath(QDir::current().absoluteFilePath(argument));
    if (QFileInfo::exists(here) || QDir::isAbsolutePath(argument) || argument.isEmpty()) {
        return here;
    }
    const QStringList folders = notesFolders();
    for (const QString& folder : folders) {
        const QString path = QDir::cleanPath(folder + QLatin1Char('/') + argument);
        if (!NotesFolders::isInside(path, folder)) {
            continue;  // "../something" is about the current folder
        }
        // The notebook before a folder of the same name
        for (const QString& there : {path + QStringLiteral(".snb"), path}) {
            if (QFileInfo::exists(there)) {
                return there;
            }
        }
    }
    return here;
}

QStringList allNotebooks()
{
    QStringList notebooks;
    const QStringList folders = notesFolders();
    for (const QString& folder : folders) {
        const QStringList found = BatchOps::discoverBundles(folder, {true, false});
        for (const QString& notebook : found) {
            if (!(QLatin1Char('/') + QDir(folder).relativeFilePath(notebook)).contains(QLatin1String("/."))) {
                notebooks.append(notebook);
            }
        }
    }
    notebooks.removeDuplicates();
    return notebooks;
}

} // namespace Cli
