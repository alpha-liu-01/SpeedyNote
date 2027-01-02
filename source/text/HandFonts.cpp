#include "HandFonts.h"

#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QStandardPaths>

#include <algorithm>
#include <atomic>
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
struct Loaded {
    QString file;
    int id = -1;
    QStringList families;
};
QVector<Loaded> s_loaded;
std::atomic_int s_changes{0};

void listOwn()
{
    s_own.clear();
    for (const Loaded& one : std::as_const(s_loaded)) {
        s_own.append(one.families);
    }
    s_own.removeDuplicates();
    s_own.sort(Qt::CaseInsensitive);
}

bool loadFile(const QString& file)
{
    const qint64 size = QFileInfo(file).size();
    const int id = size > 0 && size <= kMostBytes ? QFontDatabase::addApplicationFont(file) : -1;
    QStringList families = id < 0 ? QStringList() : QFontDatabase::applicationFontFamilies(id);
    families.removeDuplicates();  // a Mac has one for each weight
    if (families.isEmpty()) {
        qWarning("The font %s can't be read", qPrintable(QFileInfo(file).fileName()));
        if (id >= 0) {
            QFontDatabase::removeApplicationFont(id);
        }
        return false;
    }
    s_loaded.append({file, id, families});
    return true;
}

void unload(const QString& file)
{
    const auto one = std::find_if(s_loaded.begin(), s_loaded.end(), [&file](const Loaded& l) { return l.file == file; });
    if (one != s_loaded.end()) {
        QFontDatabase::removeApplicationFont(one->id);
        s_loaded.erase(one);
    }
}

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
        loadFile(file.absoluteFilePath());
    }
    listOwn();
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

QVector<HandFonts::Own> HandFonts::ownFiles()
{
    const std::lock_guard<std::mutex> lock(s_lock);
    loadOwn();
    QVector<Own> all;
    for (const Loaded& one : std::as_const(s_loaded)) {
        const QString name = one.families.join(QStringLiteral(", "));
        const auto same = std::find_if(all.begin(), all.end(), [&name](const Own& own) { return own.name == name; });
        if (same == all.end()) {
            all.append({name, {one.file}});
        } else {
            same->files.append(one.file);
        }
    }
    std::sort(all.begin(), all.end(), [](const Own& a, const Own& b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
    return all;
}

QStringList HandFonts::add(const QString& from, const QString& name)
{
    const std::lock_guard<std::mutex> lock(s_lock);
    loadOwn();
    if (s_loaded.size() >= kMostFiles || !loadFile(from)) {
        return {};
    }
    const QStringList families = s_loaded.last().families;
    unload(from);
    const QFileInfo wanted(name);
    QString to;
    for (int i = 1;; ++i) {
        to = folder() + QLatin1Char('/') + (i == 1 ? name : QStringLiteral("%1-%2.%3").arg(wanted.completeBaseName()).arg(i).arg(wanted.suffix()));
        const auto there = std::find_if(s_loaded.cbegin(), s_loaded.cend(), [&to](const Loaded& l) { return l.file.compare(to, Qt::CaseInsensitive) == 0; });
        if (there != s_loaded.cend() && there->families == families) {
            to = there->file;
            unload(to);
            QFile::remove(to);
            break;
        }
        if (there == s_loaded.cend() && !QFileInfo::exists(to)) {
            break;
        }
    }
    const bool moved = QDir().mkpath(folder()) && QFile::rename(from, to);
    const bool loaded = QFileInfo::exists(to) && loadFile(to);  // the one that was there, if it couldn't be replaced
    listOwn();
    ++s_changes;
    return moved && loaded ? families : QStringList();
}

void HandFonts::forget(const QStringList& files)
{
    const std::lock_guard<std::mutex> lock(s_lock);
    for (const QString& file : files) {
        unload(file);
    }
    listOwn();
    ++s_changes;
}

int HandFonts::changes() { return s_changes; }

QString HandFonts::userFolder()
{
    const std::lock_guard<std::mutex> lock(s_lock);
    return folder();
}

void HandFonts::setUserFolder(const QString& folder)
{
    const std::lock_guard<std::mutex> lock(s_lock);
    for (const Loaded& one : std::as_const(s_loaded)) {
        QFontDatabase::removeApplicationFont(one.id);
    }
    s_loaded.clear();
    listOwn();
    ++s_changes;
    s_looked = false;
    s_folder = folder;
}
