// ============================================================================
// OwnFiles - Implementation
// ============================================================================

#include "OwnFiles.h"

#include "Settings.h"
#include "../library/PlaceNames.h"
#include "../platform/PlatformServices.h"
#include "../text/HandFonts.h"
#include "../theme/Style.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>

#include <miniz.h>

#include <algorithm>
#include <cstring>

namespace {

constexpr qint64 kLargestFont = 128 * 1024 * 1024;
constexpr int kMostEntries = 20000;
constexpr int kMostFonts = 60;  // from one zip
constexpr int kMostIcons = 400;
constexpr int kMostStyles = 20;

size_t readAt(void* from, mz_uint64 at, void* into, size_t size)
{
    auto* const file = static_cast<QFile*>(from);
    return file->seek(qint64(at)) ? size_t(std::max<qint64>(0, file->read(static_cast<char*>(into), qint64(size)))) : 0;
}

bool hasSuffix(const QString& name, std::initializer_list<const char*> suffixes)
{
    const QString own = QFileInfo(name).suffix();
    return std::any_of(suffixes.begin(), suffixes.end(), [&own](const char* s) { return own.compare(QLatin1String(s), Qt::CaseInsensitive) == 0; });
}
bool isFont(const QString& name) { return hasSuffix(name, {"ttf", "otf", "ttc"}); }

bool write(const QString& file, const QByteArray& data)
{
    QFile out(file);
    return out.open(QIODevice::WriteOnly) && out.write(data) == data.size() && out.flush();
}

/// Where new ones are made ready. On the same disk as their folders, so that they get there at once or not at all
QString dataFolder() { return QFileInfo(Style::userFolder()).path(); }

} // namespace

struct OwnFiles::Found {
    QString name;
    QByteArray data;
};

QStringList OwnFiles::suffixes()
{
    return {QStringLiteral("ttf"), QStringLiteral("otf"), QStringLiteral("ttc"), QStringLiteral("zip"), QStringLiteral("json")};
}

OwnFiles::Taken OwnFiles::take(const QStringList& files)
{
    Taken taken;
    QDir().mkpath(dataFolder());
    const QTemporaryDir work(dataFolder() + QStringLiteral("/adding-XXXXXX"));
    for (const QString& path : files) {
        const QFileInfo file(path);
        const QString name = file.fileName();
        if (!work.isValid()) {
            taken.problems += tr("\"%1\" can't be stored. Is there room for it?").arg(name);
            continue;
        }
        if (hasSuffix(name, {"zip"})) {
            takeZip(path, work.path(), taken);
        } else if (isFont(name)) {
            const QString copy = work.filePath(QStringLiteral("font.") + file.suffix());
            QFile::remove(copy);
            if (file.size() > kLargestFont || !QFile::copy(path, copy)) {
                taken.problems += tr("\"%1\" can't be read.").arg(name);
                continue;
            }
            QFile::setPermissions(copy, QFile::ReadOwner | QFile::WriteOwner);
            if (!addFont(copy, name, taken)) {
                taken.problems += tr("\"%1\" is no font that can be used.").arg(name);
            }
        } else if (hasSuffix(name, {"json"})) {
            QFile in(path);
            if (in.size() > Style::kLargestFile || !in.open(QIODevice::ReadOnly)) {
                taken.problems += tr("\"%1\" can't be read.").arg(name);
                continue;
            }
            const QByteArray json = in.readAll();
            const QString base = file.completeBaseName();
            const QString called = Style::nameIn(json, base);
            if (called.isNull() || !addStyle(json, {}, idFrom(base.startsWith(QLatin1String("style"), Qt::CaseInsensitive) ? called : base), work.path(), taken)) {
                taken.problems += tr("\"%1\" is no style that can be used.").arg(name);
            }
        } else {
            taken.problems += tr("\"%1\" is neither a font nor a style.").arg(name);
        }
    }
    taken.fonts.removeDuplicates();
    taken.styles.removeDuplicates();
    return taken;
}

void OwnFiles::takeZip(const QString& path, const QString& work, Taken& taken)
{
    const QString name = QFileInfo(path).fileName();
    QFile file(path);
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    zip.m_pRead = readAt;
    zip.m_pIO_opaque = &file;
    if (!file.open(QIODevice::ReadOnly) || !mz_zip_reader_init(&zip, mz_uint64(file.size()), 0)) {
        taken.problems += tr("\"%1\" can't be read.").arg(name);
        return;
    }
    struct Entry { mz_uint number; QString path; qint64 size; };
    QVector<Entry> entries;
    bool variable = false;
    for (mz_uint i = 0; i < std::min<mz_uint>(mz_zip_reader_get_num_files(&zip), kMostEntries); ++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&zip, i, &stat) || stat.m_is_directory || stat.m_is_encrypted || !stat.m_is_supported) {
            continue;
        }
        const QString entry = QString::fromUtf8(stat.m_filename).replace(QLatin1Char('\\'), QLatin1Char('/'));
        const QString last = entry.section(QLatin1Char('/'), -1);
        if (last.startsWith(QLatin1Char('.')) || entry.startsWith(QLatin1String("__MACOSX/"))) {
            continue;  // what a Mac puts beside the real ones
        }
        entries.append({i, entry, qint64(std::min<mz_uint64>(stat.m_uncomp_size, mz_uint64(kLargestFont) + 1))});
        variable = variable || (isFont(last) && last.contains(QLatin1String("VariableFont")));
    }
    const auto read = [&zip](const Entry& entry, qint64 most) {
        QByteArray data;
        if (entry.size > 0 && entry.size <= most) {
            data.resize(entry.size);
            if (!mz_zip_reader_extract_to_mem(&zip, entry.number, data.data(), size_t(data.size()), 0)) {
                data.clear();
            }
        }
        return data;
    };

    bool any = false;
    int fonts = 0, styles = 0;
    for (const Entry& entry : std::as_const(entries)) {
        const QString last = entry.path.section(QLatin1Char('/'), -1);
        if (isFont(last) && fonts < kMostFonts) {
            // Google's have one file with all weights, and the same again with one file for each
            if (variable && (QLatin1Char('/') + entry.path).contains(QLatin1String("/static/"))) {
                continue;
            }
            ++fonts;
            any = true;
            const QString copy = work + QStringLiteral("/font.") + QFileInfo(last).suffix();
            const QByteArray data = read(entry, kLargestFont);
            if (data.isEmpty() || !write(copy, data) || !addFont(copy, last, taken)) {
                taken.problems += tr("\"%1\" is no font that can be used.").arg(last);
            }
        } else if (last == QLatin1String("style.json") && styles < kMostStyles) {
            ++styles;
            any = true;
            const QString folder = entry.path.chopped(last.size());
            const QString icons = folder + QStringLiteral("icons/");
            QVector<Found> pictures;
            for (const Entry& other : std::as_const(entries)) {
                if (other.path.startsWith(icons) && other.path.endsWith(QLatin1String(".svg")) && pictures.size() < kMostIcons) {
                    const QString icon = other.path.mid(icons.size());
                    if (Style::isName(icon.chopped(4))) {
                        pictures.append({icon, read(other, Style::kLargestFile)});
                    }
                }
            }
            static const QRegularExpression again(QStringLiteral(" ?\\(\\d+\\)$"));  // "name (1).zip": downloaded twice
            const QString called = folder.isEmpty() ? QFileInfo(name).completeBaseName().remove(again) : folder.section(QLatin1Char('/'), -2, -2);
            if (!addStyle(read(entry, Style::kLargestFile), pictures, idFrom(called), work, taken)) {
                taken.problems += tr("\"%1\" is no style that can be used.").arg(called);
            }
        }
    }
    mz_zip_reader_end(&zip);
    if (!any) {
        taken.problems += tr("There is no font and no style in \"%1\".").arg(name);
    }
}

bool OwnFiles::addFont(const QString& file, const QString& name, Taken& taken)
{
    // Names in a zip may be in an encoding that nobody knows
    QString to = PlaceNames::toFile(QFileInfo(name).completeBaseName().replace(QChar::ReplacementCharacter, QLatin1Char('_'))).left(80);
    to = (to.isEmpty() ? QStringLiteral("font") : to) + QLatin1Char('.') + QFileInfo(name).suffix().toLower();
    const QStringList families = HandFonts::add(file, to);
    QFile::remove(file);
    taken.fonts += families;
    return !families.isEmpty();
}

/// A name for its folder. That only has small letters, and may not be one of ours
QString OwnFiles::idFrom(const QString& name)
{
    static const QRegularExpression other(QStringLiteral("[^a-z0-9_-]+")), ends(QStringLiteral("^[-_]+|[-_]+$"));
    QString id = name.toLower().replace(other, QStringLiteral("-")).left(30).remove(ends);
    if (!Style::isName(id)) {
        id = QStringLiteral("style-") + QString::fromLatin1(QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha1).toHex().left(8));
    }
    return Style::isOurs(id) ? QStringLiteral("my-") + id : id;
}

bool OwnFiles::addStyle(const QByteArray& json, const QVector<Found>& icons, const QString& wanted, const QString& work, Taken& taken)
{
    const QString name = Style::nameIn(json, wanted);
    if (name.isNull()) {
        return false;
    }
    // The same one again takes its place. Another one that is called like it doesn't.
    QDir folder(Style::userFolder());
    QString id = wanted;
    for (int i = 2; QFileInfo::exists(folder.filePath(id)); ++i) {
        QFile there(folder.filePath(id + QStringLiteral("/style.json")));
        if (there.size() <= Style::kLargestFile && there.open(QIODevice::ReadOnly) && Style::nameIn(there.readAll(), id) == name) {
            break;
        }
        id = QStringLiteral("%1-%2").arg(wanted).arg(i);
    }
    const bool isNew = !QFileInfo::exists(folder.filePath(id));
    if (isNew && Style::available().size() >= Style::kMost) {
        return false;
    }
    const QString ready = work + QStringLiteral("/style"), old = work + QStringLiteral("/old");
    QDir(ready).removeRecursively();
    QDir(old).removeRecursively();
    bool ok = QDir().mkpath(ready + QStringLiteral("/icons")) && QDir().mkpath(folder.path()) && write(ready + QStringLiteral("/style.json"), json);
    for (const Found& icon : icons) {
        ok = ok && (icon.data.isEmpty() || write(ready + QStringLiteral("/icons/") + icon.name, icon.data));
    }
    if (!ok || (!isNew && !QDir().rename(folder.filePath(id), old))) {
        return false;
    }
    if (!QDir().rename(ready, folder.filePath(id))) {
        QDir().rename(old, folder.filePath(id));
        return false;
    }
    taken.styles += id;
    return true;
}

QVector<OwnFiles::Thing> OwnFiles::all()
{
    QVector<Thing> all;
    const QStringList styles = Style::available();
    for (const QString& id : styles) {
        if (!Style::isOurs(id)) {
            all.append({true, id, Style::load(id).name(), {Style::userFolder() + QLatin1Char('/') + id}});
        }
    }
    const QVector<HandFonts::Own> fonts = HandFonts::ownFiles();
    for (const HandFonts::Own& font : fonts) {
        all.append({false, {}, font.name, font.files});
    }
    return all;
}

bool OwnFiles::remove(const Thing& thing)
{
    if (thing.isStyle) {
        if (Settings::get(Option::style) == thing.id) {
            Settings::remove(Option::style);
        }
    } else {
        const QStringList families = thing.name.split(QStringLiteral(", "));
        for (const auto& setting : {Option::handFont, Option::textFont}) {
            if (families.contains(Settings::get(setting))) {
                Settings::remove(setting);
            }
        }
        HandFonts::forget(thing.files);
    }
    bool gone = true;
    for (const QString& path : thing.files) {
        const QFileInfo file(path);
        gone = ((PlatformServices::hasRecycleBin() && PlatformServices::instance().recycle(path)) || !(file.exists() || file.isSymLink())
                // A link leads to something that is not ours
                || (file.isDir() && !file.isSymLink() ? QDir(path).removeRecursively() : QFile::remove(path)))
            && gone;
    }
    return gone;
}
