// ============================================================================
// BundleAssets - Implementation
// ============================================================================

#include "BundleAssets.h"

#include <QDir>
#include <QJsonArray>

namespace {

const QLatin1String kFolder("assets/");

void add(QStringList& files, const QString& file)
{
    if (!file.isEmpty() && !files.contains(file)) {
        files.append(file);
    }
}

} // namespace

bool BundleAssets::isInside(const QString& file)
{
    return file.startsWith(kFolder) && file.size() > kFolder.size()
        && !file.contains(QLatin1Char('\\')) && !file.contains(QChar(0))
        && QDir::cleanPath(file) == file;
}

QString BundleAssets::image(const QString& imagePath)
{
    const QString file = QStringLiteral("assets/images/") + imagePath;
    return imagePath.isEmpty() || !isInside(file) ? QString() : file;
}

QString BundleAssets::note(const QString& noteId)
{
    const QString file = QStringLiteral("assets/notes/") + noteId + QStringLiteral(".md");
    return noteId.isEmpty() || !isInside(file) ? QString() : file;
}

QStringList BundleAssets::listed(const QJsonObject& json)
{
    QStringList files;
    const QJsonArray assets = json.value(QLatin1String("assets")).toArray();
    for (const auto& file : assets) {
        if (isInside(file.toString())) {
            add(files, file.toString());
        }
    }
    return files;
}

QStringList BundleAssets::of(const QJsonObject& container)
{
    QStringList files = listed(container);
    const QJsonArray objects = container.value(QLatin1String("objects")).toArray();
    for (const auto& value : objects) {
        const QJsonObject object = value.toObject();
        const QStringList own = listed(object);
        for (const QString& file : own) {
            add(files, file);
        }
        const QString type = object.value(QLatin1String("type")).toString();
        if (type == QLatin1String("image")) {
            add(files, image(object.value(QLatin1String("imagePath")).toString()));
        } else if (type == QLatin1String("link")) {
            const QJsonArray slotList = object.value(QLatin1String("slots")).toArray();
            for (const auto& slotValue : slotList) {
                const QJsonObject slot = slotValue.toObject();
                if (slot.value(QLatin1String("type")).toString() == QLatin1String("markdown")) {
                    add(files, note(slot.value(QLatin1String("noteId")).toString()));
                }
            }
        }
    }
    return files;
}
