#include "HandFonts.h"

#include <QDir>
#include <QFontDatabase>
#include <QStandardPaths>

#include <mutex>

namespace {

const QLatin1String kLetters("Caveat"), kSigns("Yozai");

// Of a folder that somebody else filled
constexpr int kMostFiles = 200;
constexpr qint64 kMostBytes = 128 * 1024 * 1024;

std::mutex s_lock;  // for everything below
bool s_ours = false, s_looked = false;
QString s_folder;
QStringList s_own;
QVector<int> s_ids;

void loadOurs()
{
    if (s_ours) {
        return;
    }
    s_ours = true;
    for (const char* file : {":/fonts/Caveat.ttf", ":/fonts/Yozai.ttf"}) {
        if (QFontDatabase::addApplicationFont(QLatin1String(file)) < 0) {
            qWarning("The font %s can't be read", file);
        }
    }
}

QString folder()
{
    return s_folder.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/fonts") : s_folder;
}

void loadOwn()
{
    if (s_looked) {
        return;
    }
    s_looked = true;
    const QFileInfoList files = QDir(folder()).entryInfoList({QStringLiteral("*.ttf"), QStringLiteral("*.otf"), QStringLiteral("*.ttc")},
                                                             QDir::Files | QDir::Readable, QDir::Name);
    for (const QFileInfo& file : files.mid(0, kMostFiles)) {
        const int id = file.size() > 0 && file.size() <= kMostBytes ? QFontDatabase::addApplicationFont(file.absoluteFilePath()) : -1;
        if (id < 0) {
            qWarning("The font %s can't be read", qPrintable(file.fileName()));
            continue;
        }
        s_ids.append(id);
        s_own.append(QFontDatabase::applicationFontFamilies(id));
    }
    s_own.removeDuplicates();
    s_own.sort(Qt::CaseInsensitive);
}

} // namespace

QString HandFonts::family() { return kLetters; }

void HandFonts::load()
{
    const std::lock_guard<std::mutex> lock(s_lock);
    loadOurs();
    loadOwn();
}

QStringList HandFonts::families(const QString& font)
{
    if (font.isEmpty()) {
        return {font};
    }
    const std::lock_guard<std::mutex> lock(s_lock);
    if (font != kLetters) {
        loadOwn();
        if (font == kSigns || !s_own.contains(font)) {
            return {font};
        }
    }
    loadOurs();
    return {font, kSigns};
}

QStringList HandFonts::own()
{
    const std::lock_guard<std::mutex> lock(s_lock);
    loadOwn();
    return s_own;
}

QString HandFonts::userFolder()
{
    const std::lock_guard<std::mutex> lock(s_lock);
    return folder();
}

void HandFonts::setUserFolder(const QString& folder)
{
    const std::lock_guard<std::mutex> lock(s_lock);
    for (const int id : std::as_const(s_ids)) {
        QFontDatabase::removeApplicationFont(id);
    }
    s_ids.clear();
    s_own.clear();
    s_looked = false;
    s_folder = folder;
}
