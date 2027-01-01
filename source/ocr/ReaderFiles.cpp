// ============================================================================
// ReaderFiles - Implementation
// ============================================================================

#include "ReaderFiles.h"

#include <QFileInfo>
#include <QLocale>
#include <QStandardPaths>
#include <QTimeZone>

#include <algorithm>

/// The international site. modelscope.cn is another one, with accounts and files of its own
#define SPEEDYNOTE_MODELSCOPE "https://www.modelscope.ai/models/alpha-liu-01/SpeedyNote/resolve/master/"

namespace {

QVector<ReaderFiles::File>& files()
{
    // PP-OCRv5 mobile by PaddlePaddle, Apache 2.0
    static QVector<ReaderFiles::File> list{
        {QStringLiteral("korean"), QStringLiteral("reader-korean-1.bin"), 6751128, "e5c5356b919087936b8721afcd9cf9681af984cf8400417729ec1d47c23136a3"},
        {QStringLiteral("cyrillic"), QStringLiteral("reader-cyrillic-1.bin"), 4021464, "95c569cbd46391bc5d15614bae09dab8eb6e0f460d9e6f6911d0e268180db925"},
        {QStringLiteral("greek"), QStringLiteral("reader-greek-1.bin"), 3899768, "f477211f076f4b5f2b114af5717093cacef79a8d5307f388599d59545d1721f0"}};
    return list;
}

/// GitHub is slow there, or can't be reached at all
bool isInChina()
{
    return QLocale::system().name().endsWith(QLatin1String("_CN")) || QTimeZone::systemTimeZoneId() == "Asia/Shanghai"
        || QTimeZone::systemTimeZoneId() == "China Standard Time";
}

} // namespace

const QVector<ReaderFiles::File>& ReaderFiles::all() { return files(); }

void ReaderFiles::replace(const QVector<File>& other) { files() = other; }

const ReaderFiles::File* ReaderFiles::find(const QString& id)
{
    const auto found = std::find_if(all().cbegin(), all().cend(), [&id](const File& file) { return file.id == id; });
    return found == all().cend() ? nullptr : &*found;
}

QString ReaderFiles::folder()
{
    const QString other = qEnvironmentVariable("SPEEDYNOTE_MODEL_FOLDER");  // for tests
    return !other.isEmpty() ? other : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/models");
}

QString ReaderFiles::path(const File& file) { return folder() + QLatin1Char('/') + file.name; }

bool ReaderFiles::isThere(const File& file) { return QFileInfo(path(file)).size() == file.size; }

QStringList ReaderFiles::usable(const QStringList& ids)
{
    QStringList list;
    if (!ids.isEmpty()) {  // nearly always
        for (const File& file : all()) {
            if (ids.contains(file.id) && isThere(file)) {
                list.append(file.id);
            }
        }
    }
    return list;
}

QStringList ReaderFiles::places(const QString& name)
{
    if (const QString other = qEnvironmentVariable("SPEEDYNOTE_MODELS"); !other.isEmpty()) {
        QStringList list = other.split(QLatin1Char(' '), Qt::SkipEmptyParts);  // for tests, and for who has them at home
        for (QString& place : list) {
            place += QLatin1Char('/') + name;
        }
        return list;
    }
    QStringList list{QStringLiteral("https://github.com/alpha-liu-01/SpeedyNote/releases/download/models/") + name,
                     QStringLiteral(SPEEDYNOTE_MODELSCOPE) + name};
    if (isInChina()) {
        std::reverse(list.begin(), list.end());
    }
    return list;
}
